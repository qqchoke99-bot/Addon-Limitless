#include "GunRenderer3D.hpp"
#include "Diagnostics.hpp"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <algorithm>
#include <android/log.h>
#include <cmath>
#include <cstring>
#include <dlfcn.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <mutex>
#include <numbers>

#include <pl/memory/Hook.hpp>

#include "model/Aiming.h"
#include "model/AttachmentPlacement.h"
#include "model/FunctionalBones.h"
#include "model/GunModelRules.h"
#include "model/LaserBeam.h"
#include "gun/TracerCounter.h"
#include "model/MuzzleFlash.h"
#include "model/PlayerArms.h"
#include "model/RefitPlacement.h"
#include "model/ScopeWindow.h"
#include "model/ShellEjection.h"
#include "model/ViewTurnInertia.h"

namespace tacz::android {
namespace {

constexpr const char* kTag = "TaCZ-3D";

constexpr const char* kLaserVertSrc = R"GLSL(#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos;
layout(location = 1) in float a_alpha;

uniform mat4 u_mvp;

out float v_alpha;

void main() {
    v_alpha = a_alpha;
    gl_Position = u_mvp * vec4(a_pos, 1.0);
}
)GLSL";

constexpr const char* kLaserFragSrc = R"GLSL(#version 300 es
precision mediump float;
uniform vec3 u_color;
uniform float u_strength;
in float v_alpha;
out vec4 fragColor;

void main() {
    float a = clamp(v_alpha * u_strength, 0.0, 1.0);
    // Soft bright core output in premultiplied RGBA for additive blend
    fragColor = vec4(u_color * a, a * 0.45);
}
)GLSL";

// Milestone 9: Simple 2D NDC solid/tint shader (used for hardware stencil eye-box iris
// & subtle optical scope lens glass tint / night-vision / thermal tint inside stencil mask).
constexpr const char* kLensVertSrc = R"GLSL(#version 300 es
precision highp float;
layout(location = 0) in vec2 a_pos;
out vec2 v_uv;
void main() {
    v_uv = a_pos * 0.5 + 0.5;
    gl_Position = vec4(a_pos, 0.0, 1.0);
}
)GLSL";

constexpr const char* kLensFragSrc = R"GLSL(#version 300 es
precision mediump float;
uniform vec4 u_color;      // straight RGBA tint
uniform vec2 u_center;     // NDC center of optic iris (0..1 UV)
uniform float u_aspect;    // viewport width / height
uniform float u_radius;    // >0 => discard outside circle of radius (for stencil eye-box)
uniform float u_vignette;  // subtle outer bezel vignette strength (0..1)
in vec2 v_uv;
out vec4 fragColor;
void main() {
    vec2 d = (v_uv - u_center) * vec2(u_aspect, 1.0);
    float r = length(d);
    if (u_radius > 0.0 && r > u_radius) discard;
    float vig = 0.0;
    if (u_vignette > 0.001 && u_radius > 0.0) {
        float t = clamp((r / max(u_radius, 0.001) - 0.72) / 0.28, 0.0, 1.0);
        vig = t * t * u_vignette;
    }
    vec3 rgb = mix(u_color.rgb, vec3(0.0), clamp(vig, 0.0, 1.0));
    float a = clamp(max(u_color.a, vig * 0.65), 0.0, 0.92);
    // Premultiplied output for FBO compositing
    fragColor = vec4(rgb * a, a);
}
)GLSL";

// Attachment visibility for evaluating all drawable bones (including ocular/division for stencil passes).
// Hides only non-geometry locator bones (scope_view*, laser_beam*).
model::Visit attachmentEvalVisibility(const model::Bone& bone, const model::Bone* /*parent*/) {
    const std::string_view n = bone.name;
    if (n.starts_with("scope_view") || n == "laser_beam" || n.starts_with("laser_beam_")) {
        return model::Visit::Hide;
    }
    return model::Visit::Draw;
}

constexpr const char* kGunVertSrc = R"GLSL(#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec3 a_normal;

uniform mat4 u_mvp;
uniform mat3 u_normalMat;
uniform mat4 u_mv;

out vec2 v_uv;
out vec3 v_normal;
out vec3 v_viewPos;

void main() {
    vec4 vp = u_mv * vec4(a_pos, 1.0);
    v_viewPos = vp.xyz;
    v_normal = normalize(u_normalMat * a_normal);
    v_uv = a_uv;
    gl_Position = u_mvp * vec4(a_pos, 1.0);
}
)GLSL";

constexpr const char* kGunFragSrc = R"GLSL(#version 300 es
precision mediump float;
in vec2 v_uv;
in vec3 v_normal;
in vec3 v_viewPos;

uniform sampler2D u_tex;
uniform sampler2D u_envLightTex;
uniform float u_illum;
uniform float u_alphaCut;
uniform float u_alphaMul;
uniform float u_flashGlow;
uniform float u_dynamicLight;
uniform float u_minAmbient;

out vec4 fragColor;

void main() {
    vec4 tex = texture(u_tex, v_uv);
    if (tex.a < u_alphaCut) discard;

    vec3 color;
    if (u_illum > 1.5) {
        // Unshaded exact reticle texture (crisp black scope stadia/crosshairs & printed mil-dots)
        color = tex.rgb;
    } else if (u_illum > 0.5) {
        // Illuminated iron sights / tritium / glowing scope chevrons & red-dot reticles (stays bright at night!)
        color = clamp(tex.rgb * 1.28, vec3(0.0), vec3(1.0));
    } else {
        vec3 V = normalize(-v_viewPos);
        // Safe camera-facing normal (immune to RenderDragon GL_CW winding & mirrored Bedrock cubes)
        vec3 N = v_normal;
        float nLen = length(N);
        N = (nLen > 1e-4) ? (N / nLen) : vec3(0.0, 1.0, 0.0);
        if (dot(N, V) < 0.0) N = -N;

        // Authentic Minecraft/TACZ 2-light entity diffuse formula (preserves true sRGB gunmetal,
        // polymer & wood albedo without chalky white washout or over-exposed top flats).
        vec3 light1 = normalize(vec3(0.20, 1.00, 0.70));
        vec3 light2 = normalize(vec3(-0.20, 0.80, -0.70));
        float d1 = max(dot(N, light1), 0.0);
        float d2 = max(dot(N, light2), 0.0);

        // Minecraft classic directional face factor: subtle crisp contrast across Y / Z / X planes
        float faceShade = 0.44 + 0.56 * clamp(0.60 * d1 + 0.40 * d2, 0.0, 1.0);
        // Gentle cool-sky / warm-ground ambient tint (strictly neutral overall, bounded <= 1.04)
        float hemi = clamp(0.5 * N.y + 0.5, 0.0, 1.0);
        vec3 tint = mix(vec3(0.95, 0.94, 0.92), vec3(1.01, 1.02, 1.04), hemi);
        vec3 diffuseLight = tint * clamp(faceShade, 0.42, 1.03);

        // Milestone 10: Real-time GPU dynamic world lighting probe (darkens gun at night & in caves,
        // picks up warm torch/lava/lantern bounce without any CPU glReadPixels stall!)
        if (u_dynamicLight > 0.01) {
            vec3 avgAll = textureLod(u_envLightTex, vec2(0.50, 0.50), 4.0).rgb;
            vec3 topSky = textureLod(u_envLightTex, vec2(0.50, 0.78), 2.5).rgb;
            vec3 midL   = textureLod(u_envLightTex, vec2(0.22, 0.55), 2.5).rgb;
            vec3 midR   = textureLod(u_envLightTex, vec2(0.78, 0.55), 2.5).rgb;
            vec3 peak   = max(max(topSky, avgAll), max(midL, midR));
            vec3 envRgb = mix(avgAll, peak, 0.62);
            float envLuma = dot(envRgb, vec3(0.299, 0.587, 0.114));
            // Daytime outdoor scene has envLuma ~0.35..0.75 -> maps cleanly to 1.0;
            // Pitch-black night / deep cave has envLuma ~0.01..0.06 -> smoothly darkens toward u_minAmbient!
            float dayFactor = smoothstep(0.025, 0.34, envLuma);
            float brightness = mix(u_minAmbient, 1.0, pow(dayFactor, 0.78));
            // Subtle environment color temperature (cool moonlight blue at night, warm amber near torches)
            vec3 envNorm = envRgb / max(max(envRgb.r, max(envRgb.g, envRgb.b)), 0.03);
            vec3 nightTint = mix(vec3(0.76, 0.84, 1.02), vec3(1.0), dayFactor);
            vec3 bounceTint = mix(nightTint, mix(vec3(1.0), envNorm, 0.30), smoothstep(0.04, 0.25, envLuma));
            vec3 dynScale = mix(vec3(1.0), bounceTint * brightness, u_dynamicLight);
            diffuseLight *= dynScale;
        }

        // Preserve original hand-painted gun & skin textures (no destructive gamma washout)
        vec3 albedo = tex.rgb;

        // Very subtle albedo-tinted sheen on angled metal highlights (scaled with world light!)
        float lightScale = clamp(dot(diffuseLight, vec3(0.333)), 0.12, 1.05);
        vec3 H = normalize(light1 + V);
        float spec = pow(max(dot(N, H), 0.0), 32.0) * 0.07 * lightScale;
        vec3 specCol = mix(albedo, vec3(1.0), 0.35) * spec;

        // Subtle dark bevel silhouette separation only on grazing edges
        float rim = pow(1.0 - clamp(dot(N, V), 0.0, 1.0), 3.5) * 0.05 * lightScale;
        vec3 rimCol = albedo * rim;

        // Warm muzzle-flash illumination bounce onto barrel/receiver/hands when firing (dramatic at night!)
        vec3 flashLight = vec3(1.35, 0.86, 0.38) * (u_flashGlow * (0.40 + 0.60 * max(dot(N, vec3(0.0, 0.15, -1.0)), 0.0)));

        color = clamp(albedo * (diffuseLight + flashLight) + specCol + rimCol, vec3(0.0), vec3(1.0));
    }

    float a = clamp(tex.a * u_alphaMul, 0.0, 1.0);
    // Output premultiplied alpha for clean FBO compositing onto Minecraft's backbuffer
    fragColor = vec4(color * a, a);
}
)GLSL";

constexpr const char* kFlashVertSrc = R"GLSL(#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec2 a_uv;

uniform mat4 u_mvp;
out vec2 v_uv;

void main() {
    v_uv = a_uv;
    gl_Position = u_mvp * vec4(a_pos, 1.0);
}
)GLSL";

constexpr const char* kFlashFragSrc = R"GLSL(#version 300 es
precision mediump float;
in vec2 v_uv;
uniform sampler2D u_tex;
uniform float u_intensity;
out vec4 fragColor;

void main() {
    vec4 t = texture(u_tex, v_uv);
    float a = t.a * u_intensity;
    if (a < 0.02) discard;
    fragColor = vec4(t.rgb * a * 1.45, a * 0.85);
}
)GLSL";

constexpr const char* kBlitVertSrc = R"GLSL(#version 300 es
precision highp float;
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec2 a_uv;
out vec2 v_uv;

void main() {
    v_uv = a_uv;
    gl_Position = vec4(a_pos, 0.0, 1.0);
}
)GLSL";

constexpr const char* kBlitFragSrc = R"GLSL(#version 300 es
precision mediump float;
in vec2 v_uv;
uniform sampler2D u_tex;
uniform float u_linearOut;
out vec4 fragColor;

void main() {
    vec4 c = texture(u_tex, v_uv);
    if (c.a < 0.004) discard;
    if (u_linearOut > 0.5) {
        vec3 straight = clamp(c.rgb / max(c.a, 0.004), 0.0, 1.0);
        straight = pow(straight, vec3(2.2));
        fragColor = vec4(straight * c.a, c.a);
    } else {
        fragColor = c;
    }
}
)GLSL";

// Milestone 10: Real-time optical scope lens, Night-Vision (Gen-3 Green/White Phosphor)
// & FLIR Thermal microbolometer shader (White Hot, Black Hot, Ironbow) rendered strictly
// inside the hardware stencil scope aperture BEFORE the crisp 3D parallax reticle!
constexpr const char* kScopeVisionFragSrc = R"GLSL(#version 300 es
precision highp float;
in vec2 v_uv;

uniform sampler2D u_sceneTex;
uniform int u_mode;         // 0=NormalLens, 1=NVG_Green, 2=NVG_White, 3=Thermal_WhiteHot, 4=Thermal_BlackHot, 5=Thermal_Ironbow
uniform float u_gain;       // 1.0..12.0 (default 3.0)
uniform float u_noise;      // 0.0..0.2
uniform float u_time;
uniform float u_aspect;
uniform vec2 u_texel;
uniform vec4 u_tint;        // rgb + strength
uniform vec4 u_lensParams;  // x=distortion, y=aberration, z=vignetteStrength, w=vignetteWidth

out vec4 fragColor;

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

vec3 ironbowPalette(float t) {
    t = clamp(t, 0.0, 1.0);
    // Authentic FLIR Ironbow: deep indigo -> violet -> magenta/crimson -> orange -> hot yellow-white
    vec3 c0 = vec3(0.02, 0.01, 0.08);
    vec3 c1 = vec3(0.22, 0.03, 0.42);
    vec3 c2 = vec3(0.68, 0.09, 0.42);
    vec3 c3 = vec3(0.96, 0.42, 0.06);
    vec3 c4 = vec3(1.00, 0.90, 0.36);
    vec3 c5 = vec3(1.00, 1.00, 0.97);
    if (t < 0.20) return mix(c0, c1, t / 0.20);
    if (t < 0.44) return mix(c1, c2, (t - 0.20) / 0.24);
    if (t < 0.68) return mix(c2, c3, (t - 0.44) / 0.24);
    if (t < 0.88) return mix(c3, c4, (t - 0.68) / 0.20);
    return mix(c4, c5, (t - 0.88) / 0.12);
}

float thermalHeat(vec3 rgb, float gain) {
    // Convert linear/dark night pixels with strong logarithmic/gamma gain so midnight terrain is clear!
    float luma = dot(rgb, vec3(0.299, 0.587, 0.114));
    float maxC = max(rgb.r, max(rgb.g, rgb.b));
    float minC = min(rgb.r, min(rgb.g, rgb.b));
    float sat = (maxC > 0.015) ? ((maxC - minC) / maxC) : 0.0;

    // Warm emitters (torches, lava, fire, skin, animals, wood, lanterns) radiate stronger heat;
    // cold deep blue night sky stays low-heat dark background!
    float warmth = clamp((rgb.r - rgb.b) * 1.45 + (rgb.g - rgb.b) * 0.40, -0.35, 1.0);
    float coldSky = clamp((rgb.b - max(rgb.r, rgb.g)) * 2.4, 0.0, 1.0);

    // Night amplification: turns luma 0.02..0.12 up into crisp readable 0.22..0.72 contrast range
    float boosted = log(1.0 + luma * max(gain, 1.0) * 5.8) / log(1.0 + max(gain, 1.0) * 5.8);
    float heat = boosted * 0.82 + max(warmth, 0.0) * (0.28 + 0.35 * sat) - coldSky * 0.30;
    // Highlight bright emissives & light-toned living targets (sheep/skin/villagers/torches) strongly
    heat += smoothstep(0.45, 0.92, maxC) * 0.28;
    return clamp(heat, 0.0, 1.0);
}

void main() {
    vec2 centered = (v_uv - 0.5) * vec2(u_aspect, 1.0);
    float r = length(centered);
    // Approximate normalized optic radius across typical ADS FOV (0.0 center .. ~0.34 rim)
    float rNorm = clamp(r / 0.34, 0.0, 1.35);

    // Subtle radial optical barrel distortion near outer rim (disabled when u_lensParams.x == 0)
    vec2 uv = v_uv;
    if (u_lensParams.x > 0.0005) {
        float edge = smoothstep(0.45, 1.10, rNorm);
        vec2 off = v_uv - 0.5;
        uv = clamp(0.5 + off * (1.0 + u_lensParams.x * 0.55 * edge * rNorm), vec2(0.002), vec2(0.998));
    }

    // Sample RGB (with subtle chromatic aberration for optical glass lenses)
    vec3 col;
    float ab = u_lensParams.y * smoothstep(0.42, 1.08, rNorm);
    if (ab > 0.0003) {
        vec2 dir = normalize(centered + vec2(1e-5)) * vec2(1.0 / max(u_aspect, 0.5), 1.0) * ab;
        col.r = texture(u_sceneTex, clamp(uv + dir, vec2(0.001), vec2(0.999))).r;
        col.g = texture(u_sceneTex, uv).g;
        col.b = texture(u_sceneTex, clamp(uv - dir, vec2(0.001), vec2(0.999))).b;
    } else {
        col = texture(u_sceneTex, uv).rgb;
    }

    float n = (hash12(floor(gl_FragCoord.xy * 0.5) + fract(u_time * 17.3) * 113.0) - 0.5);
    vec3 outCol = col;

    if (u_mode == 1 || u_mode == 2) {
        // Gen-3 Night Vision (Green or White Phosphor)
        float luma = dot(col, vec3(0.26, 0.62, 0.12));
        float g = max(u_gain, 1.5);
        float amp = log(1.0 + luma * g * 7.5) / log(1.0 + g * 7.5);
        amp = pow(clamp(amp + 0.045, 0.0, 1.0), 0.78);
        // Subtle bloom/haloing on bright lights in NVG
        vec3 blur = (
            texture(u_sceneTex, clamp(uv + vec2(u_texel.x * 2.0, 0.0), vec2(0.001), vec2(0.999))).rgb +
            texture(u_sceneTex, clamp(uv - vec2(u_texel.x * 2.0, 0.0), vec2(0.001), vec2(0.999))).rgb +
            texture(u_sceneTex, clamp(uv + vec2(0.0, u_texel.y * 2.0), vec2(0.001), vec2(0.999))).rgb +
            texture(u_sceneTex, clamp(uv - vec2(0.0, u_texel.y * 2.0), vec2(0.001), vec2(0.999))).rgb
        ) * 0.25;
        float bloom = smoothstep(0.45, 0.95, dot(blur, vec3(0.333))) * 0.26;
        float val = clamp(amp + bloom + n * max(u_noise, 0.03) * 1.6, 0.0, 1.0);
        // Micro-scanlines
        val *= 0.96 + 0.04 * sin(gl_FragCoord.y * 1.5708);
        vec3 phosphor = (u_mode == 1) ? vec3(0.16, 1.00, 0.34) : vec3(0.76, 0.94, 1.00);
        outCol = mix(phosphor * 0.04, phosphor, val) + smoothstep(0.86, 1.0, val) * vec3(0.32);
    } else if (u_mode == 3 || u_mode == 4 || u_mode == 5) {
        // Real FLIR Thermal Vision (White Hot / Black Hot / Ironbow) with Sobel contour sharpening!
        float hc = thermalHeat(col, u_gain);
        vec2 dx = vec2(u_texel.x * 1.6, 0.0);
        vec2 dy = vec2(0.0, u_texel.y * 1.6);
        float hl = thermalHeat(texture(u_sceneTex, clamp(uv - dx, vec2(0.001), vec2(0.999))).rgb, u_gain);
        float hr = thermalHeat(texture(u_sceneTex, clamp(uv + dx, vec2(0.001), vec2(0.999))).rgb, u_gain);
        float hd = thermalHeat(texture(u_sceneTex, clamp(uv - dy, vec2(0.001), vec2(0.999))).rgb, u_gain);
        float hu = thermalHeat(texture(u_sceneTex, clamp(uv + dy, vec2(0.001), vec2(0.999))).rgb, u_gain);
        float edge = clamp(length(vec2(hr - hl, hu - hd)) * 2.6, 0.0, 0.42);
        // Gentle local contrast punch (unsharp mask) so dark blocks & mobs stand out dramatically at night
        float avgN = (hl + hr + hd + hu) * 0.25;
        float detail = (hc - avgN) * 1.85;
        float h = clamp(hc + detail + edge * 0.68, 0.0, 1.0);
        // S-curve FLIR calibration (deep clean darks, bright razor highlights)
        h = clamp(smoothstep(0.04, 0.94, h) * 0.90 + h * 0.14, 0.0, 1.0);
        // Subtle authentic microbolometer horizontal line pattern & sensor noise
        float scan = (sin(gl_FragCoord.y * 3.14159) * 0.5 + 0.5) * 0.024;
        h = clamp(h + n * clamp(u_noise, 0.015, 0.14) * 1.15 - scan, 0.0, 1.0);

        if (u_mode == 3) {
            // THERMAL_WHITE_HOT: cool charcoal-slate background -> blazing crisp white hot targets
            outCol = mix(vec3(0.04, 0.05, 0.07), vec3(0.98, 0.99, 1.00), pow(h, 0.88));
        } else if (u_mode == 4) {
            // THERMAL_BLACK_HOT: crisp light silver-cool background -> razor dark charcoal targets
            outCol = mix(vec3(0.92, 0.94, 0.97), vec3(0.03, 0.04, 0.06), pow(h, 0.92));
        } else {
            // THERMAL_IRONBOW
            outCol = ironbowPalette(h);
        }
    } else {
        // Normal optical coated glass with subtle tint
        outCol = mix(col, col * mix(vec3(1.0), u_tint.rgb, 0.70) + u_tint.rgb * 0.06, clamp(u_tint.a * 0.55, 0.0, 0.22));
    }

    // Crisp circular eyepiece optical shadow vignette
    float vw = max(u_lensParams.w, 0.12);
    float vig = 1.0 - clamp(u_lensParams.z, 0.0, 1.0) * 0.42 * smoothstep(1.0 - vw, 1.18, rNorm);
    outCol = clamp(outCol * vig, vec3(0.0), vec3(1.0));
    fragColor = vec4(outCol, 1.0);
}
)GLSL";

// glGetError may repeatedly report context loss; never spin forever in a render hook.
void drainGlErrors() { for (int i = 0; i < 16; ++i) if (glGetError() == GL_NO_ERROR) break; }

struct GlStateBackup {
    mutable bool saved = false;
    ~GlStateBackup() { restore(); }
    GLint unpackBuffer = 0, unpackRowLength = 0, unpackSkipRows = 0, unpackSkipPixels = 0;
    GLint unpackImageHeight = 0, unpackSkipImages = 0;
    GLint backFunc=GL_ALWAYS, backRef=0, backValueMask=-1, backWriteMask=-1;
    GLint backFail=GL_KEEP, backDepthFail=GL_KEEP, backDepthPass=GL_KEEP;
    GLint program = 0;
    GLint vao = 0;
    GLint arrayBuf = 0;
    GLint elemBuf = 0;
    GLint activeTex = 0;
    GLint tex2d = 0;
    GLint sampler0 = 0;
    GLint tex2d1 = 0;
    GLint sampler1 = 0;
    GLint renderbuf = 0;
    GLint fboDraw = 0;
    GLint fboRead = 0;
    GLint viewport[4]{};
    GLint scissorBox[4]{};
    GLboolean scissorTest = GL_FALSE;
    GLboolean depthTest = GL_FALSE;
    GLboolean depthMask = GL_TRUE;
    GLint depthFunc = GL_LESS;
    GLboolean cullFace = GL_FALSE;
    GLint cullMode = GL_BACK;
    GLint frontFace = GL_CCW;
    GLboolean blend = GL_FALSE;
    GLint blendSrcRgb = GL_ONE;
    GLint blendDstRgb = GL_ZERO;
    GLint blendSrcA = GL_ONE;
    GLint blendDstA = GL_ZERO;
    GLint blendEqRgb = GL_FUNC_ADD;
    GLint blendEqA = GL_FUNC_ADD;
    GLfloat blendColor[4]{0, 0, 0, 0};
    GLboolean colorMask[4]{GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
    GLboolean stencilTest = GL_FALSE;
    GLint stencilFunc = GL_ALWAYS;
    GLint stencilRef = 0;
    GLint stencilValueMask = 0xFF;
    GLint stencilWriteMask = 0xFF;
    GLint stencilFail = GL_KEEP;
    GLint stencilPassDepthFail = GL_KEEP;
    GLint stencilPassDepthPass = GL_KEEP;
    GLint stencilClearVal = 0;
    GLboolean polyOffsetFill = GL_FALSE;
    GLboolean sampleAlphaToCov = GL_FALSE;
    GLboolean sampleCov = GL_FALSE;
    GLboolean rasterDiscard = GL_FALSE;
    GLboolean dither = GL_TRUE;
    GLint unpackAlign = 4;
    GLfloat clearColor[4]{0, 0, 0, 0};
    GLfloat clearDepth = 1.0f;

    void save() {
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &arrayBuf);
        glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &elemBuf);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTex);
        glActiveTexture(GL_TEXTURE1);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex2d1);
        glGetIntegerv(GL_SAMPLER_BINDING, &sampler1);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex2d);
        glGetIntegerv(GL_SAMPLER_BINDING, &sampler0);
        glGetIntegerv(GL_RENDERBUFFER_BINDING, &renderbuf);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fboDraw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &fboRead);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_SCISSOR_BOX, scissorBox);
        scissorTest = glIsEnabled(GL_SCISSOR_TEST);
        depthTest = glIsEnabled(GL_DEPTH_TEST);
        glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
        glGetIntegerv(GL_DEPTH_FUNC, &depthFunc);
        cullFace = glIsEnabled(GL_CULL_FACE);
        glGetIntegerv(GL_CULL_FACE_MODE, &cullMode);
        glGetIntegerv(GL_FRONT_FACE, &frontFace);
        blend = glIsEnabled(GL_BLEND);
        glGetIntegerv(GL_BLEND_SRC_RGB, &blendSrcRgb);
        glGetIntegerv(GL_BLEND_DST_RGB, &blendDstRgb);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &blendSrcA);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &blendDstA);
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &blendEqRgb);
        glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &blendEqA);
        glGetFloatv(GL_BLEND_COLOR, blendColor);
        glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
        stencilTest = glIsEnabled(GL_STENCIL_TEST);
        glGetIntegerv(GL_STENCIL_FUNC, &stencilFunc);
        glGetIntegerv(GL_STENCIL_REF, &stencilRef);
        glGetIntegerv(GL_STENCIL_VALUE_MASK, &stencilValueMask);
        glGetIntegerv(GL_STENCIL_WRITEMASK, &stencilWriteMask);
        glGetIntegerv(GL_STENCIL_FAIL, &stencilFail);
        glGetIntegerv(GL_STENCIL_PASS_DEPTH_FAIL, &stencilPassDepthFail);
        glGetIntegerv(GL_STENCIL_PASS_DEPTH_PASS, &stencilPassDepthPass);
        glGetIntegerv(GL_STENCIL_CLEAR_VALUE, &stencilClearVal);
        polyOffsetFill = glIsEnabled(GL_POLYGON_OFFSET_FILL);
        sampleAlphaToCov = glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE);
        sampleCov = glIsEnabled(GL_SAMPLE_COVERAGE);
        rasterDiscard = glIsEnabled(GL_RASTERIZER_DISCARD);
        dither = glIsEnabled(GL_DITHER);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &unpackAlign);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuffer);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &unpackRowLength);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS, &unpackSkipRows);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &unpackSkipPixels);
        glGetIntegerv(GL_UNPACK_IMAGE_HEIGHT, &unpackImageHeight);
        glGetIntegerv(GL_UNPACK_SKIP_IMAGES, &unpackSkipImages);
        glGetIntegerv(GL_STENCIL_BACK_FUNC, &backFunc);
        glGetIntegerv(GL_STENCIL_BACK_REF, &backRef);
        glGetIntegerv(GL_STENCIL_BACK_VALUE_MASK, &backValueMask);
        glGetIntegerv(GL_STENCIL_BACK_WRITEMASK, &backWriteMask);
        glGetIntegerv(GL_STENCIL_BACK_FAIL, &backFail);
        glGetIntegerv(GL_STENCIL_BACK_PASS_DEPTH_FAIL, &backDepthFail);
        glGetIntegerv(GL_STENCIL_BACK_PASS_DEPTH_PASS, &backDepthPass);
        saved = true;
        // Our images are tightly packed CPU pointers, NEVER offsets into RenderDragon's PBO.
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
        glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, 0);
        glPixelStorei(GL_UNPACK_SKIP_IMAGES, 0);
        glGetFloatv(GL_COLOR_CLEAR_VALUE, clearColor);
        glGetFloatv(GL_DEPTH_CLEAR_VALUE, &clearDepth);
    }

    void restore() const {
        if (!saved) return;
        saved = false;
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(fboDraw));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(fboRead));
        glBindRenderbuffer(GL_RENDERBUFFER, static_cast<GLuint>(renderbuf));
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        glScissor(scissorBox[0], scissorBox[1], scissorBox[2], scissorBox[3]);
        if (scissorTest) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
        if (depthTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        glDepthMask(depthMask);
        glDepthFunc(static_cast<GLenum>(depthFunc));
        if (cullFace) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
        glCullFace(static_cast<GLenum>(cullMode));
        glFrontFace(static_cast<GLenum>(frontFace));
        if (blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        glBlendFuncSeparate(
            static_cast<GLenum>(blendSrcRgb), static_cast<GLenum>(blendDstRgb),
            static_cast<GLenum>(blendSrcA), static_cast<GLenum>(blendDstA)
        );
        glBlendEquationSeparate(static_cast<GLenum>(blendEqRgb), static_cast<GLenum>(blendEqA));
        glBlendColor(blendColor[0], blendColor[1], blendColor[2], blendColor[3]);
        glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
        glStencilFuncSeparate(GL_FRONT, static_cast<GLenum>(stencilFunc), stencilRef, static_cast<GLuint>(stencilValueMask));
        glStencilFuncSeparate(GL_BACK, static_cast<GLenum>(backFunc), backRef, static_cast<GLuint>(backValueMask));
        glStencilOpSeparate(GL_FRONT, static_cast<GLenum>(stencilFail), static_cast<GLenum>(stencilPassDepthFail), static_cast<GLenum>(stencilPassDepthPass));
        glStencilOpSeparate(GL_BACK, static_cast<GLenum>(backFail), static_cast<GLenum>(backDepthFail), static_cast<GLenum>(backDepthPass));
        glStencilMaskSeparate(GL_FRONT, static_cast<GLuint>(stencilWriteMask));
        glStencilMaskSeparate(GL_BACK, static_cast<GLuint>(backWriteMask));
        glClearStencil(stencilClearVal);
        if (stencilTest) glEnable(GL_STENCIL_TEST); else glDisable(GL_STENCIL_TEST);
        if (polyOffsetFill) glEnable(GL_POLYGON_OFFSET_FILL); else glDisable(GL_POLYGON_OFFSET_FILL);
        if (sampleAlphaToCov) glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE); else glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
        if (sampleCov) glEnable(GL_SAMPLE_COVERAGE); else glDisable(GL_SAMPLE_COVERAGE);
        if (rasterDiscard) glEnable(GL_RASTERIZER_DISCARD); else glDisable(GL_RASTERIZER_DISCARD);
        if (dither) glEnable(GL_DITHER); else glDisable(GL_DITHER);
        glPixelStorei(GL_UNPACK_ALIGNMENT, unpackAlign);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, unpackRowLength);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, unpackSkipRows);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, unpackSkipPixels);
        glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, unpackImageHeight);
        glPixelStorei(GL_UNPACK_SKIP_IMAGES, unpackSkipImages);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, static_cast<GLuint>(unpackBuffer));
        glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
        glClearDepthf(clearDepth);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(tex2d1));
        glBindSampler(1, static_cast<GLuint>(sampler1));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(tex2d));
        glBindSampler(0, static_cast<GLuint>(sampler0));
        glActiveTexture(static_cast<GLenum>(activeTex));
        glBindVertexArray(static_cast<GLuint>(vao));
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(arrayBuf));
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLuint>(elemBuf));
        glUseProgram(static_cast<GLuint>(program));
    }
};

GLuint compileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    if (!s) return 0;
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512]{};
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        __android_log_print(ANDROID_LOG_ERROR, kTag, "Shader compile failed (0x%x): %s", type, log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint linkProgram(const char* vs, const char* fs) {
    GLuint v = compileShader(GL_VERTEX_SHADER, vs);
    GLuint f = compileShader(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) {
        if (v) glDeleteShader(v);
        if (f) glDeleteShader(f);
        return 0;
    }
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512]{};
        glGetProgramInfoLog(p, sizeof(log), nullptr, log);
        __android_log_print(ANDROID_LOG_ERROR, kTag, "Program link failed: %s", log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

GLuint uploadRgbaTexture(const uint8_t* rgba, int w, int h, bool linear) {
    if (!rgba || w <= 0 || h <= 0) return 0;
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    return tex;
}

// Generates a clean 64x64 procedural tactical sleeve + dark glove Minecraft player skin texture.
std::vector<uint8_t> buildTacticalArmSkin() {
    constexpr int W = 64, H = 64;
    std::vector<uint8_t> img(W * H * 4, 0);
    auto setPx = [&](int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
        if (x < 0 || x >= W || y < 0 || y >= H) return;
        const size_t i = (static_cast<size_t>(y) * W + static_cast<size_t>(x)) * 4u;
        img[i] = r; img[i + 1] = g; img[i + 2] = b; img[i + 3] = a;
    };
    auto fillArm = [&](int ox, int oy) {
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 16; ++x) {
                const bool weaveA = (((x * 37) ^ (y * 17)) & 3) == 0;
                const bool weaveB = (((x + y) & 1) == 0);
                const bool seam = (x % 4 == 0);
                if (y >= 14) {
                    // Warm skin fingertips on fingerless tactical glove
                    const uint8_t r = weaveA ? 206 : 194;
                    const uint8_t g = weaveA ? 160 : 148;
                    const uint8_t b = weaveA ? 126 : 114;
                    setPx(ox + x, oy + y, r, g, b, 255);
                } else if (y == 12) {
                    // Padded knuckle guard bar
                    const uint8_t c = weaveB ? 112 : 98;
                    setPx(ox + x, oy + y, c, c + 3, c + 6, 255);
                } else if (y >= 11) {
                    // Tactical slate-charcoal glove body
                    const uint8_t c = weaveA ? 86 : 74;
                    setPx(ox + x, oy + y, c, c + 2, c + 5, 255);
                } else if (y == 10) {
                    // Tan velcro wrist strap
                    setPx(ox + x, oy + y, 134, 122, 98, 255);
                } else if (y == 9) {
                    // Subtle sleeve cuff fold shadow
                    setPx(ox + x, oy + y, 76, 86, 70, 255);
                } else {
                    // Bright, readable ranger-green / olive-drab combat jacket sleeve
                    const int delta = (weaveA ? 10 : 0) - (seam ? 12 : 0) + (weaveB ? 4 : -2);
                    const auto clampB = [](int v) -> uint8_t {
                        return static_cast<uint8_t>(std::clamp(v, 0, 255));
                    };
                    setPx(ox + x, oy + y, clampB(106 + delta), clampB(118 + delta), clampB(96 + delta), 255);
                }
            }
        }
        // Bottom cap of glove (uv x: 8..12, y: 0..4)
        for (int y = 0; y < 4; ++y) {
            for (int x = 8; x < 12; ++x) {
                setPx(ox + x, oy + y, 184, 142, 110, 255);
            }
        }
        // Shoulder cap (uv x: 4..8, y: 0..4)
        for (int y = 0; y < 4; ++y) {
            for (int x = 4; x < 8; ++x) {
                setPx(ox + x, oy + y, 102, 114, 92, 255);
            }
        }
    };
    // Right arm base (40, 16) and Left arm base (32, 48)
    fillArm(40, 16);
    fillArm(32, 48);
    return img;
}

// Generates a crisp 64x64 procedural warm radial star muzzle flash texture as fallback.
std::vector<uint8_t> buildProceduralFlash() {
    constexpr int S = 64;
    std::vector<uint8_t> img(S * S * 4, 0);
    for (int y = 0; y < S; ++y) {
        for (int x = 0; x < S; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(S) * 2.0f - 1.0f;
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(S) * 2.0f - 1.0f;
            const float r = std::sqrt(u * u + v * v);
            const float ang = std::atan2(v, u);
            const float rays = 0.55f + 0.45f * std::pow(std::fabs(std::cos(ang * 3.0f)), 2.5f);
            const float core = std::exp(-r * r * 10.0f);
            const float halo = std::clamp(1.0f - r / std::max(0.2f, rays), 0.0f, 1.0f);
            const float val = std::clamp(core + halo * halo * 0.85f, 0.0f, 1.0f);
            const float cr = std::clamp(val * 1.4f, 0.0f, 1.0f);
            const float cg = std::clamp(core * 1.2f + halo * 0.65f, 0.0f, 1.0f);
            const float cb = std::clamp(core * 0.95f + halo * 0.15f, 0.0f, 1.0f);
            const size_t i = (static_cast<size_t>(y) * S + static_cast<size_t>(x)) * 4u;
            img[i] = static_cast<uint8_t>(cr * 255.0f);
            img[i + 1] = static_cast<uint8_t>(cg * 255.0f);
            img[i + 2] = static_cast<uint8_t>(cb * 255.0f);
            img[i + 3] = static_cast<uint8_t>(val * 255.0f);
        }
    }
    return img;
}

struct GpuGroupRange {
    int bone = -1;
    bool illuminated = false;
    GLsizei indexCount = 0;
    size_t indexByteOffset = 0;
};

struct GpuGunMesh {
    uint64_t assetKey = 0;
    std::string displayId;
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint ebo = 0;
    GLuint tex = 0;
    GLuint flashTex = 0;
    std::vector<GpuGroupRange> groups;

    void destroy(bool currentContextValid) {
        if (currentContextValid) {
            if (vao) glDeleteVertexArrays(1, &vao);
            if (vbo) glDeleteBuffers(1, &vbo);
            if (ebo) glDeleteBuffers(1, &ebo);
            if (tex) glDeleteTextures(1, &tex);
            if (flashTex) glDeleteTextures(1, &flashTex);
        }
        assetKey = 0;
        displayId.clear();
        vao = vbo = ebo = tex = flashTex = 0;
        groups.clear();
    }
};

struct PackedVert {
    float px, py, pz;
    float u, v;
    float nx, ny, nz;
};
static_assert(sizeof(PackedVert) == 32);

using EglSwapBuffersFn = EGLBoolean (*)(EGLDisplay, EGLSurface);
using GlClearFn = void (*)(GLbitfield);
using GlClearBufferfvFn = void (*)(GLenum, GLint, const GLfloat*);
using GlClearBufferfiFn = void (*)(GLenum, GLint, GLfloat, GLint);

std::mutex gHookMutex;
void* gEglSwapTarget = nullptr;
EglSwapBuffersFn gOrigEglSwap = nullptr;
void* gGlClearTarget = nullptr;
GlClearFn gOrigGlClear = nullptr;
void* gGlClearBufFvTarget = nullptr;
GlClearBufferfvFn gOrigGlClearBufFv = nullptr;
void* gGlClearBufFiTarget = nullptr;
GlClearBufferfiFn gOrigGlClearBufFi = nullptr;

thread_local bool tInOurGl = false;

glm::mat3 safeNormalMatrix(const glm::mat4& mv) {
    const glm::mat3 upper(mv);
    const float det = glm::determinant(upper);
    if (std::isfinite(det) && std::fabs(det) > 1e-7f) {
        return glm::transpose(glm::inverse(upper));
    }
    return upper;
}

glm::mat4 proceduralMeleeTransform(float p) {
    if (p < 0.0f || p > 1.0f) return glm::mat4(1.0f);
    // Smooth 3-phase tactical stock / gun bash:
    //   0.00..0.22: pull-back anticipation
    //   0.22..0.48: fast forward-left thrust + diagonal cant
    //   0.48..1.00: damped recovery back to ready
    float thrust = 0.0f;
    float side = 0.0f;
    float lift = 0.0f;
    float yawDeg = 0.0f;
    float pitchDeg = 0.0f;
    float rollDeg = 0.0f;

    auto smoothstep = [](float t) {
        t = std::clamp(t, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };

    if (p < 0.22f) {
        const float u = smoothstep(p / 0.22f);
        thrust = 0.07f * u;
        side = 0.06f * u;
        lift = -0.02f * u;
        yawDeg = -14.0f * u;
        pitchDeg = 8.0f * u;
        rollDeg = -12.0f * u;
    } else if (p < 0.48f) {
        const float u = smoothstep((p - 0.22f) / 0.26f);
        thrust = 0.07f * (1.0f - u) - 0.26f * u;
        side = 0.06f * (1.0f - u) - 0.19f * u;
        lift = -0.02f * (1.0f - u) + 0.045f * u;
        yawDeg = -14.0f * (1.0f - u) + 34.0f * u;
        pitchDeg = 8.0f * (1.0f - u) - 16.0f * u;
        rollDeg = -12.0f * (1.0f - u) + 28.0f * u;
    } else {
        const float u = smoothstep((p - 0.48f) / 0.52f);
        const float r = 1.0f - u;
        thrust = -0.26f * r;
        side = -0.19f * r;
        lift = 0.045f * r;
        yawDeg = 34.0f * r;
        pitchDeg = -16.0f * r;
        rollDeg = 28.0f * r;
    }

    glm::mat4 m(1.0f);
    m = glm::translate(m, glm::vec3(side, lift, thrust));
    m = glm::rotate(m, glm::radians(yawDeg), glm::vec3(0.0f, 1.0f, 0.0f));
    m = glm::rotate(m, glm::radians(pitchDeg), glm::vec3(1.0f, 0.0f, 0.0f));
    m = glm::rotate(m, glm::radians(rollDeg), glm::vec3(0.0f, 0.0f, 1.0f));
    return m;
}

} // namespace

struct GunRenderer3D::Impl {
    SnapshotFn snapshotFn;
    std::mutex frameMutex; // clear/swap hooks may be invoked by different EGL worker threads
    std::atomic<bool> hookInstalled{false};
    std::atomic<bool> preUiHookInstalled{false};
    std::atomic<bool> drewPreUi{false};
    std::atomic<bool> enabled{true};
    std::atomic<bool> armsEnabled{true};
    std::atomic<bool> shellsEnabled{true};
    std::atomic<bool> turnInertiaEnabled{true};
    std::atomic<bool> laserEnabled{true};
    std::atomic<int> laserColorOverride{-1}; // -1 = Pack Default, >=0 = 0xRRGGBB override (upstream gun/LaserColor.h)
    std::atomic<bool> syncArmSkinEnabled{true};
    std::atomic<bool> dynamicLightingEnabled{true};
    std::atomic<bool> scopeThermalEnabled{true};
    std::atomic<int> thermalModeOverride{0}; // 0=Auto, 1=WhiteHot, 2=BlackHot, 3=Ironbow, 4=NvgGreen, 5=NvgWhite
    std::atomic<bool> expScopeLensEnabled{true};
    std::atomic<bool> hasPlayerSkin{false};
    std::mutex skinMutex;
    RawRgbaTexture pendingPlayerSkin;
    bool pendingPlayerSkinDirty = false;
    std::atomic<bool> inMenu{false};
    std::atomic<bool> inWorld{false};
    std::atomic<bool> firstPerson{true};
    std::atomic<bool> glReady{false};
    std::atomic<int> viewportW{0};
    std::atomic<int> viewportH{0};
    std::atomic<uint64_t> framesDrawn{0};
    std::atomic<uint32_t> lastDrawCalls{0};
    std::atomic<uint32_t> lastTriangles{0};
    std::atomic<uint32_t> activeShellsCount{0};
    std::atomic<uint32_t> drawnAttachmentsCount{0};
    mutable std::mutex infoMutex;
    std::string loadedModel;

    // Pre-UI 3D pass boundary tracking (matches Bedrock RenderDragon GLES3 frame flow)
    EGLSurface trackedSurface = EGL_NO_SURFACE;
    bool sceneStarted = false;
    bool drewThisFrame = false;
    GLint worldFbo = -1;
    GLint sceneStartProgram = 0;
    int sceneSurfW = 0;
    int sceneSurfH = 0;

    // Strictly owned by the EGL render thread (reset when EGLContext changes)
    EGLContext boundCtx = EGL_NO_CONTEXT;
    bool initFailed = false;
    GLuint gunProg = 0;
    GLint uGunMvp = -1, uGunMv = -1, uGunNormalMat = -1, uGunTex = -1, uGunEnvLightTex = -1;
    GLint uGunIllum = -1, uGunAlphaCut = -1, uGunAlphaMul = -1, uGunFlashGlow = -1;
    GLint uGunDynamicLight = -1, uGunMinAmbient = -1;

    GLuint scopeVisionProg = 0;
    GLint uSvSceneTex = -1, uSvMode = -1, uSvGain = -1, uSvNoise = -1;
    GLint uSvTime = -1, uSvAspect = -1, uSvTexel = -1, uSvTint = -1, uSvLensParams = -1;

    // 16x16 mipmapped dynamic scene light probe (zero CPU stall!)
    GLuint envLightFbo = 0, envLightTex = 0;
    bool envLightValid = false;

    // Full-resolution GPU copy of rendered world backbuffer for thermal/NVG/optical scopes
    GLuint scopeBgFbo = 0, scopeBgTex = 0;
    int scopeBgW = 0, scopeBgH = 0;
    bool scopeBgValid = false;

    // Synced Minecraft player skin texture for 1P arms
    GLuint playerSkinTex = 0;

    GLuint flashProg = 0;
    GLint uFlashMvp = -1, uFlashTex = -1, uFlashIntensity = -1;
    GLuint flashVao = 0, flashVbo = 0;
    GLuint defaultFlashTex = 0;

    GLuint blitProg = 0;
    GLint uBlitTex = -1;
    GLint uBlitLinear = -1;
    GLuint blitVao = 0, blitVbo = 0;

    // Milestone 12: Quarter-res 2-pass separable Gaussian background blur (Refit & Workbench)
    GLuint blurProg = 0;
    GLint uBlurTex = -1;
    GLint uBlurStep = -1;
    GLint uBlurTint = -1;
    GLint uBlurAlpha = -1;
    GLuint blurFbo[2]{0, 0};
    GLuint blurTex[2]{0, 0};
    int blurW = 0, blurH = 0;

    GLuint laserProg = 0;
    GLint uLaserMvp = -1, uLaserColor = -1, uLaserStrength = -1;
    GLuint laserVao = 0, laserVbo = 0, laserEbo = 0;
    GLsizei laserIndexCount = 0;

    GLuint lensProg = 0;
    GLint uLensColor = -1, uLensCenter = -1, uLensAspect = -1, uLensRadius = -1, uLensVignette = -1;

    // Dedicated RGBA8 + DEPTH24_STENCIL8 offscreen FBO (hardware optic stencil clipping)
    GLuint fbo = 0, fboColor = 0, fboDepth = 0;
    bool fboHasStencil = false;
    int fboW = 0, fboH = 0;

    // Tactical first-person player arms (Left + Right)
    GLuint armVao[2]{0, 0};
    GLuint armVbo[2]{0, 0};
    GLuint armEbo[2]{0, 0};
    GLsizei armIndexCount[2]{0, 0};
    GLuint armTex = 0;

    GpuGunMesh activeGun;
    GpuGunMesh activeShell;
    std::array<GpuGunMesh, 6> activeAtts;
    model::BoneFrame boneFrame;
    model::BoneFrame attFrame;
    model::BoneFrame shellFrame;
    model::shell::Queue shellQueue;
    struct ActiveTracer {
        glm::vec3 startMuzzle{0.0f};
        glm::vec3 dir{0.0f, 0.0f, -1.0f};
        glm::vec3 color{1.0f, 0.91f, 0.74f};
        float speed = 120.0f;
        float gravity = 0.08f;
        float size = 1.0f;
        float ageSec = 0.0f;
        float maxAgeSec = 0.55f;
        float dist = 0.0f;
    };
    std::vector<ActiveTracer> activeTracers;
    model::ScopeViewSwitcher scopeViewSwitcher;
    uint64_t lastScopeAttKey = 0;
    model::AimDynamics aimFovDynamics{1.2f, 1.2f, 0.5f};
    uint64_t lastFovAssetKey = 0;
    float lastIdleTime = -1.0f;

    void resetHandlesForNewContext(bool deleteInCurrent) {
        activeGun.destroy(deleteInCurrent);
        activeShell.destroy(deleteInCurrent);
        for (auto& a : activeAtts) a.destroy(deleteInCurrent);
        shellQueue.clear();
        activeTracers.clear();
        if (deleteInCurrent) {
            if (fbo) glDeleteFramebuffers(1, &fbo);
            if (fboColor) glDeleteTextures(1, &fboColor);
            if (fboDepth) glDeleteRenderbuffers(1, &fboDepth);
            if (gunProg) glDeleteProgram(gunProg);
            if (flashProg) glDeleteProgram(flashProg);
            if (blitProg) glDeleteProgram(blitProg);
            if (laserProg) glDeleteProgram(laserProg);
            if (lensProg) glDeleteProgram(lensProg);
            if (flashVao) glDeleteVertexArrays(1, &flashVao);
            if (flashVbo) glDeleteBuffers(1, &flashVbo);
            if (defaultFlashTex) glDeleteTextures(1, &defaultFlashTex);
            if (blitVao) glDeleteVertexArrays(1, &blitVao);
            if (blitVbo) glDeleteBuffers(1, &blitVbo);
            if (laserVao) glDeleteVertexArrays(1, &laserVao);
            if (laserVbo) glDeleteBuffers(1, &laserVbo);
            if (laserEbo) glDeleteBuffers(1, &laserEbo);
            for (int i = 0; i < 2; ++i) {
                if (armVao[i]) glDeleteVertexArrays(1, &armVao[i]);
                if (armVbo[i]) glDeleteBuffers(1, &armVbo[i]);
                if (armEbo[i]) glDeleteBuffers(1, &armEbo[i]);
            }
            if (armTex) glDeleteTextures(1, &armTex);
            if (playerSkinTex) glDeleteTextures(1, &playerSkinTex);
            if (scopeVisionProg) glDeleteProgram(scopeVisionProg);
            if (envLightFbo) glDeleteFramebuffers(1, &envLightFbo);
            if (envLightTex) glDeleteTextures(1, &envLightTex);
            if (scopeBgFbo) glDeleteFramebuffers(1, &scopeBgFbo);
            if (scopeBgTex) glDeleteTextures(1, &scopeBgTex);
            if (blurProg) glDeleteProgram(blurProg);
            for (int i = 0; i < 2; ++i) {
                if (blurFbo[i]) glDeleteFramebuffers(1, &blurFbo[i]);
                if (blurTex[i]) glDeleteTextures(1, &blurTex[i]);
            }
        }
        fbo = fboColor = fboDepth = 0;
        fboHasStencil = false;
        fboW = fboH = 0;
        envLightFbo = envLightTex = 0;
        envLightValid = false;
        scopeBgFbo = scopeBgTex = 0;
        scopeBgW = scopeBgH = 0;
        scopeBgValid = false;
        blurProg = 0;
        blurFbo[0] = blurFbo[1] = 0;
        blurTex[0] = blurTex[1] = 0;
        blurW = blurH = 0;
        gunProg = flashProg = blitProg = laserProg = lensProg = scopeVisionProg = 0;
        flashVao = flashVbo = defaultFlashTex = 0;
        blitVao = blitVbo = 0;
        laserVao = laserVbo = laserEbo = 0;
        laserIndexCount = 0;
        for (int i = 0; i < 2; ++i) {
            armVao[i] = armVbo[i] = armEbo[i] = 0;
            armIndexCount[i] = 0;
        }
        armTex = 0;
        playerSkinTex = 0;
        {
            std::lock_guard slock(skinMutex);
            if (!pendingPlayerSkin.rgba.empty()) pendingPlayerSkinDirty = true;
        }
        initFailed = false;
        glReady.store(false, std::memory_order_relaxed);
    }

    bool ensureGlInit(EGLContext ctx) {
        if (ctx == EGL_NO_CONTEXT) return false;
        if (ctx != boundCtx) {
            // New/recreated Android EGL context: do NOT delete old IDs belonging to dead context.
            resetHandlesForNewContext(false);
            boundCtx = ctx;
        }
        if (gunProg) return true;
        if (initFailed) return false;

        const char* ver = reinterpret_cast<const char*>(glGetString(GL_VERSION));
        __android_log_print(ANDROID_LOG_INFO, kTag, "Initializing GLES3 3D viewmodel renderer (%s)", ver ? ver : "?");

        gunProg = linkProgram(kGunVertSrc, kGunFragSrc);
        flashProg = linkProgram(kFlashVertSrc, kFlashFragSrc);
        blitProg = linkProgram(kBlitVertSrc, kBlitFragSrc);
        if (!gunProg || !flashProg || !blitProg) {
            initFailed = true;
            resetHandlesForNewContext(true);
            return false;
        }

        uGunMvp = glGetUniformLocation(gunProg, "u_mvp");
        uGunMv = glGetUniformLocation(gunProg, "u_mv");
        uGunNormalMat = glGetUniformLocation(gunProg, "u_normalMat");
        uGunTex = glGetUniformLocation(gunProg, "u_tex");
        uGunEnvLightTex = glGetUniformLocation(gunProg, "u_envLightTex");
        uGunIllum = glGetUniformLocation(gunProg, "u_illum");
        uGunAlphaCut = glGetUniformLocation(gunProg, "u_alphaCut");
        uGunAlphaMul = glGetUniformLocation(gunProg, "u_alphaMul");
        uGunFlashGlow = glGetUniformLocation(gunProg, "u_flashGlow");
        uGunDynamicLight = glGetUniformLocation(gunProg, "u_dynamicLight");
        uGunMinAmbient = glGetUniformLocation(gunProg, "u_minAmbient");

        // Milestone 10: real-time thermal/NVG/optical scope lens post-process shader
        scopeVisionProg = linkProgram(kBlitVertSrc, kScopeVisionFragSrc);
        if (scopeVisionProg) {
            uSvSceneTex = glGetUniformLocation(scopeVisionProg, "u_sceneTex");
            uSvMode = glGetUniformLocation(scopeVisionProg, "u_mode");
            uSvGain = glGetUniformLocation(scopeVisionProg, "u_gain");
            uSvNoise = glGetUniformLocation(scopeVisionProg, "u_noise");
            uSvTime = glGetUniformLocation(scopeVisionProg, "u_time");
            uSvAspect = glGetUniformLocation(scopeVisionProg, "u_aspect");
            uSvTexel = glGetUniformLocation(scopeVisionProg, "u_texel");
            uSvTint = glGetUniformLocation(scopeVisionProg, "u_tint");
            uSvLensParams = glGetUniformLocation(scopeVisionProg, "u_lensParams");
            __android_log_print(ANDROID_LOG_INFO, kTag, "Scope thermal/NVG post-process shader compiled OK");
        } else {
            __android_log_print(ANDROID_LOG_WARN, kTag, "Scope thermal/NVG shader failed; using tint fallback");
        }

        // Milestone 10: 16x16 mipmapped GPU ambient scene light probe FBO
        {
            glGenTextures(1, &envLightTex);
            glBindTexture(GL_TEXTURE_2D, envLightTex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            std::vector<uint8_t> white(16 * 16 * 4, 255u);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, white.data());
            glGenerateMipmap(GL_TEXTURE_2D);
            glGenFramebuffers(1, &envLightFbo);
            glBindFramebuffer(GL_FRAMEBUFFER, envLightFbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, envLightTex, 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                glDeleteFramebuffers(1, &envLightFbo);
                envLightFbo = 0;
            }
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
        }

        uFlashMvp = glGetUniformLocation(flashProg, "u_mvp");
        uFlashTex = glGetUniformLocation(flashProg, "u_tex");
        uFlashIntensity = glGetUniformLocation(flashProg, "u_intensity");

        uBlitTex = glGetUniformLocation(blitProg, "u_tex");
        uBlitLinear = glGetUniformLocation(blitProg, "u_linearOut");

        // M12: Separable 9-tap Gaussian blur shader for Refit & Workbench frosted background
        static constexpr const char* kBlurFragSrc = R"GLSL(#version 300 es
precision mediump float;
in vec2 v_uv;
uniform sampler2D u_tex;
uniform vec2 u_step;
uniform vec3 u_tint;
uniform float u_alpha;
out vec4 fragColor;
void main() {
    vec3 c = texture(u_tex, v_uv).rgb * 0.2270270;
    c += texture(u_tex, clamp(v_uv + u_step * 1.3846154, vec2(0.002), vec2(0.998))).rgb * 0.3162162;
    c += texture(u_tex, clamp(v_uv - u_step * 1.3846154, vec2(0.002), vec2(0.998))).rgb * 0.3162162;
    c += texture(u_tex, clamp(v_uv + u_step * 3.2307692, vec2(0.002), vec2(0.998))).rgb * 0.0702703;
    c += texture(u_tex, clamp(v_uv - u_step * 3.2307692, vec2(0.002), vec2(0.998))).rgb * 0.0702703;
    fragColor = vec4(c * u_tint, u_alpha);
}
)GLSL";
        blurProg = linkProgram(kBlitVertSrc, kBlurFragSrc);
        if (blurProg) {
            uBlurTex = glGetUniformLocation(blurProg, "u_tex");
            uBlurStep = glGetUniformLocation(blurProg, "u_step");
            uBlurTint = glGetUniformLocation(blurProg, "u_tint");
            uBlurAlpha = glGetUniformLocation(blurProg, "u_alpha");
        }

        // Optional additive laser beam shader + unit quad beam VAO (upstream LaserBeam.h)
        laserProg = linkProgram(kLaserVertSrc, kLaserFragSrc);
        if (laserProg) {
            uLaserMvp = glGetUniformLocation(laserProg, "u_mvp");
            uLaserColor = glGetUniformLocation(laserProg, "u_color");
            uLaserStrength = glGetUniformLocation(laserProg, "u_strength");
            const auto unit = model::laser::unitBeamVertices(true);
            struct BeamPack { float x, y, z, a; };
            std::array<BeamPack, 32> bv{};
            for (size_t i = 0; i < unit.size(); ++i) {
                bv[i] = {unit[i].pos.x, unit[i].pos.y, unit[i].pos.z, unit[i].alpha};
            }
            std::array<uint16_t, 48> bi{};
            for (uint16_t q = 0; q < 8; ++q) {
                const uint16_t b = static_cast<uint16_t>(q * 4);
                bi[q * 6 + 0] = b;
                bi[q * 6 + 1] = static_cast<uint16_t>(b + 1);
                bi[q * 6 + 2] = static_cast<uint16_t>(b + 2);
                bi[q * 6 + 3] = b;
                bi[q * 6 + 4] = static_cast<uint16_t>(b + 2);
                bi[q * 6 + 5] = static_cast<uint16_t>(b + 3);
            }
            glGenVertexArrays(1, &laserVao);
            glGenBuffers(1, &laserVbo);
            glGenBuffers(1, &laserEbo);
            glBindVertexArray(laserVao);
            glBindBuffer(GL_ARRAY_BUFFER, laserVbo);
            glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(sizeof(bv)), bv.data(), GL_STATIC_DRAW);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, laserEbo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(sizeof(bi)), bi.data(), GL_STATIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(BeamPack), reinterpret_cast<void*>(0));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, sizeof(BeamPack), reinterpret_cast<void*>(12));
            laserIndexCount = static_cast<GLsizei>(bi.size());
        }

        // Milestone 9: Optional 2D optic eye-box iris & lens tint shader (shares blitVao)
        lensProg = linkProgram(kLensVertSrc, kLensFragSrc);
        if (lensProg) {
            uLensColor = glGetUniformLocation(lensProg, "u_color");
            uLensCenter = glGetUniformLocation(lensProg, "u_center");
            uLensAspect = glGetUniformLocation(lensProg, "u_aspect");
            uLensRadius = glGetUniformLocation(lensProg, "u_radius");
            uLensVignette = glGetUniformLocation(lensProg, "u_vignette");
        }

        // Fullscreen blit quad
        static constexpr float kBlitVerts[] = {
            -1.0f, -1.0f, 0.0f, 0.0f,
             1.0f, -1.0f, 1.0f, 0.0f,
             1.0f,  1.0f, 1.0f, 1.0f,
            -1.0f, -1.0f, 0.0f, 0.0f,
             1.0f,  1.0f, 1.0f, 1.0f,
            -1.0f,  1.0f, 0.0f, 1.0f,
        };
        glGenVertexArrays(1, &blitVao);
        glGenBuffers(1, &blitVbo);
        glBindVertexArray(blitVao);
        glBindBuffer(GL_ARRAY_BUFFER, blitVbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(kBlitVerts), kBlitVerts, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void*>(2 * sizeof(float)));

        // Muzzle flash quad (XY plane centered at origin)
        static constexpr float kFlashVerts[] = {
            -0.5f, -0.5f, 0.0f, 0.0f, 1.0f,
             0.5f, -0.5f, 0.0f, 1.0f, 1.0f,
             0.5f,  0.5f, 0.0f, 1.0f, 0.0f,
            -0.5f, -0.5f, 0.0f, 0.0f, 1.0f,
             0.5f,  0.5f, 0.0f, 1.0f, 0.0f,
            -0.5f,  0.5f, 0.0f, 0.0f, 0.0f,
        };
        glGenVertexArrays(1, &flashVao);
        glGenBuffers(1, &flashVbo);
        glBindVertexArray(flashVao);
        glBindBuffer(GL_ARRAY_BUFFER, flashVbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(kFlashVerts), kFlashVerts, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), reinterpret_cast<void*>(3 * sizeof(float)));

        auto procFlash = buildProceduralFlash();
        defaultFlashTex = uploadRgbaTexture(procFlash.data(), 64, 64, true);

        // Tactical first-person player arms using exact upstream playerArmVertices()
        auto armSkin = buildTacticalArmSkin();
        armTex = uploadRgbaTexture(armSkin.data(), 64, 64, false);
        for (int s = 0; s < 2; ++s) {
            const auto armSide = (s == 0) ? model::Arm::Left : model::Arm::Right;
            auto verts = model::playerArmVertices(armSide, false, false, {64, 64}, 0.0f);
            std::vector<PackedVert> pv;
            std::vector<uint16_t> idx;
            pv.reserve(verts.size());
            idx.reserve((verts.size() / 4) * 6);
            for (const auto& v : verts) {
                pv.push_back({v.pos.x, v.pos.y, v.pos.z, v.uv.x, v.uv.y, v.normal.x, v.normal.y, v.normal.z});
            }
            for (size_t q = 0; q + 3 < pv.size(); q += 4) {
                const auto b = static_cast<uint16_t>(q);
                idx.push_back(b); idx.push_back(b + 1); idx.push_back(b + 2);
                idx.push_back(b); idx.push_back(b + 2); idx.push_back(b + 3);
            }
            glGenVertexArrays(1, &armVao[s]);
            glGenBuffers(1, &armVbo[s]);
            glGenBuffers(1, &armEbo[s]);
            glBindVertexArray(armVao[s]);
            glBindBuffer(GL_ARRAY_BUFFER, armVbo[s]);
            glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(pv.size() * sizeof(PackedVert)), pv.data(), GL_STATIC_DRAW);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, armEbo[s]);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(idx.size() * sizeof(uint16_t)), idx.data(), GL_STATIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(0));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(12));
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(20));
            armIndexCount[s] = static_cast<GLsizei>(idx.size());
        }

        glReady.store(true, std::memory_order_relaxed);
        return true;
    }

    bool ensureFbo(int targetW, int targetH) {
        // Keep sharp resolution while capping ultra-high 4K panels gently for steady 60 FPS.
        int w = targetW;
        int h = targetH;
        const int maxDim = 1920;
        if (w > maxDim || h > maxDim) {
            const float s = static_cast<float>(maxDim) / static_cast<float>(std::max(w, h));
            w = std::max(320, static_cast<int>(w * s));
            h = std::max(180, static_cast<int>(h * s));
        }
        if (fbo && fboW == w && fboH == h) return true;

        if (fbo) glDeleteFramebuffers(1, &fbo);
        if (fboColor) glDeleteTextures(1, &fboColor);
        if (fboDepth) glDeleteRenderbuffers(1, &fboDepth);
        fbo = fboColor = fboDepth = 0;

        glGenTextures(1, &fboColor);
        glBindTexture(GL_TEXTURE_2D, fboColor);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

        glGenRenderbuffers(1, &fboDepth);
        glBindRenderbuffer(GL_RENDERBUFFER, fboDepth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);

        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fboColor, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, fboDepth);
        fboHasStencil = true;

        GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            __android_log_print(ANDROID_LOG_WARN, kTag,
                "DEPTH24_STENCIL8 FBO incomplete (0x%x), retrying DEPTH_COMPONENT24 (%dx%d)", status, w, h);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
            glBindRenderbuffer(GL_RENDERBUFFER, fboDepth);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, fboDepth);
            fboHasStencil = false;
            status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        }
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "Offscreen FBO incomplete: 0x%x (%dx%d)", status, w, h);
            glDeleteFramebuffers(1, &fbo);
            glDeleteTextures(1, &fboColor);
            glDeleteRenderbuffers(1, &fboDepth);
            fbo = fboColor = fboDepth = 0;
            fboHasStencil = false;
            fboW = fboH = 0;
            return false;
        }
        __android_log_print(ANDROID_LOG_INFO, kTag, "Offscreen FBO ready: %dx%d stencil=%d", w, h, fboHasStencil ? 1 : 0);
        fboW = w;
        fboH = h;
        return true;
    }

    bool ensureRigidMeshUploaded(
        GpuGunMesh& slot,
        uint64_t assetKey,
        const std::string& label,
        const model::RigidGunModel& rigid,
        const RawRgbaTexture& tex
    ) {
        if (assetKey == 0) {
            slot.destroy(true);
            return false;
        }
        if (slot.assetKey == assetKey && slot.vao != 0) return true;
        slot.destroy(true);

        std::vector<PackedVert> verts;
        std::vector<uint32_t> indices;
        size_t totalVerts = 0;
        for (const auto& g : rigid.groups) totalVerts += g.vertices.size();
        if (totalVerts == 0 || tex.rgba.empty() || tex.width <= 0 || tex.height <= 0) return false;

        verts.reserve(totalVerts);
        indices.reserve((totalVerts / 4) * 6);
        slot.groups.reserve(rigid.groups.size());

        for (const auto& g : rigid.groups) {
            if (g.vertices.size() < 4) continue;
            const size_t firstIdx = indices.size();
            const uint32_t baseV = static_cast<uint32_t>(verts.size());
            for (const auto& v : g.vertices) {
                verts.push_back({v.pos.x, v.pos.y, v.pos.z, v.uv.x, v.uv.y, v.normal.x, v.normal.y, v.normal.z});
            }
            const size_t quads = g.vertices.size() / 4;
            for (size_t q = 0; q < quads; ++q) {
                const uint32_t b = baseV + static_cast<uint32_t>(q * 4);
                indices.push_back(b); indices.push_back(b + 1); indices.push_back(b + 2);
                indices.push_back(b); indices.push_back(b + 2); indices.push_back(b + 3);
            }
            slot.groups.push_back(GpuGroupRange{
                g.bone,
                g.illuminated,
                static_cast<GLsizei>(indices.size() - firstIdx),
                firstIdx * sizeof(uint32_t),
            });
        }
        if (indices.empty()) return false;

        glGenVertexArrays(1, &slot.vao);
        glGenBuffers(1, &slot.vbo);
        glGenBuffers(1, &slot.ebo);
        glBindVertexArray(slot.vao);
        glBindBuffer(GL_ARRAY_BUFFER, slot.vbo);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(PackedVert)), verts.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, slot.ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * sizeof(uint32_t)), indices.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(12));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(20));

        slot.tex = uploadRgbaTexture(tex.rgba.data(), tex.width, tex.height, false);
        slot.assetKey = assetKey;
        slot.displayId = label;
        return slot.tex != 0;
    }

    bool ensureGunUploaded(const GunModelAsset& asset) {
        if (activeGun.assetKey == asset.assetKey && activeGun.vao != 0) return true;
        activeGun.destroy(true);

        std::vector<PackedVert> verts;
        std::vector<uint32_t> indices;
        size_t totalVerts = 0;
        for (const auto& g : asset.rigid.groups) totalVerts += g.vertices.size();
        if (totalVerts == 0 || asset.gunTexture.rgba.empty()) return false;

        verts.reserve(totalVerts);
        indices.reserve((totalVerts / 4) * 6);
        activeGun.groups.reserve(asset.rigid.groups.size());

        for (const auto& g : asset.rigid.groups) {
            if (g.vertices.size() < 4) continue;
            const size_t firstIdx = indices.size();
            const uint32_t baseV = static_cast<uint32_t>(verts.size());
            for (const auto& v : g.vertices) {
                verts.push_back({v.pos.x, v.pos.y, v.pos.z, v.uv.x, v.uv.y, v.normal.x, v.normal.y, v.normal.z});
            }
            const size_t quads = g.vertices.size() / 4;
            for (size_t q = 0; q < quads; ++q) {
                const uint32_t b = baseV + static_cast<uint32_t>(q * 4);
                indices.push_back(b); indices.push_back(b + 1); indices.push_back(b + 2);
                indices.push_back(b); indices.push_back(b + 2); indices.push_back(b + 3);
            }
            activeGun.groups.push_back(GpuGroupRange{
                g.bone,
                g.illuminated,
                static_cast<GLsizei>(indices.size() - firstIdx),
                firstIdx * sizeof(uint32_t),
            });
        }
        if (indices.empty()) return false;

        glGenVertexArrays(1, &activeGun.vao);
        glGenBuffers(1, &activeGun.vbo);
        glGenBuffers(1, &activeGun.ebo);
        glBindVertexArray(activeGun.vao);
        glBindBuffer(GL_ARRAY_BUFFER, activeGun.vbo);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(PackedVert)), verts.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, activeGun.ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * sizeof(uint32_t)), indices.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(12));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(PackedVert), reinterpret_cast<void*>(20));

        activeGun.tex = uploadRgbaTexture(
            asset.gunTexture.rgba.data(),
            asset.gunTexture.width,
            asset.gunTexture.height,
            false // Crisp voxel-tactical pixel art
        );
        if (!asset.muzzleTexture.rgba.empty()) {
            activeGun.flashTex = uploadRgbaTexture(
                asset.muzzleTexture.rgba.data(),
                asset.muzzleTexture.width,
                asset.muzzleTexture.height,
                true
            );
        }

        activeGun.assetKey = asset.assetKey;
        activeGun.displayId = asset.displayId;
        {
            std::lock_guard lock(infoMutex);
            loadedModel = asset.displayId;
        }
        __android_log_print(
            ANDROID_LOG_INFO, kTag,
            "Uploaded 3D gun '%s': %zu groups, %zu verts, %zu tris, tex=%dx%d",
            asset.displayId.c_str(),
            activeGun.groups.size(),
            verts.size(),
            indices.size() / 3,
            asset.gunTexture.width,
            asset.gunTexture.height
        );
        return true;
    }

    void beforeClear(GLbitfield mask) {
        std::unique_lock frameLock(frameMutex, std::try_to_lock);
        if (!frameLock.owns_lock()) return;
        if (!enabled.load(std::memory_order_relaxed)) return;
        if (inMenu.load(std::memory_order_relaxed)) return;
        if (!inWorld.load(std::memory_order_relaxed)) return;
        if (!firstPerson.load(std::memory_order_relaxed)) return;
        if (!snapshotFn) return;

        const bool colorClear = (mask & GL_COLOR_BUFFER_BIT) != 0;
        const bool depthClear = (mask & GL_DEPTH_BUFFER_BIT) != 0;
        if (!colorClear && (!depthClear || !sceneStarted || drewThisFrame)) return;

        EGLContext ctx = eglGetCurrentContext();
        EGLSurface surface = eglGetCurrentSurface(EGL_DRAW);
        EGLDisplay dpy = eglGetCurrentDisplay();
        if (ctx == EGL_NO_CONTEXT || surface == EGL_NO_SURFACE || dpy == EGL_NO_DISPLAY) return;

        const bool sameSurface = (ctx == boundCtx && surface == trackedSurface);
        if (sameSurface && drewThisFrame) return;

        GLint vp[4]{};
        glGetIntegerv(GL_VIEWPORT, vp);
        EGLint w = sceneSurfW;
        EGLint h = sceneSurfH;
        if (colorClear || !sameSurface || w < 320 || h < 180) {
            if (!eglQuerySurface(dpy, surface, EGL_WIDTH, &w) ||
                !eglQuerySurface(dpy, surface, EGL_HEIGHT, &h)) {
                return;
            }
        }
        if (w < 320 || h < 180) return;
        if (vp[0] != 0 || vp[1] != 0 || vp[2] != w || vp[3] != h) return;

        if (glIsEnabled(GL_SCISSOR_TEST)) {
            GLint sc[4]{};
            glGetIntegerv(GL_SCISSOR_BOX, sc);
            if (sc[0] > 0 || sc[1] > 0 || sc[0] + sc[2] < w || sc[1] + sc[3] < h) return;
        }

        GLint depthBits = 0;
        glGetIntegerv(GL_DEPTH_BITS, &depthBits);
        if (depthBits == 0) return;

        GLint curFbo = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &curFbo);

        if (!sameSurface) {
            trackedSurface = surface;
            sceneStarted = false;
            drewThisFrame = false;
            worldFbo = -1;
        }

        if (colorClear) {
            if (!drewThisFrame) {
                sceneStarted = true;
                sceneSurfW = w;
                sceneSurfH = h;
                worldFbo = curFbo;
                glGetIntegerv(GL_CURRENT_PROGRAM, &sceneStartProgram);
            }
            return;
        }

        // Depth-only clear on the main world framebuffer after 3D shaders ran ->
        // RenderDragon's exact boundary between the 3D scene pass and the 2D HUD / hotbar!
        if (!sceneStarted || drewThisFrame || curFbo != worldFbo) return;
        GLint sceneProg = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &sceneProg);
        if (!sceneProg || sceneProg == sceneStartProgram) return;

        if (renderIntoTarget(ctx, curFbo, w, h)) {
            drewThisFrame = true;
            drewPreUi.store(true, std::memory_order_relaxed);
        }
    }

    void onSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
        std::unique_lock frameLock(frameMutex, std::try_to_lock);
        if (!frameLock.owns_lock()) return;
        const bool alreadyDrew = drewThisFrame;
        // Reset per-frame tracking for the next frame
        if (surface == trackedSurface || trackedSurface == EGL_NO_SURFACE) {
            sceneStarted = false;
            drewThisFrame = false;
            worldFbo = -1;
        }
        if (alreadyDrew) return;

        if (!enabled.load(std::memory_order_relaxed)) return;
        if (inMenu.load(std::memory_order_relaxed)) return;
        if (!inWorld.load(std::memory_order_relaxed)) return;
        if (!firstPerson.load(std::memory_order_relaxed)) return;
        if (!snapshotFn) return;

        EGLint surfW = 0, surfH = 0;
        if (!eglQuerySurface(dpy, surface, EGL_WIDTH, &surfW) ||
            !eglQuerySurface(dpy, surface, EGL_HEIGHT, &surfH)) {
            return;
        }
        // Ignore tiny offscreen helper surfaces
        if (surfW < 320 || surfH < 180) return;

        EGLContext ctx = eglGetCurrentContext();
        if (ctx == EGL_NO_CONTEXT) return;

        // Fallback path if this frame did not issue a full-screen depth-only pre-UI clear.
        if (renderIntoTarget(ctx, 0, surfW, surfH)) {
            drewPreUi.store(false, std::memory_order_relaxed);
        }
    }

    bool ensureBlurFbos(int surfW, int surfH) {
        if (!blurProg || surfW < 64 || surfH < 64) return false;
        const int wantW = std::max(64, surfW / 4);
        const int wantH = std::max(64, surfH / 4);
        if (blurFbo[0] && blurFbo[1] && blurW == wantW && blurH == wantH) return true;
        for (int i = 0; i < 2; ++i) {
            if (blurFbo[i]) glDeleteFramebuffers(1, &blurFbo[i]);
            if (blurTex[i]) glDeleteTextures(1, &blurTex[i]);
            blurFbo[i] = blurTex[i] = 0;
        }
        blurW = blurH = 0;
        drainGlErrors();
        glGenFramebuffers(2, blurFbo);
        glGenTextures(2, blurTex);
        for (int i = 0; i < 2; ++i) {
            glBindTexture(GL_TEXTURE_2D, blurTex[i]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, wantW, wantH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindFramebuffer(GL_FRAMEBUFFER, blurFbo[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, blurTex[i], 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                for (int k = 0; k < 2; ++k) {
                    if (blurFbo[k]) glDeleteFramebuffers(1, &blurFbo[k]);
                    if (blurTex[k]) glDeleteTextures(1, &blurTex[k]);
                    blurFbo[k] = blurTex[k] = 0;
                }
                return false;
            }
        }
        blurW = wantW;
        blurH = wantH;
        return glGetError() == GL_NO_ERROR;
    }

    // M12: GPU-only quarter-resolution 2-pass separable Gaussian blur over RenderDragon's world buffer.
    // Preserves sharp vanilla hotbar/top bar (drawn after pre-UI pass), sharp 3D gun, and sharp Refit/Workbench UI.
    void applyBackgroundBlur(GLint targetFbo, int surfW, int surfH, float strength, float darkenMul) {
        strength = std::clamp(strength, 0.0f, 1.0f);
        if (strength <= 0.01f || !ensureBlurFbos(surfW, surfH)) return;
        drainGlErrors();

        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_CULL_FACE);

        // Downsample 4x from RenderDragon world FBO into blurFbo[0]
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(targetFbo));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, blurFbo[0]);
        glBlitFramebuffer(0, 0, surfW, surfH, 0, 0, blurW, blurH, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        if (glGetError() != GL_NO_ERROR) {
            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(targetFbo));
            return;
        }

        const float radius = 1.0f + 1.15f * strength;
        glUseProgram(blurProg);
        glBindVertexArray(blitVao);
        glActiveTexture(GL_TEXTURE0);
        glBindSampler(0, 0);
        glUniform1i(uBlurTex, 0);
        glDisable(GL_BLEND);

        // Pass 1: Horizontal Gaussian (blurTex[0] -> blurFbo[1])
        glBindFramebuffer(GL_FRAMEBUFFER, blurFbo[1]);
        glViewport(0, 0, blurW, blurH);
        glBindTexture(GL_TEXTURE_2D, blurTex[0]);
        glUniform2f(uBlurStep, radius / static_cast<float>(blurW), 0.0f);
        glUniform3f(uBlurTint, 1.0f, 1.0f, 1.0f);
        glUniform1f(uBlurAlpha, 1.0f);
        glDrawArrays(GL_TRIANGLES, 0, 6);

        // Pass 2: Vertical Gaussian (blurTex[1] -> blurFbo[0]) for double-wide creamy bokeh!
        glBindFramebuffer(GL_FRAMEBUFFER, blurFbo[0]);
        glBindTexture(GL_TEXTURE_2D, blurTex[1]);
        glUniform2f(uBlurStep, 0.0f, radius / static_cast<float>(blurH));
        glDrawArrays(GL_TRIANGLES, 0, 6);

        // Pass 3: Second light H+V blend back onto Minecraft's world FBO (targetFbo)
        glBindFramebuffer(GL_FRAMEBUFFER, blurFbo[1]);
        glBindTexture(GL_TEXTURE_2D, blurTex[0]);
        glUniform2f(uBlurStep, (radius * 0.85f) / static_cast<float>(blurW), 0.0f);
        glDrawArrays(GL_TRIANGLES, 0, 6);

        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(targetFbo));
        glViewport(0, 0, surfW, surfH);
        glEnable(GL_BLEND);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glBindTexture(GL_TEXTURE_2D, blurTex[1]);
        glUniform2f(uBlurStep, 0.0f, (radius * 0.85f) / static_cast<float>(blurH));
        const float t = 1.0f - (1.0f - darkenMul) * strength;
        glUniform3f(uBlurTint, t * 0.96f, t * 0.99f, t * 1.02f); // subtle cool tactical tint
        glUniform1f(uBlurAlpha, strength);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        drainGlErrors();
    }

    bool renderIntoTarget(EGLContext ctx, GLint targetFbo, int surfW, int surfH) {
        try {
            return renderIntoTargetUnchecked(ctx, targetFbo, surfW, surfH);
        } catch (const std::exception& ex) {
            diagnostics::event("render C++ exception: %s; disabling 3D until reload", ex.what());
            __android_log_print(ANDROID_LOG_ERROR, kTag, "3D renderer exception: %s", ex.what());
            enabled.store(false, std::memory_order_relaxed);
            return false;
        } catch (...) {
            diagnostics::event("render unknown C++ exception; disabling 3D until reload");
            enabled.store(false, std::memory_order_relaxed);
            return false;
        }
    }

    bool renderIntoTargetUnchecked(EGLContext ctx, GLint targetFbo, int surfW, int surfH) {
        RenderFrame3D frame = snapshotFn();
        const bool wbBlurOnly = (!frame.visible || !frame.asset) && frame.workbenchOpen && frame.bgBlurEnabled;
        if (!wbBlurOnly && (!frame.visible || !frame.asset)) return false;

        struct ReentrancyGuard {
            bool prev;
            ReentrancyGuard() : prev(tInOurGl) { tInOurGl = true; }
            ~ReentrancyGuard() { tInOurGl = prev; }
        } guard;

        GlStateBackup state;
        state.save();

        if (!ensureGlInit(ctx)) {
            state.restore();
            return false;
        }
        if (wbBlurOnly) {
            applyBackgroundBlur(targetFbo, surfW, surfH, 1.0f, 0.72f);
            state.restore();
            return true;
        }
        if (!ensureFbo(surfW, surfH) || !ensureGunUploaded(*frame.asset)) {
            state.restore();
            return false;
        }

        const GunModelAsset& asset = *frame.asset;
        viewportW.store(surfW, std::memory_order_relaxed);
        viewportH.store(surfH, std::memory_order_relaxed);

        // 1. Evaluate bone visibility & world matrices via upstream RigidGunModel
        //    (includes attachment render state: folded sights, rails, tactical handguard, extended mags)
        model::GunRenderState gunState = frame.gunState;
        gunState.ammoCount = frame.ammo;
        gunState.bulletInBarrel = frame.bulletInBarrel;
        gunState.additionalMagazine = model::additionalMagazineKeyed(frame.pose);

        const float aim = std::clamp(frame.aimProgress, 0.0f, 1.0f);
        const bool refitActive = frame.refitSnapshot.active();

        // Milestone 8: upstream camera-turn weapon inertia / sway applied cleanly to root bone
        const animation::Pose* activePose = &frame.pose;
        animation::Pose inertiaPose;
        if (turnInertiaEnabled.load(std::memory_order_relaxed) && !refitActive) {
            const float damp = 1.0f - aim * 0.72f;
            if (std::fabs(frame.viewTurn.sx) > 1e-4f || std::fabs(frame.viewTurn.sy) > 1e-4f) {
                model::ViewTurnFrame scaledTurn{
                    frame.viewTurn.dx * damp,
                    frame.viewTurn.dy * damp,
                    frame.viewTurn.sx * damp,
                    frame.viewTurn.sy * damp,
                };
                inertiaPose = model::effectiveViewTurnPose(asset.geo, frame.pose, scaledTurn);
                activePose = &inertiaPose;
            }
        }

        auto visit = [&gunState](const model::Bone& bone, const model::Bone* parent) {
            return model::gunVisibility(bone, parent, gunState);
        };
        model::evaluateBoneFrame(asset.geo, asset.rigid, *activePose, visit, boneFrame);

        const double dt = (lastIdleTime >= 0.0f && frame.idleTime >= lastIdleTime)
            ? std::clamp(static_cast<double>(frame.idleTime - lastIdleTime), 0.0, 0.1)
            : 0.0;
        lastIdleTime = frame.idleTime;

        // 2. Exact upstream first-person aim placement (iron_view or mounted scope's scope_view!)
        glm::mat4 activeAimView = asset.ironView;
        const uint64_t scopeKey = frame.attachments[0] ? frame.attachments[0]->assetKey : 0;
        if (scopeKey != lastScopeAttKey) {
            scopeViewSwitcher.reset();
            lastScopeAttKey = scopeKey;
        }
        if (frame.hasScopeAim) {
            activeAimView = scopeViewSwitcher.update(frame.scopeViewIndex, frame.scopeAimView, dt);
        }

        glm::mat4 placement = model::firstPersonAimTransform(asset.idleView, activeAimView, aim, asset.ads.path);

        // Upstream 3D Refit camera placement (smoothly zooms to whole gun or active attachment slot!)
        const float refitOpenEase = refitActive ? model::refitview::easeOutCubic(frame.refitSnapshot.opening) : 0.0f;
        const bool useAuthorRefit = refitActive && asset.hasRefitWhole;
        if (useAuthorRefit) {
            auto viewFor = [&](int slot) -> const glm::mat4& {
                if (slot >= 0 && slot < 6) return asset.refitViews[static_cast<size_t>(slot)];
                return asset.refitWhole;
            };
            model::RefitPlacementInput rIn;
            rIn.idle = asset.idleView;
            rIn.aim = activeAimView;
            rIn.from = viewFor(frame.refitSnapshot.from);
            rIn.to = viewFor(frame.refitSnapshot.to);
            rIn.aimProgress = aim;
            rIn.path = asset.ads.path;
            rIn.opening = refitOpenEase;
            rIn.transition = model::refitview::easeOutCubic(frame.refitSnapshot.transition);
            placement = model::refitPlacement(placement, rIn);
        }

        const float constraintW = useAuthorRefit ? model::refitConstraintWeight(aim, refitOpenEase) : aim;
        placement = model::applyConstraint(
            placement,
            model::constraintTransform(asset.geo, *activePose),
            constraintW
        );

        // Subtle procedural breathing sway & crisp firing recoil kickback layered cleanly
        // Fully zero breathing sway in Refit view so the weapon sits rock-steady for inspecting attachments.
        const float t = frame.idleTime;
        const float swayScale = (1.0f - aim * 0.88f) * (1.0f - refitOpenEase);
        const float swayX = std::sin(t * 1.45f) * 0.0045f * swayScale;
        const float swayY = std::cos(t * 2.90f) * 0.0032f * swayScale;
        const float kick = std::clamp(frame.recoilKick, 0.0f, 1.0f);
        const float kickZ = kick * (0.045f * (1.0f - aim * 0.45f));
        const float kickY = kick * (0.008f * (1.0f - aim * 0.55f));
        const float kickPitch = kick * glm::radians(3.6f * (1.0f - aim * 0.55f));
        const float kickRoll = kick * std::sin(t * 37.0f) * glm::radians(0.8f * (1.0f - aim * 0.6f));
        const float crawlRoll = (frame.crawling && !refitActive) ? glm::radians(-6.5f * (1.0f - aim)) : 0.0f;

        glm::mat4 motion(1.0f);
        motion = glm::translate(motion, glm::vec3(swayX, swayY + kickY, kickZ));
        motion = glm::rotate(motion, kickPitch, glm::vec3(1.0f, 0.0f, 0.0f));
        motion = glm::rotate(motion, kickRoll + crawlRoll, glm::vec3(0.0f, 0.0f, 1.0f));

        // Procedural tactical stock/gun bash fallback when the gun has no authored melee clip
        if (frame.meleeProgress >= 0.0f && frame.meleeProgress <= 1.0f) {
            motion = proceduralMeleeTransform(frame.meleeProgress) * motion;
        }

        // Gentle turntable showcase fallback only for guns lacking authored refit_view nodes
        if (refitActive && !useAuthorRefit && aim < 0.05f) {
            const float refitW = refitOpenEase * (1.0f - (aim / 0.05f));
            const glm::vec3 pivot(0.0f, -0.05f, -0.45f);
            glm::mat4 refitM(1.0f);
            refitM = glm::translate(refitM, pivot + glm::vec3(0.0f, 0.02f, -0.04f) * refitW);
            refitM = glm::rotate(refitM, glm::radians((18.0f + std::sin(t * 0.7f) * 8.0f) * refitW), glm::vec3(0.0f, 1.0f, 0.0f));
            refitM = glm::rotate(refitM, glm::radians(-3.0f * refitW), glm::vec3(1.0f, 0.0f, 0.0f));
            refitM = glm::translate(refitM, -pivot);
            motion = refitM * motion;
        }

        glm::quat camRot{1.0f, 0.0f, 0.0f, 0.0f};
        if (!refitActive) {
            if (auto it = frame.pose.find("camera"); it != frame.pose.end() && it->second.rotation) {
                const glm::quat scaled = model::scaledCameraRotation(
                    model::cameraBoneRotation(*it->second.rotation),
                    aim,
                    std::max(1.0f, frame.activeZoom)
                );
                if (frame.worldCameraAnimActive) {
                    const glm::vec3 e = model::quaternionAngles(scaled);
                    camRot = glm::angleAxis(e.z, glm::vec3(0.0f, 0.0f, 1.0f));
                } else {
                    camRot = scaled;
                }
            }
        }

        const glm::mat4 baseModelView = glm::mat4_cast(camRot) * motion * placement;

        // Smooth per-gun/scope FOV interpolation (idleModelFov -> activeZoomModelFov; reverts cleanly in refit)
        const auto fovCurve = asset.ads.fov ? asset.ads.fov->model : std::nullopt;
        const float effectiveAimForFov = aim * (1.0f - refitOpenEase);
        const float targetZoomFov = std::clamp(frame.activeZoomModelFov, 10.0f, 110.0f);
        const float desiredFov = std::clamp(
            model::modelAimFov(asset.idleModelFov, targetZoomFov, effectiveAimForFov, fovCurve),
            12.0f, 110.0f
        );
        if (lastFovAssetKey != asset.assetKey || dt == 0.0) {
            aimFovDynamics.reset(desiredFov);
            lastFovAssetKey = asset.assetKey;
        }
        const float fov = std::clamp(
            pack::adsFovSmooth(fovCurve) ? aimFovDynamics.update(desiredFov, dt) : desiredFov,
            12.0f, 110.0f
        );

        const float aspect = static_cast<float>(surfW) / static_cast<float>(surfH);
        // zNear=0.006f prevents rear eyepiece bezel clipping on long scopes during hipfire/recoil;
        // zFar=128.0f keeps deep 3D parallax scope reticles (e.g. MK5HD z=-182px, 8x z=-120px) unclipped.
        const glm::mat4 proj = glm::perspective(glm::radians(fov), aspect, 0.006f, 128.0f);

        const bool flashVisible = frame.showMuzzleFlash && frame.muzzleAgeMs <= 55.0f && frame.muzzleFlashScaleMul > 0.01f;
        const float flashGlow = flashVisible
            ? std::clamp(1.0f - frame.muzzleAgeMs / 55.0f, 0.0f, 1.0f) * 0.75f * std::min(frame.muzzleFlashScaleMul, 1.2f)
            : 0.0f;

        // 3. Render 3D gun + attachments + optics (hardware stencil) + arms + shells + laser + muzzle flash
        // Milestone 10a: Upload synced Minecraft player skin texture if updated since last frame
        {
            std::lock_guard slock(skinMutex);
            if (pendingPlayerSkinDirty && !pendingPlayerSkin.rgba.empty() &&
                pendingPlayerSkin.width > 0 && pendingPlayerSkin.height > 0) {
                if (playerSkinTex) {
                    glDeleteTextures(1, &playerSkinTex);
                    playerSkinTex = 0;
                }
                playerSkinTex = uploadRgbaTexture(
                    pendingPlayerSkin.rgba.data(),
                    pendingPlayerSkin.width,
                    pendingPlayerSkin.height,
                    false
                );
                pendingPlayerSkinDirty = false;
                if (playerSkinTex) {
                    hasPlayerSkin.store(true, std::memory_order_release);
                    __android_log_print(
                        ANDROID_LOG_INFO, kTag,
                        "Uploaded synced 1P player arm skin %dx%d (tex=%u)",
                        pendingPlayerSkin.width, pendingPlayerSkin.height, playerSkinTex
                    );
                }
            }
        }

        // Milestone 10b: GPU-only 16x16 ambient light probe + full-res scope scene copy (zero CPU stall!)
        envLightValid = false;
        scopeBgValid = false;
        glDisable(GL_SCISSOR_TEST);
        if (dynamicLightingEnabled.load(std::memory_order_relaxed) && envLightFbo && envLightTex) {
            drainGlErrors();
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(targetFbo));
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, envLightFbo);
            glBlitFramebuffer(0, 0, surfW, surfH, 0, 0, 16, 16, GL_COLOR_BUFFER_BIT, GL_LINEAR);
            if (glGetError() == GL_NO_ERROR) {
                glActiveTexture(GL_TEXTURE1);
                glBindSampler(1, 0);
                glBindTexture(GL_TEXTURE_2D, envLightTex);
                glGenerateMipmap(GL_TEXTURE_2D);
                envLightValid = (glGetError() == GL_NO_ERROR);
                glActiveTexture(GL_TEXTURE0);
            }
        }

        const bool wantScopeScene = (
            scopeVisionProg != 0 &&
            !refitActive &&
            aim > 0.08f &&
            frame.attachments[0] != nullptr &&
            frame.attachments[0]->isScope &&
            (scopeThermalEnabled.load(std::memory_order_relaxed) ||
             expScopeLensEnabled.load(std::memory_order_relaxed))
        );
        if (wantScopeScene) {
            const auto& scCfg = frame.attachments[0]->scopeLens;
            const int ovMode = thermalModeOverride.load(std::memory_order_relaxed);
            const bool needVision =
                (scopeThermalEnabled.load(std::memory_order_relaxed) &&
                 (scCfg.visionMode != model::scope::ScopeVisionMode::Normal || ovMode > 0)) ||
                expScopeLensEnabled.load(std::memory_order_relaxed);
            if (needVision) {
                if (scopeBgW != surfW || scopeBgH != surfH || !scopeBgTex || !scopeBgFbo) {
                    if (scopeBgFbo) glDeleteFramebuffers(1, &scopeBgFbo);
                    if (scopeBgTex) glDeleteTextures(1, &scopeBgTex);
                    glGenTextures(1, &scopeBgTex);
                    glBindTexture(GL_TEXTURE_2D, scopeBgTex);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, surfW, surfH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                    glGenFramebuffers(1, &scopeBgFbo);
                    glBindFramebuffer(GL_FRAMEBUFFER, scopeBgFbo);
                    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, scopeBgTex, 0);
                    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
                        scopeBgW = surfW;
                        scopeBgH = surfH;
                    } else {
                        glDeleteFramebuffers(1, &scopeBgFbo);
                        glDeleteTextures(1, &scopeBgTex);
                        scopeBgFbo = scopeBgTex = 0;
                        scopeBgW = scopeBgH = 0;
                    }
                }
                if (scopeBgFbo && scopeBgTex) {
                    drainGlErrors();
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(targetFbo));
                    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, scopeBgFbo);
                    glBlitFramebuffer(0, 0, surfW, surfH, 0, 0, scopeBgW, scopeBgH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                    if (glGetError() == GL_NO_ERROR) {
                        scopeBgValid = true;
                    } else {
                        // Fallback for GL drivers rejecting blit from default/format-mismatched FBO
                        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(targetFbo));
                        glBindTexture(GL_TEXTURE_2D, scopeBgTex);
                        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, scopeBgW, scopeBgH);
                        scopeBgValid = (glGetError() == GL_NO_ERROR);
                    }
                }
            }
        }

        const float dynLightStrength = (dynamicLightingEnabled.load(std::memory_order_relaxed) && envLightValid) ? 1.0f : 0.0f;
        const float minAmbientFloor = refitActive ? 0.62f : 0.13f;

        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glViewport(0, 0, fboW, fboH);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_CULL_FACE); // Thin sights / dust covers / reticles are double-sided
        glDisable(GL_POLYGON_OFFSET_FILL);
        glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
        glDisable(GL_SAMPLE_COVERAGE);
        glDisable(GL_RASTERIZER_DISCARD);
        glFrontFace(GL_CCW);     // Reset RenderDragon's GL_CW winding cleanly
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_TRUE);
        glStencilMask(0xFF);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClearDepthf(1.0f);
        glClearStencil(0);
        const GLbitfield clearBits = GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT |
                                     (fboHasStencil ? GL_STENCIL_BUFFER_BIT : 0u);
        if (gOrigGlClear) {
            gOrigGlClear(clearBits);
        } else {
            glClear(clearBits);
        }

        uint32_t draws = 0;
        uint32_t tris = 0;
        uint32_t drawnAtts = 0;
        uint32_t drawnShells = 0;

        // Pre-evaluate slot-0 optic attachment (if mounted) so we can run hardware stencil passes:
        //   - Magnified scope oculars (isScopeOcular && ADS && !refit): write stencil bit (1<<s),
        //     punch transparent world cutout through gun/body/arms/shells/laser, draw subtle tint
        //     & depth-free 3D parallax reticle strictly inside (1<<s).
        //   - Reflex / red-dot / canted sight oculars (!isScopeOcular): write stencil bit (1<<s)
        //     AFTER opaque gun+housing with GL_DEPTH_TEST ON, then clip reticle strictly inside (1<<s)
        //     so zero floating dots can ever leak outside the glass in hipfire or ADS!
        struct PreparedOptic {
            bool valid = false;
            const AttachmentModelAsset* att = nullptr;
            glm::mat4 mountMv{1.0f};
            std::vector<model::scope::OcularEntry> oculars;
            uint32_t scopeCutMask = 0;   // stencil bits for active magnified scope cutouts
            uint32_t sightMask = 0;      // stencil bits for unmagnified reflex/canted sight glass
            bool scopeActive = false;
        };
        PreparedOptic optic;
        model::BoneFrame opticFrame;

        auto drawAttGroup = [&](const GpuGunMesh& mesh, const model::BoneFrame& bf,
                                const glm::mat4& mountMv, const GpuGroupRange& grp, float illumVal) {
            const glm::mat4 mv = mountMv * bf.world[static_cast<size_t>(grp.bone)];
            const glm::mat4 mvp = proj * mv;
            const glm::mat3 nmat = safeNormalMatrix(mv);
            glUniformMatrix4fv(uGunMvp, 1, GL_FALSE, glm::value_ptr(mvp));
            glUniformMatrix4fv(uGunMv, 1, GL_FALSE, glm::value_ptr(mv));
            glUniformMatrix3fv(uGunNormalMat, 1, GL_FALSE, glm::value_ptr(nmat));
            glUniform1f(uGunIllum, illumVal);
            glDrawElements(
                GL_TRIANGLES,
                grp.indexCount,
                GL_UNSIGNED_INT,
                reinterpret_cast<const void*>(grp.indexByteOffset)
            );
            draws++;
            tris += static_cast<uint32_t>(grp.indexCount / 3);
        };

        auto isSlotScopeOcular = [](const AttachmentModelAsset& att, const std::vector<model::scope::OcularEntry>& oculars, int slotIdx) {
            for (const auto& o : oculars) {
                if (o.slot == slotIdx) {
                    // Exact upstream dual-optic rule (GunRenderer.cpp:2979)
                    return att.isScope && (!att.isSight || o.isScopeOcular);
                }
            }
            return att.isScope && !att.isSight;
        };

        if (const auto& scopePtr = frame.attachments[0]) {
            const int locBone = asset.attachLocatorBones[0];
            if (locBone >= 0 && static_cast<size_t>(locBone) < boneFrame.world.size() &&
                boneFrame.parentVisible[static_cast<size_t>(locBone)] &&
                ensureRigidMeshUploaded(activeAtts[0], scopePtr->assetKey, scopePtr->attachmentId,
                                        scopePtr->rigid, scopePtr->texture)) {
                optic.valid = true;
                optic.att = scopePtr.get();
                optic.mountMv = baseModelView * model::attachmentPlacement(
                    boneFrame.world[static_cast<size_t>(locBone)],
                    optic.att->mountOffset
                );
                model::evaluateBoneFrame(optic.att->geo, optic.att->rigid, {}, attachmentEvalVisibility, opticFrame);
                optic.oculars = !optic.att->oculars.empty()
                    ? optic.att->oculars
                    : model::scope::collectOculars(optic.att->geo);
                optic.scopeActive = fboHasStencil && !refitActive && (frame.aimProgress > 0.08f) && optic.att->isScope;
            }
        } else if (activeAtts[0].vao != 0) {
            activeAtts[0].destroy(true);
        }

        // Bind gun shader & unit 0 cleanly (clear RenderDragon mipmapped sampler object!)
        glUseProgram(gunProg);
        glActiveTexture(GL_TEXTURE0);
        glBindSampler(0, 0);
        glUniform1i(uGunTex, 0);
        glUniform1f(uGunFlashGlow, flashGlow);

        // Pass S1: Magnified scope ocular stencil write (writes bits 1<<s for active scope lenses)
        if (optic.valid && optic.scopeActive && !optic.oculars.empty()) {
            glEnable(GL_STENCIL_TEST);
            glDisable(GL_DEPTH_TEST);
            glDisable(GL_BLEND);
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            glDepthMask(GL_FALSE);

            for (const auto& o : optic.oculars) {
                if (o.slot < 0 || o.slot >= 6) continue;
                const bool isScopeOc = optic.att->isScope && (!optic.att->isSight || o.isScopeOcular);
                if (!isScopeOc) continue;

                const GLuint bit = static_cast<GLuint>(1u << o.slot);
                // Smooth circular eye-box iris while transitioning into ADS (0.08 -> 0.84);
                // at aimProgress >= 0.84 bypass iris so 100% of the physical ocular lens is wide open!
                bool useIris = false;
                if (lensProg && frame.aimProgress < 0.84f &&
                    o.bone >= 0 && static_cast<size_t>(o.bone) < opticFrame.world.size()) {
                    const glm::vec4 viewCenter = optic.mountMv * opticFrame.world[static_cast<size_t>(o.bone)] * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
                    const glm::vec4 clipCenter = proj * viewCenter;
                    if (clipCenter.w > 1e-4f) {
                        const glm::vec2 uvCenter = glm::vec2(clipCenter.x, clipCenter.y) / clipCenter.w * 0.5f + 0.5f;
                        const float t = std::clamp((frame.aimProgress - 0.08f) / 0.76f, 0.0f, 1.0f);
                        const float smoothT = t * t * (3.0f - 2.0f * t);
                        const float radius = 0.015f + 0.75f * smoothT;
                        // Clear scratch bit 0x80 and stamp iris disc into 0x80
                        glStencilMask(0x80u);
                        glClearStencil(0);
                        glStencilFunc(GL_ALWAYS, 0x00, 0xFF);
                        glStencilOp(GL_REPLACE, GL_REPLACE, GL_REPLACE);
                        glUseProgram(lensProg);
                        glBindVertexArray(blitVao);
                        glUniform4f(uLensColor, 0.0f, 0.0f, 0.0f, 1.0f);
                        glUniform2f(uLensCenter, uvCenter.x, uvCenter.y);
                        glUniform1f(uLensAspect, aspect);
                        glUniform1f(uLensRadius, -1.0f);
                        glUniform1f(uLensVignette, 0.0f);
                        glDrawArrays(GL_TRIANGLES, 0, 6);

                        glStencilFunc(GL_ALWAYS, 0x80, 0xFF);
                        glUniform1f(uLensRadius, radius);
                        glDrawArrays(GL_TRIANGLES, 0, 6);
                        glUseProgram(gunProg);
                        useIris = true;
                    }
                }

                glBindTexture(GL_TEXTURE_2D, activeAtts[0].tex);
                glBindVertexArray(activeAtts[0].vao);
                glUniform1f(uGunAlphaCut, 0.0f);
                glUniform1f(uGunAlphaMul, 1.0f);
                glStencilMask(bit);
                if (useIris) {
                    glStencilFunc(GL_EQUAL, 0x80, 0x80);
                } else {
                    glStencilFunc(GL_ALWAYS, static_cast<GLint>(bit), 0xFF);
                }
                glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);

                bool wroteAny = false;
                for (const auto& grp : activeAtts[0].groups) {
                    if (!model::drawableRigidBone(opticFrame, grp.bone)) continue;
                    if (model::scope::part(optic.att->geo, grp.bone) != model::scope::Part::Ocular) continue;
                    const auto gSlot = model::scope::ocularSlot(optic.att->geo, optic.oculars, grp.bone);
                    if (gSlot.value_or(0) != o.slot) continue;
                    drawAttGroup(activeAtts[0], opticFrame, optic.mountMv, grp, 1.0f);
                    wroteAny = true;
                }
                if (wroteAny) {
                    optic.scopeCutMask |= bit;
                }
            }

            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glDepthMask(GL_TRUE);
            glStencilMask(0x00);
        }

        // Enable cutout stencil mask so gun, barrel, front sights, scope_body, lens cap, arms,
        // brass shells & lasers NEVER block the transparent magnified scope aperture!
        if (optic.scopeCutMask != 0u) {
            glEnable(GL_STENCIL_TEST);
            glStencilFunc(GL_EQUAL, 0, optic.scopeCutMask);
            glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
            glStencilMask(0x00);
        } else {
            glDisable(GL_STENCIL_TEST);
        }

        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDisable(GL_BLEND);

        glUseProgram(gunProg);
        glBindTexture(GL_TEXTURE_2D, activeGun.tex);
        glUniform1f(uGunAlphaCut, asset.enableTransparency ? 0.90f : 0.10f);
        glUniform1f(uGunAlphaMul, 1.0f);
        glUniform1f(uGunFlashGlow, flashGlow);
        if (uGunEnvLightTex >= 0 && envLightTex) {
            glActiveTexture(GL_TEXTURE1);
            glBindSampler(1, 0);
            glBindTexture(GL_TEXTURE_2D, envLightTex);
            glUniform1i(uGunEnvLightTex, 1);
            glActiveTexture(GL_TEXTURE0);
        }
        if (uGunDynamicLight >= 0) glUniform1f(uGunDynamicLight, dynLightStrength);
        if (uGunMinAmbient >= 0) glUniform1f(uGunMinAmbient, minAmbientFloor);

        glBindVertexArray(activeGun.vao);
        auto drawGunGroups = [&](bool translucentPass) {
            for (const auto& grp : activeGun.groups) {
                if (!model::drawableRigidBone(boneFrame, grp.bone)) continue;
                const glm::mat4 mv = baseModelView * boneFrame.world[static_cast<size_t>(grp.bone)];
                const glm::mat4 mvp = proj * mv;
                const glm::mat3 nmat = safeNormalMatrix(mv);
                glUniformMatrix4fv(uGunMvp, 1, GL_FALSE, glm::value_ptr(mvp));
                glUniformMatrix4fv(uGunMv, 1, GL_FALSE, glm::value_ptr(mv));
                glUniformMatrix3fv(uGunNormalMat, 1, GL_FALSE, glm::value_ptr(nmat));
                glUniform1f(uGunIllum, grp.illuminated ? 1.0f : 0.0f);
                glDrawElements(
                    GL_TRIANGLES,
                    grp.indexCount,
                    GL_UNSIGNED_INT,
                    reinterpret_cast<const void*>(grp.indexByteOffset)
                );
                draws++;
                tris += static_cast<uint32_t>(grp.indexCount / 3);
            }
            (void)translucentPass;
        };

        // Pass O1: Opaque / alpha-cutout gun body pass
        drawGunGroups(false);

        // Pass O2: Mounted 3D attachments (scope Physical+Body first, plus muzzle/stock/grip/laser/mag)
        struct PendingLaser {
            glm::mat4 mv;
            gun::laser::Config cfg;
        };
        std::vector<PendingLaser> pendingLasers;
        const bool wantLaser = laserEnabled.load(std::memory_order_relaxed) && !frame.reloading && !refitActive;
        if (wantLaser && asset.gunLaserBone >= 0 &&
            static_cast<size_t>(asset.gunLaserBone) < boneFrame.world.size() &&
            boneFrame.parentVisible[static_cast<size_t>(asset.gunLaserBone)]) {
            pendingLasers.push_back({
                baseModelView * boneFrame.world[static_cast<size_t>(asset.gunLaserBone)],
                asset.gunLaserConfig.value_or(gun::laser::Config{})
            });
        }

        // Slot 0 (scope/sight): draw Physical + Body with scope cutout active;
        // ALSO draw magnified scope Part::Ocular eyepiece glass outside optic.scopeCutMask
        // (mirrors upstream GunRenderer.cpp:3644-3654):
        //   - Hipfire / Refit (scopeCutMask == 0): seals the back of every magnified scope with its real textured lens!
        //   - ADS transition (0.08 < aim < 0.84): draws the dark outer eye-box around the expanding clear iris!
        //   - Full ADS (aim >= 0.84): 100% clipped by scopeCutMask so the scope window stays crystal-clear!
        // Unmagnified reflex/holo sights (!isScopeOcular) still skip Part::Ocular here so their glass stays clear.
        // Defer Division to Pass D and Ring right after cutout.
        if (optic.valid) {
            glBindTexture(GL_TEXTURE_2D, activeAtts[0].tex);
            glBindVertexArray(activeAtts[0].vao);
            glUniform1f(uGunAlphaMul, 1.0f);
            for (const auto& grp : activeAtts[0].groups) {
                if (!model::drawableRigidBone(opticFrame, grp.bone)) continue;
                const auto partKind = model::scope::part(optic.att->geo, grp.bone);
                if (partKind == model::scope::Part::Hidden ||
                    partKind == model::scope::Part::Division ||
                    partKind == model::scope::Part::Ring) {
                    continue;
                }
                if (partKind == model::scope::Part::Ocular) {
                    const int oSlot = model::scope::ocularSlot(optic.att->geo, optic.oculars, grp.bone).value_or(0);
                    if (!isSlotScopeOcular(*optic.att, optic.oculars, oSlot)) {
                        continue;
                    }
                    // At full ADS (no iris), Pass S1 already covered 100% of this slot's ocular disc.
                    if (optic.scopeActive && frame.aimProgress >= 0.84f &&
                        oSlot >= 0 && oSlot < 6 &&
                        (optic.scopeCutMask & static_cast<uint32_t>(1u << oSlot)) != 0u) {
                        continue;
                    }
                    glUniform1f(uGunAlphaCut, 0.05f);
                } else {
                    glUniform1f(uGunAlphaCut, 0.12f);
                }
                const bool illum = grp.illuminated || model::scope::isIlluminatedBone(optic.att->geo, grp.bone);
                drawAttGroup(activeAtts[0], opticFrame, optic.mountMv, grp, illum ? 1.0f : 0.0f);
            }
            glUniform1f(uGunAlphaCut, 0.12f);
            drawnAtts++;

            if (wantLaser && !optic.att->laserBones.empty()) {
                const auto cfg = optic.att->laserConfig.value_or(gun::laser::Config{});
                for (int lb : optic.att->laserBones) {
                    if (lb >= 0 && static_cast<size_t>(lb) < opticFrame.world.size()) {
                        pendingLasers.push_back({optic.mountMv * opticFrame.world[static_cast<size_t>(lb)], cfg});
                    }
                }
            }
        }

        // Slots 1..5 (muzzle, stock, grip, laser, extended_mag)
        for (size_t slot = 1; slot < 6; ++slot) {
            const auto& attPtr = frame.attachments[slot];
            if (!attPtr) {
                if (activeAtts[slot].vao != 0) activeAtts[slot].destroy(true);
                continue;
            }
            const int locBone = asset.attachLocatorBones[slot];
            if (locBone < 0 || static_cast<size_t>(locBone) >= boneFrame.world.size()) continue;
            if (!boneFrame.parentVisible[static_cast<size_t>(locBone)]) continue;

            const AttachmentModelAsset& att = *attPtr;
            if (!ensureRigidMeshUploaded(activeAtts[slot], att.assetKey, att.attachmentId, att.rigid, att.texture)) {
                continue;
            }

            model::evaluateBoneFrame(att.geo, att.rigid, {}, attachmentEvalVisibility, attFrame);
            const glm::mat4 mountMv = baseModelView * model::attachmentPlacement(
                boneFrame.world[static_cast<size_t>(locBone)],
                att.mountOffset
            );

            glBindTexture(GL_TEXTURE_2D, activeAtts[slot].tex);
            glBindVertexArray(activeAtts[slot].vao);
            glUniform1f(uGunAlphaCut, 0.12f);
            glUniform1f(uGunAlphaMul, 1.0f);
            for (const auto& grp : activeAtts[slot].groups) {
                if (!model::drawableRigidBone(attFrame, grp.bone)) continue;
                const auto pk = model::scope::part(att.geo, grp.bone);
                if (pk == model::scope::Part::Hidden || pk == model::scope::Part::Ocular || pk == model::scope::Part::Division) {
                    continue;
                }
                const bool illum = grp.illuminated || model::scope::isIlluminatedBone(att.geo, grp.bone);
                drawAttGroup(activeAtts[slot], attFrame, mountMv, grp, illum ? 1.0f : 0.0f);
            }
            drawnAtts++;

            if (wantLaser && !att.laserBones.empty()) {
                const auto cfg = att.laserConfig.value_or(gun::laser::Config{});
                for (int lb : att.laserBones) {
                    if (lb >= 0 && static_cast<size_t>(lb) < attFrame.world.size()) {
                        pendingLasers.push_back({mountMv * attFrame.world[static_cast<size_t>(lb)], cfg});
                    }
                }
            }
        }

        // Pass Ring: draw hollow ocular_ring bezel frame WITHOUT clipping itself so the scope edge is crisp
        if (optic.valid) {
            if (optic.scopeCutMask != 0u) glDisable(GL_STENCIL_TEST);
            glBindTexture(GL_TEXTURE_2D, activeAtts[0].tex);
            glBindVertexArray(activeAtts[0].vao);
            glUniform1f(uGunAlphaCut, 0.12f);
            glUniform1f(uGunAlphaMul, 1.0f);
            for (const auto& grp : activeAtts[0].groups) {
                if (!model::drawableRigidBone(opticFrame, grp.bone)) continue;
                if (model::scope::part(optic.att->geo, grp.bone) != model::scope::Part::Ring) continue;
                const bool illum = grp.illuminated || model::scope::isIlluminatedBone(optic.att->geo, grp.bone);
                drawAttGroup(activeAtts[0], opticFrame, optic.mountMv, grp, illum ? 1.0f : 0.0f);
            }
            if (optic.scopeCutMask != 0u) {
                glEnable(GL_STENCIL_TEST);
                glStencilFunc(GL_EQUAL, 0, optic.scopeCutMask);
                glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
                glStencilMask(0x00);
            }
        }

        // 3c. First-person player arms (live synced Minecraft player skin when enabled, else tactical sleeves;
        //     hidden during 3D Refit matching upstream GunRenderer.cpp:5536)
        const GLuint activeArmTex = (syncArmSkinEnabled.load(std::memory_order_relaxed) && playerSkinTex)
            ? playerSkinTex : armTex;
        if (armsEnabled.load(std::memory_order_relaxed) && activeArmTex && frame.refitSnapshot.opening <= 0.01f) {
            glBindTexture(GL_TEXTURE_2D, activeArmTex);
            glUniform1f(uGunAlphaCut, 0.10f);
            glUniform1f(uGunIllum, 0.0f);
            for (int s = 0; s < 2; ++s) {
                if (asset.armPaths[s].empty() || armIndexCount[s] <= 0) continue;
                auto armLocal = model::playerArmTransformFromFrame(asset.geo, asset.armPaths[s], boneFrame);
                if (!armLocal) continue;
                const glm::mat4 mv = baseModelView * (*armLocal);
                const glm::mat4 mvp = proj * mv;
                const glm::mat3 nmat = safeNormalMatrix(mv);
                glBindVertexArray(armVao[s]);
                glUniformMatrix4fv(uGunMvp, 1, GL_FALSE, glm::value_ptr(mvp));
                glUniformMatrix4fv(uGunMv, 1, GL_FALSE, glm::value_ptr(mv));
                glUniformMatrix3fv(uGunNormalMat, 1, GL_FALSE, glm::value_ptr(nmat));
                glDrawElements(GL_TRIANGLES, armIndexCount[s], GL_UNSIGNED_SHORT, nullptr);
                draws++;
                tris += static_cast<uint32_t>(armIndexCount[s] / 3);
            }
        }

        // 3d. Milestone 8: 3D caliber brass shell ejection (upstream ShellEjection.h)
        shellQueue.begin({1u, frame.gunSessionEpoch, 1u, 0});
        if (shellsEnabled.load(std::memory_order_relaxed) &&
            asset.shellAsset && asset.shellSettings && model::shell::valid(*asset.shellSettings) &&
            !asset.shellWindows.empty()) {
            const auto& settings = *asset.shellSettings;
            shellQueue.expire(settings, frame.nowMs);
            for (const auto& req : frame.newShells) {
                if (req.window >= 0 && static_cast<size_t>(req.window) < asset.shellWindows.size()) {
                    shellQueue.enqueue(req, true);
                    size_t count = 0;
                    for (const auto& entry : shellQueue.entries) count += entry.second.size();
                    while (count > 16) {
                        auto oldest = shellQueue.entries.end();
                        for (auto it = shellQueue.entries.begin(); it != shellQueue.entries.end(); ++it) {
                            if (!it->second.empty() && (oldest == shellQueue.entries.end() ||
                                it->second.front().request.at < oldest->second.front().request.at)) oldest = it;
                        }
                        if (oldest == shellQueue.entries.end()) break;
                        oldest->second.pop_front(); --count;
                    }
                }
            }
            if (!shellQueue.entries.empty() &&
                ensureRigidMeshUploaded(activeShell, asset.shellAsset->assetKey, asset.shellAsset->modelId,
                                        asset.shellAsset->rigid, asset.shellAsset->texture)) {
                // Capture first rendered shell locator pose in view space
                for (const auto& [winIdx, _] : shellQueue.entries) {
                    if (winIdx < 0 || static_cast<size_t>(winIdx) >= asset.shellWindows.size()) continue;
                    const int sb = asset.shellWindows[static_cast<size_t>(winIdx)];
                    if (sb >= 0 && static_cast<size_t>(sb) < boneFrame.world.size()) {
                        shellQueue.capture(winIdx, baseModelView * boneFrame.world[static_cast<size_t>(sb)]);
                    }
                }
                model::evaluateBoneFrame(
                    asset.shellAsset->geo, asset.shellAsset->rigid, {},
                    [](const model::Bone&, const model::Bone*) { return model::Visit::Draw; },
                    shellFrame
                );
                glBindTexture(GL_TEXTURE_2D, activeShell.tex);
                glBindVertexArray(activeShell.vao);
                glUniform1f(uGunAlphaCut, 0.10f);
                glUniform1f(uGunAlphaMul, 1.0f);
                glUniform1f(uGunIllum, 0.0f);
                for (const auto& [winIdx, queue] : shellQueue.entries) {
                    (void)winIdx;
                    for (const auto& item : queue) {
                        if (!item.captured) continue;
                        const glm::mat4 shellMv = (*item.captured) *
                            model::shell::motion(settings, item.request, frame.nowMs);
                        for (const auto& grp : activeShell.groups) {
                            if (!model::drawableRigidBone(shellFrame, grp.bone)) continue;
                            const glm::mat4 mv = shellMv * shellFrame.world[static_cast<size_t>(grp.bone)];
                            const glm::mat4 mvp = proj * mv;
                            const glm::mat3 nmat = safeNormalMatrix(mv);
                            glUniformMatrix4fv(uGunMvp, 1, GL_FALSE, glm::value_ptr(mvp));
                            glUniformMatrix4fv(uGunMv, 1, GL_FALSE, glm::value_ptr(mv));
                            glUniformMatrix3fv(uGunNormalMat, 1, GL_FALSE, glm::value_ptr(nmat));
                            glDrawElements(
                                GL_TRIANGLES,
                                grp.indexCount,
                                GL_UNSIGNED_INT,
                                reinterpret_cast<const void*>(grp.indexByteOffset)
                            );
                            draws++;
                            tris += static_cast<uint32_t>(grp.indexCount / 3);
                        }
                        drawnShells++;
                    }
                }
            }
        } else {
            shellQueue.clear();
        }

        // Translucent gun pass (for models with tinted lenses / transparent magazines)
        if (asset.enableTransparency) {
            glBindTexture(GL_TEXTURE_2D, activeGun.tex);
            glBindVertexArray(activeGun.vao);
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            glDepthMask(GL_FALSE);
            glUniform1f(uGunAlphaCut, 0.04f);
            glUniform1f(uGunAlphaMul, 0.85f);
            drawGunGroups(true);
            glDepthMask(GL_TRUE);
        }

        // 3e. Milestone 8: Additive 3D tactical laser beams
        if (!pendingLasers.empty() && laserProg && laserVao && laserIndexCount > 0) {
            glUseProgram(laserProg);
            glBindVertexArray(laserVao);
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            glDepthMask(GL_FALSE);
            for (const auto& l : pendingLasers) {
                const auto dims = model::laser::firstPersonDimensions(l.cfg);
                if (!dims) continue;
                const float w = std::clamp(dims->width, 0.002f, 0.03f);
                const float len = std::clamp(dims->length, 0.5f, 28.0f);
                const glm::mat4 lMv = glm::scale(l.mv, glm::vec3(w, w, len));
                const glm::mat4 lMvp = proj * lMv;
                const int overrideRgb = laserColorOverride.load(std::memory_order_relaxed);
                const glm::vec3 col = model::laser::normalizedRgb(
                    overrideRgb >= 0 ? (overrideRgb & 0xFFFFFF) : l.cfg.defaultColor
                );
                glUniformMatrix4fv(uLaserMvp, 1, GL_FALSE, glm::value_ptr(lMvp));
                glUniform3f(uLaserColor, col.r, col.g, col.b);
                glUniform1f(uLaserStrength, 0.85f);
                glDrawElements(GL_TRIANGLES, laserIndexCount, GL_UNSIGNED_SHORT, nullptr);
                draws++;
                tris += static_cast<uint32_t>(laserIndexCount / 3);
            }
            glDepthMask(GL_TRUE);
        }

        // 3f. Milestone 14: Authentic vanilla TaCZ first-person 3D glowing tracer beams
        //     Uses upstream TracerCounter.h geometry (beam width/length + 50m offsetReducer)
        //     and per-caliber ammo tracer_color (HoleAssets.cpp), rendered as additive dual-layer
        //     streaks (bright white-hot core + colored outer halo) flying out of the muzzle bone.
        {
            glm::vec3 liveMuzzle(0.08f, -0.06f, -0.62f);
            if (asset.muzzleBone >= 0 && static_cast<size_t>(asset.muzzleBone) < boneFrame.world.size()) {
                glm::mat4 mw = baseModelView * boneFrame.world[static_cast<size_t>(asset.muzzleBone)];
                if (std::fabs(frame.muzzleFlashOffset) > 1e-4f) {
                    mw = glm::translate(mw, glm::vec3(0.0f, 0.0f, -frame.muzzleFlashOffset));
                }
                liveMuzzle = glm::vec3(mw[3]);
            }
            for (const auto& req : frame.newTracers) {
                if (activeTracers.size() >= 48) {
                    activeTracers.erase(activeTracers.begin());
                }
                ActiveTracer tr;
                tr.startMuzzle = liveMuzzle;
                tr.dir = glm::normalize(glm::vec3(req.spreadX, req.spreadY, -1.0f));
                tr.color = glm::clamp(req.color, glm::vec3(0.05f), glm::vec3(1.0f));
                tr.speed = std::clamp(req.speed, 28.0f, 380.0f);
                tr.gravity = std::clamp(req.gravity, 0.0f, 1.8f);
                tr.size = std::clamp(req.size, 0.5f, 2.2f);
                tr.ageSec = 0.0f;
                tr.dist = 0.85f;
                tr.maxAgeSec = std::clamp(112.0f / tr.speed, 0.22f, 0.72f);
                activeTracers.push_back(tr);
            }
            const float fdt = static_cast<float>(dt);
            if (fdt > 0.0f && !activeTracers.empty()) {
                for (auto& tr : activeTracers) {
                    tr.ageSec += fdt;
                    tr.dist += tr.speed * fdt;
                }
                activeTracers.erase(
                    std::remove_if(activeTracers.begin(), activeTracers.end(), [](const ActiveTracer& tr) {
                        return tr.ageSec >= tr.maxAgeSec || tr.dist > 118.0f;
                    }),
                    activeTracers.end()
                );
            }
            if (!activeTracers.empty() && laserProg && laserVao && laserIndexCount > 0) {
                glUseProgram(laserProg);
                glBindVertexArray(laserVao);
                glEnable(GL_BLEND);
                glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                glDepthMask(GL_FALSE);
                for (const auto& tr : activeTracers) {
                    const double distD = static_cast<double>(tr.dist);
                    const double speedPerTick = static_cast<double>(tr.speed) * 0.05;
                    const int ageTicks = static_cast<int>(tr.ageSec * 20.0f);
                    auto b = gun::tracer::beam(ageTicks, distD, speedPerTick, true, tr.size, distD + 1.2, true);
                    if (!b.visible) continue;
                    // Upstream offsetReducer smoothly pulls the muzzle lateral offset onto the true sight line over 50m.
                    const float headRed = static_cast<float>(gun::tracer::offsetReducer(distD));
                    const float dropHead = 0.5f * tr.gravity * 9.8f * tr.ageSec * tr.ageSec * 0.16f;
                    const glm::vec3 headPos =
                        tr.dir * tr.dist +
                        glm::vec3(tr.startMuzzle.x * headRed, tr.startMuzzle.y * headRed - dropHead, tr.startMuzzle.z * headRed);

                    const float len = std::clamp(static_cast<float>(b.length) * 1.15f, 0.9f, 18.0f);
                    const float tailDist = std::max(0.25f, tr.dist - len);
                    const float tailRed = static_cast<float>(gun::tracer::offsetReducer(static_cast<double>(tailDist)));
                    const float tailAge = std::max(0.0f, tr.ageSec - len / tr.speed);
                    const float dropTail = 0.5f * tr.gravity * 9.8f * tailAge * tailAge * 0.16f;
                    const glm::vec3 tailPos =
                        tr.dir * tailDist +
                        glm::vec3(tr.startMuzzle.x * tailRed, tr.startMuzzle.y * tailRed - dropTail, tr.startMuzzle.z * tailRed);

                    const glm::vec3 seg = tailPos - headPos;
                    const float segLen = glm::length(seg);
                    if (segLen < 0.05f) continue;
                    // unitBeamVertices extends from z=0 (alpha=1, bright tip) to z=-1 (alpha=0, fading tail).
                    // Place -Z along (tailPos - headPos) so z=0 is the glowing bullet head and z=-1 trails behind!
                    const glm::vec3 back = seg / segLen; // local -Z
                    const glm::vec3 fwd = -back;         // local +Z
                    const glm::vec3 upRef = (std::fabs(fwd.y) > 0.95f) ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
                    const glm::vec3 right = glm::normalize(glm::cross(upRef, fwd));
                    const glm::vec3 up = glm::cross(fwd, right);

                    glm::mat4 orient(1.0f);
                    orient[0] = glm::vec4(right, 0.0f);
                    orient[1] = glm::vec4(up, 0.0f);
                    orient[2] = glm::vec4(fwd, 0.0f);
                    orient[3] = glm::vec4(headPos, 1.0f);

                    const float lifeFade = 1.0f - std::clamp(tr.ageSec / tr.maxAgeSec, 0.0f, 1.0f);
                    const float distFade = std::clamp((tr.dist - 0.65f) / 2.2f, 0.25f, 1.0f);
                    const float alpha = lifeFade * distFade;
                    const float baseW = std::clamp(static_cast<float>(b.width) * 1.45f, 0.009f, 0.14f);

                    // Outer colored additive tracer glow (exact upstream ammo tracer_color)
                    {
                        const glm::mat4 tMvp = proj * glm::scale(orient, glm::vec3(baseW * 2.1f, baseW * 2.1f, segLen));
                        glUniformMatrix4fv(uLaserMvp, 1, GL_FALSE, glm::value_ptr(tMvp));
                        glUniform3f(uLaserColor, tr.color.r, tr.color.g, tr.color.b);
                        glUniform1f(uLaserStrength, 0.72f * alpha);
                        glDrawElements(GL_TRIANGLES, laserIndexCount, GL_UNSIGNED_SHORT, nullptr);
                        draws++;
                        tris += static_cast<uint32_t>(laserIndexCount / 3);
                    }
                    // Inner incandescent bright core (tinted slightly toward tracer_color)
                    {
                        const glm::vec3 coreCol = glm::mix(tr.color, glm::vec3(1.0f, 0.98f, 0.92f), 0.55f);
                        const glm::mat4 cMvp = proj * glm::scale(orient, glm::vec3(baseW * 0.68f, baseW * 0.68f, segLen * 0.92f));
                        glUniformMatrix4fv(uLaserMvp, 1, GL_FALSE, glm::value_ptr(cMvp));
                        glUniform3f(uLaserColor, coreCol.r, coreCol.g, coreCol.b);
                        glUniform1f(uLaserStrength, 1.15f * alpha);
                        glDrawElements(GL_TRIANGLES, laserIndexCount, GL_UNSIGNED_SHORT, nullptr);
                        draws++;
                        tris += static_cast<uint32_t>(laserIndexCount / 3);
                    }
                }
                glDepthMask(GL_TRUE);
            }
        }

        // 4. Additive 3D muzzle flash at muzzle_flash bone (respects suppressor scale & barrel offset)
        if (flashVisible &&
            asset.muzzleBone >= 0 && static_cast<size_t>(asset.muzzleBone) < boneFrame.world.size()) {
            const float fScale = std::max(
                0.10f,
                model::muzzle::scale(asset.muzzleScale, frame.muzzleAgeMs) * frame.muzzleFlashScaleMul
            );
            const float intensity = std::clamp(1.0f - (frame.muzzleAgeMs / 55.0f) * 0.65f, 0.0f, 1.0f);
            glm::mat4 muzzleWorld = baseModelView * boneFrame.world[static_cast<size_t>(asset.muzzleBone)];
            if (std::fabs(frame.muzzleFlashOffset) > 1e-4f) {
                muzzleWorld = glm::translate(muzzleWorld, glm::vec3(0.0f, 0.0f, -frame.muzzleFlashOffset));
            }
            const glm::vec3 muzzlePos(muzzleWorld[3]);

            // Camera-facing flash quad rotated around Z for punchy per-shot variation
            glm::mat4 fMv(1.0f);
            fMv = glm::translate(fMv, muzzlePos);
            fMv = glm::rotate(fMv, glm::radians(frame.muzzleRotationDeg), glm::vec3(0.0f, 0.0f, 1.0f));
            fMv = glm::scale(fMv, glm::vec3(fScale, fScale, 1.0f));
            const glm::mat4 fMvp = proj * fMv;

            glUseProgram(flashProg);
            glBindVertexArray(flashVao);
            glBindTexture(GL_TEXTURE_2D, activeGun.flashTex ? activeGun.flashTex : defaultFlashTex);
            glUniform1i(uFlashTex, 0);
            glUniformMatrix4fv(uFlashMvp, 1, GL_FALSE, glm::value_ptr(fMvp));
            glUniform1f(uFlashIntensity, intensity);
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            glDepthMask(GL_FALSE);
            glDrawArrays(GL_TRIANGLES, 0, 6);
            draws++;
            tris += 2;
        }

        // 4b. Milestone 9: Hardware stencil optical glass & 3D parallax reticle passes
        //     - Pass R: Reflex / red-dot / canted sight glass writes stencil bit (1<<s) WITH GL_DEPTH_TEST ON
        //               so occluded sight glass never receives reticle pixels.
        //     - Pass L: Subtle optical tint / NVG / thermal overlay inside active magnified scope bit (1<<s).
        //     - Pass D: 3D Part::Division reticles clipped strictly inside their matching stencil bit (1<<s),
        //               GL_DEPTH_TEST OFF, premultiplied alpha blend (unlit hairlines first, glowing tritium on top!).
        if (optic.valid && fboHasStencil && !optic.oculars.empty()) {
            // Pass R: Reflex / sight ocular stencil write (depth-tested against opaque gun + sight housing)
            glUseProgram(gunProg);
            glActiveTexture(GL_TEXTURE0);
            glBindSampler(0, 0);
            glBindTexture(GL_TEXTURE_2D, activeAtts[0].tex);
            glBindVertexArray(activeAtts[0].vao);
            glUniform1i(uGunTex, 0);
            glUniform1f(uGunAlphaCut, 0.0f);
            glUniform1f(uGunAlphaMul, 1.0f);
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(GL_LEQUAL);
            glDepthMask(GL_FALSE);
            glDisable(GL_BLEND);
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            glEnable(GL_STENCIL_TEST);

            for (const auto& o : optic.oculars) {
                if (o.slot < 0 || o.slot >= 6) continue;
                const bool isScopeOc = optic.att->isScope && (!optic.att->isSight || o.isScopeOcular);
                if (isScopeOc) continue; // Magnified scopes were stamped in Pass S1

                const GLuint bit = static_cast<GLuint>(1u << o.slot);
                glStencilMask(bit);
                glStencilFunc(GL_ALWAYS, static_cast<GLint>(bit), 0xFF);
                glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);

                bool wroteAny = false;
                for (const auto& grp : activeAtts[0].groups) {
                    if (!model::drawableRigidBone(opticFrame, grp.bone)) continue;
                    if (model::scope::part(optic.att->geo, grp.bone) != model::scope::Part::Ocular) continue;
                    const auto gSlot = model::scope::ocularSlot(optic.att->geo, optic.oculars, grp.bone);
                    if (gSlot.value_or(0) != o.slot) continue;
                    drawAttGroup(activeAtts[0], opticFrame, optic.mountMv, grp, 1.0f);
                    wroteAny = true;
                }
                if (wroteAny) {
                    optic.sightMask |= bit;
                }
            }
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glStencilMask(0x00);

            // Pass L: Real-time FLIR Thermal / Night-Vision / Optical lens post-process inside active
            //         magnified scope aperture (falls back cleanly to subtle glass tint when off/unavailable)
            if (optic.scopeCutMask != 0u) {
                const auto& lcfg = optic.att->scopeLens;
                const bool thermEn = scopeThermalEnabled.load(std::memory_order_relaxed);
                const bool expLens = expScopeLensEnabled.load(std::memory_order_relaxed);
                const int ov = thermalModeOverride.load(std::memory_order_relaxed);

                int shaderMode = 0;
                if (thermEn) {
                    if (ov == 1) shaderMode = 3;      // White Hot
                    else if (ov == 2) shaderMode = 4; // Black Hot
                    else if (ov == 3) shaderMode = 5; // Ironbow
                    else if (ov == 4) shaderMode = 1; // NVG Green
                    else if (ov == 5) shaderMode = 2; // NVG White
                    else shaderMode = static_cast<int>(lcfg.visionMode);
                }

                const bool useVisionShader = scopeBgValid && scopeVisionProg && (shaderMode != 0 || expLens);
                if (useVisionShader) {
                    const float tr = static_cast<float>((lcfg.tintRgb >> 16) & 0xFFu) / 255.0f;
                    const float tg = static_cast<float>((lcfg.tintRgb >> 8) & 0xFFu) / 255.0f;
                    const float tb = static_cast<float>(lcfg.tintRgb & 0xFFu) / 255.0f;
                    const float gain = (shaderMode != 0) ? std::max(lcfg.visionGain, 3.0f) : 1.0f;
                    const float noise = (shaderMode != 0) ? std::clamp(lcfg.visionNoise, 0.02f, 0.14f) : 0.0f;
                    const float dist = (shaderMode == 0 && expLens) ? lcfg.distortion : 0.0f;
                    const float aber = (shaderMode == 0 && expLens) ? lcfg.aberration : 0.0f;
                    const float vigS = (shaderMode != 0) ? std::max(lcfg.vignetteStrength, 0.72f) : (lcfg.vignetteStrength * 0.55f);
                    const float vigW = std::clamp(lcfg.vignetteWidth, 0.16f, 0.65f);

                    glDisable(GL_DEPTH_TEST);
                    glDepthMask(GL_FALSE);
                    // Opaque write inside scope stencil bit so processed thermal/NVG image completely
                    // replaces raw dark backbuffer before Pass D composites the crisp reticle on top!
                    glDisable(GL_BLEND);
                    glStencilFunc(GL_NOTEQUAL, 0, optic.scopeCutMask);
                    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);

                    glUseProgram(scopeVisionProg);
                    glBindVertexArray(blitVao);
                    glActiveTexture(GL_TEXTURE0);
                    glBindSampler(0, 0);
                    glBindTexture(GL_TEXTURE_2D, scopeBgTex);
                    glUniform1i(uSvSceneTex, 0);
                    glUniform1i(uSvMode, shaderMode);
                    glUniform1f(uSvGain, gain);
                    glUniform1f(uSvNoise, noise);
                    glUniform1f(uSvTime, frame.idleTime);
                    glUniform1f(uSvAspect, aspect);
                    glUniform2f(uSvTexel, 1.0f / std::max(1.0f, static_cast<float>(scopeBgW)),
                                          1.0f / std::max(1.0f, static_cast<float>(scopeBgH)));
                    glUniform4f(uSvTint, tr, tg, tb, lcfg.tintStrength);
                    glUniform4f(uSvLensParams, dist, aber, vigS, vigW);
                    glDrawArrays(GL_TRIANGLES, 0, 6);
                    draws++;
                    tris += 2;
                } else if (lensProg) {
                    glDisable(GL_DEPTH_TEST);
                    glDepthMask(GL_FALSE);
                    glEnable(GL_BLEND);
                    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
                    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                    glUseProgram(lensProg);
                    glBindVertexArray(blitVao);
                    glUniform2f(uLensCenter, 0.5f, 0.5f);
                    glUniform1f(uLensAspect, aspect);
                    glUniform1f(uLensRadius, -1.0f);
                    glUniform1f(uLensVignette, 0.0f);
                    const float tr = static_cast<float>((lcfg.tintRgb >> 16) & 0xFFu) / 255.0f;
                    const float tg = static_cast<float>((lcfg.tintRgb >> 8) & 0xFFu) / 255.0f;
                    const float tb = static_cast<float>(lcfg.tintRgb & 0xFFu) / 255.0f;
                    const float ta = std::clamp(lcfg.tintStrength * 0.35f, 0.0f, 0.14f);
                    if (ta > 0.005f) {
                        glStencilFunc(GL_NOTEQUAL, 0, optic.scopeCutMask);
                        glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
                        glUniform4f(uLensColor, tr, tg, tb, ta);
                        glDrawArrays(GL_TRIANGLES, 0, 6);
                        draws++;
                        tris += 2;
                    }
                }
            }
            if (lensProg && optic.sightMask != 0u) {
                glDisable(GL_DEPTH_TEST);
                glDepthMask(GL_FALSE);
                glEnable(GL_BLEND);
                glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
                glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                glUseProgram(lensProg);
                glBindVertexArray(blitVao);
                glUniform2f(uLensCenter, 0.5f, 0.5f);
                glUniform1f(uLensAspect, aspect);
                glUniform1f(uLensRadius, -1.0f);
                glUniform1f(uLensVignette, 0.0f);
                glStencilFunc(GL_NOTEQUAL, 0, optic.sightMask);
                glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
                glUniform4f(uLensColor, 0.45f, 0.68f, 0.88f, 0.045f);
                glDrawArrays(GL_TRIANGLES, 0, 6);
                draws++;
                tris += 2;
            }

            // Pass D: Stencil-clipped 3D optical parallax reticles (Part::Division)
            const uint32_t anyOpticMask = optic.scopeCutMask | optic.sightMask;
            if (anyOpticMask != 0u) {
                glUseProgram(gunProg);
                glActiveTexture(GL_TEXTURE0);
                glBindSampler(0, 0);
                glBindTexture(GL_TEXTURE_2D, activeAtts[0].tex);
                glBindVertexArray(activeAtts[0].vao);
                glUniform1i(uGunTex, 0);
                glUniform1f(uGunAlphaCut, 0.02f);
                glUniform1f(uGunAlphaMul, 1.0f);
                glUniform1f(uGunFlashGlow, 0.0f);
                glUniform1f(uGunDynamicLight, 0.0f); // Illuminated optic reticles stay bright at night!
                glDisable(GL_DEPTH_TEST);
                glDepthMask(GL_FALSE);
                glEnable(GL_BLEND);
                glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
                glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
                glEnable(GL_STENCIL_TEST);
                glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
                glStencilMask(0x00);

                // Two clean subpasses: unlit black hairlines / parallax baffles first (u_illum=2.0),
                // then glowing illuminated chevrons / tritium / red-dots on top (u_illum=1.0).
                for (int sub = 0; sub < 2; ++sub) {
                    const bool wantIllum = (sub == 1);
                    for (const auto& grp : activeAtts[0].groups) {
                        if (!model::drawableRigidBone(opticFrame, grp.bone)) continue;
                        if (model::scope::part(optic.att->geo, grp.bone) != model::scope::Part::Division) continue;
                        const auto dSlotOpt = model::scope::divisionSlot(optic.att->geo, grp.bone);
                        int slotIdx = optic.oculars.front().slot;
                        if (dSlotOpt) {
                            const int wantOrder = *dSlotOpt + 1;
                            bool matched = false;
                            for (const auto& oe : optic.oculars) {
                                if (oe.order == wantOrder) { slotIdx = oe.slot; matched = true; break; }
                            }
                            if (!matched && *dSlotOpt >= 0 && *dSlotOpt < static_cast<int>(optic.oculars.size())) {
                                slotIdx = optic.oculars[static_cast<size_t>(*dSlotOpt)].slot;
                            }
                        }
                        if (slotIdx < 0 || slotIdx >= 6) continue;
                        const GLuint bit = static_cast<GLuint>(1u << slotIdx);
                        if ((anyOpticMask & bit) == 0u) continue;

                        const bool isScopeDiv = isSlotScopeOcular(*optic.att, optic.oculars, slotIdx);
                        if (isScopeDiv && !optic.scopeActive) continue;
                        // Unmagnified reflex sights are self-illuminated unless explicitly dark
                        const bool grpIllum = grp.illuminated ||
                            model::scope::isIlluminatedBone(optic.att->geo, grp.bone) ||
                            !isScopeDiv;
                        if (grpIllum != wantIllum) continue;

                        glStencilFunc(GL_NOTEQUAL, 0, bit);
                        drawAttGroup(activeAtts[0], opticFrame, optic.mountMv, grp, wantIllum ? 1.0f : 2.0f);
                    }
                }
            }
        }

        // Reset stencil cleanly before fullscreen FBO blit onto Minecraft's world framebuffer
        glDisable(GL_STENCIL_TEST);
        glStencilMask(0xFF);

        // M12: Smooth frosted-glass Gaussian world blur behind the 3D gun when Attachment (Refit) menu is open!
        if (frame.bgBlurEnabled && refitOpenEase > 0.01f) {
            applyBackgroundBlur(targetFbo, surfW, surfH, refitOpenEase, 0.80f);
        }

        // 5. Composite premultiplied FBO onto Minecraft's world framebuffer (BEFORE 2D HUD / hotbar!)
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(targetFbo));
        // Detect sRGB / float HDR RenderDragon target so we never double-gamma-encode our sRGB gun buffer
        bool linearTarget = false;
        {
            const GLenum att = (targetFbo == 0) ? GL_BACK : GL_COLOR_ATTACHMENT0;
            GLint enc = GL_LINEAR;
            GLint ctype = GL_UNSIGNED_NORMALIZED;
            glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, att, GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING, &enc);
            glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, att, GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &ctype);
            drainGlErrors();
            linearTarget = (enc == GL_SRGB) || (ctype == GL_FLOAT);
        }
        glViewport(0, 0, surfW, surfH);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

        glUseProgram(blitProg);
        glBindVertexArray(blitVao);
        glActiveTexture(GL_TEXTURE0);
        glBindSampler(0, 0);
        glBindTexture(GL_TEXTURE_2D, fboColor);
        glUniform1i(uBlitTex, 0);
        if (uBlitLinear >= 0) glUniform1f(uBlitLinear, linearTarget ? 1.0f : 0.0f);
        glDrawArrays(GL_TRIANGLES, 0, 6);

        framesDrawn.fetch_add(1, std::memory_order_relaxed);
        lastDrawCalls.store(draws, std::memory_order_relaxed);
        lastTriangles.store(tris, std::memory_order_relaxed);
        activeShellsCount.store(drawnShells, std::memory_order_relaxed);
        drawnAttachmentsCount.store(drawnAtts, std::memory_order_relaxed);

        state.restore();
        return true;
    }
};

namespace {

std::atomic<GunRenderer3D::Impl*> gActiveImpl{nullptr};

void detourGlClear(GLbitfield mask) {
    if (!tInOurGl) {
        if (auto* impl = gActiveImpl.load(std::memory_order_acquire)) {
            impl->beforeClear(mask);
        }
    }
    if (gOrigGlClear) gOrigGlClear(mask);
}

void detourGlClearBufferfv(GLenum buffer, GLint drawbuffer, const GLfloat* value) {
    if (!tInOurGl && drawbuffer == 0) {
        GLbitfield mask = 0;
        if (buffer == GL_DEPTH) mask = GL_DEPTH_BUFFER_BIT;
        else if (buffer == GL_COLOR) mask = GL_COLOR_BUFFER_BIT;
        if (mask != 0) {
            if (auto* impl = gActiveImpl.load(std::memory_order_acquire)) {
                impl->beforeClear(mask);
            }
        }
    }
    if (gOrigGlClearBufFv) gOrigGlClearBufFv(buffer, drawbuffer, value);
}

void detourGlClearBufferfi(GLenum buffer, GLint drawbuffer, GLfloat depth, GLint stencil) {
    if (!tInOurGl && buffer == GL_DEPTH_STENCIL) {
        if (auto* impl = gActiveImpl.load(std::memory_order_acquire)) {
            impl->beforeClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        }
    }
    if (gOrigGlClearBufFi) gOrigGlClearBufFi(buffer, drawbuffer, depth, stencil);
}

EGLBoolean detourEglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    if (auto* impl = gActiveImpl.load(std::memory_order_acquire)) {
        impl->onSwapBuffers(dpy, surface);
    }
    return gOrigEglSwap ? gOrigEglSwap(dpy, surface) : EGL_FALSE;
}

} // namespace

GunRenderer3D::GunRenderer3D() : mImpl(std::make_unique<Impl>()) {}

GunRenderer3D::~GunRenderer3D() {
    removeHook();
}

bool GunRenderer3D::installHook(SnapshotFn provider) {
    std::lock_guard lock(gHookMutex);
    mImpl->snapshotFn = std::move(provider);
    gActiveImpl.store(mImpl.get(), std::memory_order_release);

    // Optional pre-UI pass hooks (libGLESv2.so glClear / glClearBuffer*) so the 3D gun
    // renders strictly BEHIND Minecraft's hotbar, crosshair & touch HUD!
    void* glesLib = dlopen("libGLESv2.so", RTLD_NOLOAD);
    if (!glesLib) glesLib = dlopen("libGLESv2.so", RTLD_NOW);
    if (glesLib) {
        if (!gGlClearTarget) {
            if (void* s = dlsym(glesLib, "glClear")) {
                void* orig = nullptr;
                if (pl::memory::hook(s, reinterpret_cast<void*>(&detourGlClear), &orig, pl::memory::HookPriority::Normal) == 0 && orig) {
                    gGlClearTarget = s;
                    gOrigGlClear = reinterpret_cast<GlClearFn>(orig);
                }
            }
        }
        if (!gGlClearBufFvTarget) {
            if (void* s = dlsym(glesLib, "glClearBufferfv")) {
                void* orig = nullptr;
                if (pl::memory::hook(s, reinterpret_cast<void*>(&detourGlClearBufferfv), &orig, pl::memory::HookPriority::Normal) == 0 && orig) {
                    gGlClearBufFvTarget = s;
                    gOrigGlClearBufFv = reinterpret_cast<GlClearBufferfvFn>(orig);
                }
            }
        }
        if (!gGlClearBufFiTarget) {
            if (void* s = dlsym(glesLib, "glClearBufferfi")) {
                void* orig = nullptr;
                if (pl::memory::hook(s, reinterpret_cast<void*>(&detourGlClearBufferfi), &orig, pl::memory::HookPriority::Normal) == 0 && orig) {
                    gGlClearBufFiTarget = s;
                    gOrigGlClearBufFi = reinterpret_cast<GlClearBufferfiFn>(orig);
                }
            }
        }
    }
    const bool preUiOk = (gGlClearTarget != nullptr || gGlClearBufFvTarget != nullptr || gGlClearBufFiTarget != nullptr);
    mImpl->preUiHookInstalled.store(preUiOk, std::memory_order_relaxed);
    __android_log_print(
        ANDROID_LOG_INFO, kTag,
        "Pre-UI pass hooks: glClear=%d clearBufFv=%d clearBufFi=%d",
        gGlClearTarget ? 1 : 0, gGlClearBufFvTarget ? 1 : 0, gGlClearBufFiTarget ? 1 : 0
    );

    if (gEglSwapTarget) {
        mImpl->hookInstalled.store(true, std::memory_order_relaxed);
        return true;
    }

    void* sym = dlsym(RTLD_DEFAULT, "eglSwapBuffers");
    if (!sym) {
        void* eglLib = dlopen("libEGL.so", RTLD_NOW);
        if (eglLib) sym = dlsym(eglLib, "eglSwapBuffers");
    }
    if (!sym) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "eglSwapBuffers symbol not found; 3D gun renderer disabled");
        return false;
    }

    void* orig = nullptr;
    const int rc = pl::memory::hook(
        sym,
        reinterpret_cast<void*>(&detourEglSwapBuffers),
        &orig,
        pl::memory::HookPriority::Normal
    );
    if (rc == 0 && orig) {
        gEglSwapTarget = sym;
        gOrigEglSwap = reinterpret_cast<EglSwapBuffersFn>(orig);
        mImpl->hookInstalled.store(true, std::memory_order_relaxed);
        __android_log_print(ANDROID_LOG_INFO, kTag, "Hooked eglSwapBuffers @ %p for M3 3D gun viewmodel", sym);
        return true;
    }

    __android_log_print(ANDROID_LOG_ERROR, kTag, "hook(eglSwapBuffers) failed rc=%d", rc);
    return false;
}

void GunRenderer3D::removeHook() {
    std::lock_guard lock(gHookMutex);
    gActiveImpl.store(nullptr, std::memory_order_release);
    if (gGlClearBufFiTarget) {
        pl::memory::unhook(gGlClearBufFiTarget, reinterpret_cast<void*>(&detourGlClearBufferfi));
        gGlClearBufFiTarget = nullptr;
        gOrigGlClearBufFi = nullptr;
    }
    if (gGlClearBufFvTarget) {
        pl::memory::unhook(gGlClearBufFvTarget, reinterpret_cast<void*>(&detourGlClearBufferfv));
        gGlClearBufFvTarget = nullptr;
        gOrigGlClearBufFv = nullptr;
    }
    if (gGlClearTarget) {
        pl::memory::unhook(gGlClearTarget, reinterpret_cast<void*>(&detourGlClear));
        gGlClearTarget = nullptr;
        gOrigGlClear = nullptr;
    }
    if (gEglSwapTarget) {
        pl::memory::unhook(gEglSwapTarget, reinterpret_cast<void*>(&detourEglSwapBuffers));
        gEglSwapTarget = nullptr;
        gOrigEglSwap = nullptr;
    }
    mImpl->hookInstalled.store(false, std::memory_order_relaxed);
    mImpl->preUiHookInstalled.store(false, std::memory_order_relaxed);
    { std::lock_guard frameLock(mImpl->frameMutex); mImpl->snapshotFn = nullptr; }
}

void GunRenderer3D::setEnabled(bool enabled) {
    mImpl->enabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setArmsEnabled(bool enabled) {
    mImpl->armsEnabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setShellsEnabled(bool enabled) {
    mImpl->shellsEnabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setTurnInertiaEnabled(bool enabled) {
    mImpl->turnInertiaEnabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setLaserEnabled(bool enabled) {
    mImpl->laserEnabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setSyncArmSkinEnabled(bool enabled) {
    mImpl->syncArmSkinEnabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setDynamicLightingEnabled(bool enabled) {
    mImpl->dynamicLightingEnabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setScopeThermalEnabled(bool enabled) {
    mImpl->scopeThermalEnabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setThermalModeOverride(int mode) {
    mImpl->thermalModeOverride.store(std::clamp(mode, 0, 5), std::memory_order_relaxed);
}

void GunRenderer3D::setLaserColorOverride(int rgb24) {
    mImpl->laserColorOverride.store(rgb24 >= 0 ? (rgb24 & 0xFFFFFF) : -1, std::memory_order_relaxed);
}

void GunRenderer3D::setExperimentalScopeLensEnabled(bool enabled) {
    mImpl->expScopeLensEnabled.store(enabled, std::memory_order_relaxed);
}

void GunRenderer3D::setPlayerSkin(int width, int height, std::vector<uint8_t> rgba) {
    if (width <= 0 || height <= 0 || rgba.size() != static_cast<size_t>(width) * static_cast<size_t>(height) * 4u) {
        return;
    }
    std::lock_guard slock(mImpl->skinMutex);
    mImpl->pendingPlayerSkin.width = width;
    mImpl->pendingPlayerSkin.height = height;
    mImpl->pendingPlayerSkin.rgba = std::move(rgba);
    mImpl->pendingPlayerSkinDirty = true;
}

bool GunRenderer3D::hasSyncedPlayerSkin() const {
    return mImpl->hasPlayerSkin.load(std::memory_order_acquire);
}

void GunRenderer3D::setInMenu(bool inMenu) {
    mImpl->inMenu.store(inMenu, std::memory_order_relaxed);
}

void GunRenderer3D::setInWorld(bool inWorld) {
    mImpl->inWorld.store(inWorld, std::memory_order_relaxed);
}

void GunRenderer3D::setFirstPerson(bool firstPerson) {
    mImpl->firstPerson.store(firstPerson, std::memory_order_relaxed);
}

Renderer3DStats GunRenderer3D::stats() const {
    Renderer3DStats s;
    s.hookInstalled = mImpl->hookInstalled.load(std::memory_order_relaxed);
    s.preUiHookInstalled = mImpl->preUiHookInstalled.load(std::memory_order_relaxed);
    s.drewPreUi = mImpl->drewPreUi.load(std::memory_order_relaxed);
    s.enabled = mImpl->enabled.load(std::memory_order_relaxed);
    s.armsEnabled = mImpl->armsEnabled.load(std::memory_order_relaxed);
    s.shellsEnabled = mImpl->shellsEnabled.load(std::memory_order_relaxed);
    s.turnInertiaEnabled = mImpl->turnInertiaEnabled.load(std::memory_order_relaxed);
    s.laserEnabled = mImpl->laserEnabled.load(std::memory_order_relaxed);
    s.glReady = mImpl->glReady.load(std::memory_order_relaxed);
    s.viewportW = mImpl->viewportW.load(std::memory_order_relaxed);
    s.viewportH = mImpl->viewportH.load(std::memory_order_relaxed);
    s.framesDrawn = mImpl->framesDrawn.load(std::memory_order_relaxed);
    s.lastDrawCalls = mImpl->lastDrawCalls.load(std::memory_order_relaxed);
    s.lastTriangles = mImpl->lastTriangles.load(std::memory_order_relaxed);
    s.activeShells = mImpl->activeShellsCount.load(std::memory_order_relaxed);
    s.drawnAttachments = mImpl->drawnAttachmentsCount.load(std::memory_order_relaxed);
    {
        std::lock_guard lock(mImpl->infoMutex);
        s.loadedModel = mImpl->loadedModel;
    }
    return s;
}

} // namespace tacz::android
