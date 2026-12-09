#include "TouchControls.hpp"

#include "TaczBuiltinAssets.h"
#include "gun/LaserColor.h"
#include <pl/ModMenu.hpp>
#include <pl/ModMenuConfig.hpp>
#include <nlohmann/json.hpp>
#include <stb_image.h>
#include <zlib.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

namespace tacz::android {
namespace {

// M15 Bonus (upstream gun/LaserColor.h): resolve preset or custom HSV hue to 0xRRGGBB (-1 = pack default)
int resolveLaserColorOverrideRgb(const std::string& preset, float hue) {
    if (preset == "red")    return 0xFF1A1A;
    if (preset == "green")  return 0x22FF44;
    if (preset == "blue")   return 0x2277FF;
    if (preset == "cyan")   return 0x00F0FF;
    if (preset == "gold")   return 0xFFBB00;
    if (preset == "violet") return 0xB833FF;
    if (preset == "pink")   return 0xFF33AA;
    if (preset == "white")  return 0xFFFFFF;
    if (preset == "custom") {
        const float h = static_cast<float>(tacz::gun::laser::sliderValue(std::clamp(hue, 0.0f, 1.0f)));
        return tacz::gun::laser::hsbToRgb(h, 1.0f, 1.0f) & 0xFFFFFF;
    }
    return -1;
}

std::string sanitizeLaserPreset(std::string_view v) {
    if (v == "red" || v == "green" || v == "blue" || v == "cyan" ||
        v == "gold" || v == "violet" || v == "pink" || v == "white" || v == "custom") {
        return std::string(v);
    }
    return "default";
}

constexpr const char* kButtonIds[] = {
    "tacz.fire",
    "tacz.aim",
    "tacz.reload",
    "tacz.mode",
    "tacz.inspect",
    "tacz.refit",
    "tacz.melee",
    "tacz.crawl",
};

// Nearly-transparent non-zero ARGB so LeviLauncher doesn't fall back to its dark rounded keycap
// background/border behind our full-frame vanilla Minecraft-style button PNGs.
constexpr uint32_t kTransparentBtnColor = 0x01000000u;

uint32_t scaleArgbAlpha(uint32_t argb, float opacity) {
    const float op = std::clamp(opacity, 0.15f, 1.0f);
    const uint32_t a = (argb >> 24) & 0xFFu;
    const uint32_t na = static_cast<uint32_t>(std::clamp(std::round(static_cast<float>(a) * op), 1.0f, 255.0f));
    return (na << 24) | (argb & 0x00FFFFFFu);
}

void appendBe32(std::vector<unsigned char>& out, uint32_t v) {
    out.push_back(static_cast<unsigned char>((v >> 24) & 0xFFu));
    out.push_back(static_cast<unsigned char>((v >> 16) & 0xFFu));
    out.push_back(static_cast<unsigned char>((v >> 8) & 0xFFu));
    out.push_back(static_cast<unsigned char>(v & 0xFFu));
}

void appendPngChunk(std::vector<unsigned char>& out, const char type[4], const unsigned char* data, size_t len) {
    appendBe32(out, static_cast<uint32_t>(len));
    const size_t typePos = out.size();
    out.insert(out.end(), type, type + 4);
    if (len > 0 && data) out.insert(out.end(), data, data + len);
    uLong crc = ::crc32(0L, Z_NULL, 0);
    crc = ::crc32(crc, out.data() + typePos, static_cast<uInt>(4 + len));
    appendBe32(out, static_cast<uint32_t>(crc));
}

// Re-encode an embedded RGBA button PNG with every pixel's alpha channel multiplied by `opacity`.
// At opacity >= 0.995, copies the raw PNG bytes verbatim with zero decoding cost.
void buildOpacityButtonPng(const unsigned char* srcData, size_t srcSize, float opacity,
                           std::vector<unsigned char>& dst) {
    dst.clear();
    if (!srcData || srcSize == 0) return;
    const float op = std::clamp(opacity, 0.15f, 1.0f);
    if (op >= 0.995f) {
        dst.assign(srcData, srcData + srcSize);
        return;
    }

    int w = 0, h = 0, ch = 0;
    stbi_uc* rgba = stbi_load_from_memory(srcData, static_cast<int>(srcSize), &w, &h, &ch, 4);
    if (!rgba || w <= 0 || h <= 0) {
        if (rgba) stbi_image_free(rgba);
        dst.assign(srcData, srcData + srcSize);
        return;
    }

    // Downsample 512x512 -> 256x256 when re-encoding live so all 16 icons compress in <12ms total
    // while staying razor-sharp on high-DPI Android displays (using box filter 2x2).
    int ow = w, oh = h;
    std::vector<unsigned char> raw;
    if (w == 512 && h == 512) {
        ow = 256;
        oh = 256;
        raw.resize(static_cast<size_t>(oh) * (1u + static_cast<size_t>(ow) * 4u));
        for (int y = 0; y < oh; ++y) {
            unsigned char* row = raw.data() + static_cast<size_t>(y) * (1u + static_cast<size_t>(ow) * 4u);
            row[0] = 0; // PNG filter: None
            const stbi_uc* s0 = rgba + static_cast<size_t>(y * 2) * static_cast<size_t>(w) * 4u;
            const stbi_uc* s1 = s0 + static_cast<size_t>(w) * 4u;
            for (int x = 0; x < ow; ++x) {
                const int sx = x * 8;
                const int aSum = s0[sx + 3] + s0[sx + 7] + s1[sx + 3] + s1[sx + 7];
                if (aSum == 0) {
                    row[1 + x * 4 + 0] = 0;
                    row[1 + x * 4 + 1] = 0;
                    row[1 + x * 4 + 2] = 0;
                    row[1 + x * 4 + 3] = 0;
                } else {
                    row[1 + x * 4 + 0] = static_cast<unsigned char>((s0[sx + 0] * s0[sx + 3] + s0[sx + 4] * s0[sx + 7] + s1[sx + 0] * s1[sx + 3] + s1[sx + 4] * s1[sx + 7]) / aSum);
                    row[1 + x * 4 + 1] = static_cast<unsigned char>((s0[sx + 1] * s0[sx + 3] + s0[sx + 5] * s0[sx + 7] + s1[sx + 1] * s1[sx + 3] + s1[sx + 5] * s1[sx + 7]) / aSum);
                    row[1 + x * 4 + 2] = static_cast<unsigned char>((s0[sx + 2] * s0[sx + 3] + s0[sx + 6] * s0[sx + 7] + s1[sx + 2] * s1[sx + 3] + s1[sx + 6] * s1[sx + 7]) / aSum);
                    row[1 + x * 4 + 3] = static_cast<unsigned char>(std::clamp(std::round((static_cast<float>(aSum) * 0.25f) * op), 0.0f, 255.0f));
                }
            }
        }
    } else {
        raw.resize(static_cast<size_t>(oh) * (1u + static_cast<size_t>(ow) * 4u));
        for (int y = 0; y < oh; ++y) {
            unsigned char* row = raw.data() + static_cast<size_t>(y) * (1u + static_cast<size_t>(ow) * 4u);
            row[0] = 0;
            const stbi_uc* src = rgba + static_cast<size_t>(y) * static_cast<size_t>(ow) * 4u;
            for (int x = 0; x < ow; ++x) {
                row[1 + x * 4 + 0] = src[x * 4 + 0];
                row[1 + x * 4 + 1] = src[x * 4 + 1];
                row[1 + x * 4 + 2] = src[x * 4 + 2];
                row[1 + x * 4 + 3] = static_cast<unsigned char>(std::clamp(std::round(static_cast<float>(src[x * 4 + 3]) * op), 0.0f, 255.0f));
            }
        }
    }
    stbi_image_free(rgba);

    uLongf compBound = ::compressBound(static_cast<uLong>(raw.size()));
    std::vector<unsigned char> comp(compBound);
    if (::compress2(comp.data(), &compBound, raw.data(), static_cast<uLong>(raw.size()), Z_BEST_SPEED) != Z_OK) {
        dst.assign(srcData, srcData + srcSize);
        return;
    }

    static constexpr unsigned char kPngSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    dst.reserve(64 + compBound);
    dst.insert(dst.end(), kPngSig, kPngSig + 8);

    std::vector<unsigned char> ihdr;
    ihdr.reserve(13);
    appendBe32(ihdr, static_cast<uint32_t>(ow));
    appendBe32(ihdr, static_cast<uint32_t>(oh));
    ihdr.push_back(8); // bit depth
    ihdr.push_back(6); // color type: RGBA
    ihdr.push_back(0); // compression
    ihdr.push_back(0); // filter
    ihdr.push_back(0); // interlace
    appendPngChunk(dst, "IHDR", ihdr.data(), ihdr.size());
    appendPngChunk(dst, "IDAT", comp.data(), static_cast<size_t>(compBound));
    appendPngChunk(dst, "IEND", nullptr, 0);
}

const tacz::pack::builtin::Image* findButtonPng(const char* stem) {
    if (!stem) return nullptr;
    for (const auto& img : tacz::pack::builtin::buttonIcons) {
        if (std::strcmp(img.path, stem) == 0) {
            return &img;
        }
    }
    return nullptr;
}

bool registerMinecraftButton(
    const char* buttonId,
    const char* moduleId,
    const std::string& modId,
    const char* displayName,
    const char* label,
    pl::modmenu::ButtonBehavior behavior,
    float scale,
    float opacity,
    const char* normalPngStem,
    const char* pressedPngStem,
    std::function<void(std::string_view, pl::modmenu::ButtonEvent, float)> onEvent
) {
    pl::modmenu::ButtonInfo info{};
    info.buttonId = buttonId;
    info.moduleId = moduleId;
    info.displayName = displayName;
    info.modId = modId;
    info.label = label;
    info.behavior = behavior;
    info.defaultVisible = true;
    info.stylePreset = pl::modmenu::ButtonStylePreset::Keycap;
    info.normalBgColor = kTransparentBtnColor;
    info.activeBgColor = kTransparentBtnColor;
    info.borderColor = kTransparentBtnColor;
    info.textColor = scaleArgbAlpha(0xFFFFFFFFu, opacity);
    info.activeTextColor = scaleArgbAlpha(0xFFFFFFFFu, opacity);
    info.widthScale = scale;
    info.heightScale = scale;
    info.iconFormat = pl::modmenu::ButtonIconFormat::Png;
    info.hideLabelWhenIconPresent = true;
    if (const auto* norm = findButtonPng(normalPngStem); norm && norm->data && norm->size > 0) {
        buildOpacityButtonPng(norm->data, norm->size, opacity, info.iconData);
    }
    if (const auto* pres = findButtonPng(pressedPngStem); pres && pres->data && pres->size > 0) {
        buildOpacityButtonPng(pres->data, pres->size, opacity, info.activeIconData);
    }
    info.onEvent = std::move(onEvent);
    return pl::modmenu::registerButton(info);
}

bool parseBool(std::string_view v) {
    return v == "true" || v == "1" || v == "on" || v == "yes";
}

float parseFloat(std::string_view v, float fallback, float lo, float hi) {
    std::string tmp(v);
    char* end = nullptr;
    const float val = std::strtof(tmp.c_str(), &end);
    if (end == tmp.c_str() || !std::isfinite(val)) return fallback;
    return std::clamp(val, lo, hi);
}

int parseInt(std::string_view v, int fallback, int lo, int hi) {
    std::string tmp(v);
    char* end = nullptr;
    const long val = std::strtol(tmp.c_str(), &end, 10);
    if (end == tmp.c_str()) return fallback;
    return static_cast<int>(std::clamp<long>(val, lo, hi));
}

std::string fmtFloat(float v) {
    char b[32];
    std::snprintf(b, sizeof(b), "%.2f", v);
    return b;
}

std::string boolStr(bool v) { return v ? "true" : "false"; }

int thermalChoiceToInt(std::string_view v) {
    if (v == "white_hot") return 1;
    if (v == "black_hot") return 2;
    if (v == "ironbow") return 3;
    if (v == "nvg_green") return 4;
    if (v == "nvg_white") return 5;
    return 0;
}

std::string thermalIntToChoice(int m) {
    switch (m) {
        case 1: return "white_hot";
        case 2: return "black_hot";
        case 3: return "ironbow";
        case 4: return "nvg_green";
        case 5: return "nvg_white";
        default: return "auto";
    }
}

pl::modmenu::ConfigNodeV2 makeToggle(
    std::string key, std::string cat, std::string title, std::string desc, bool cur, bool def = true
) {
    pl::modmenu::ConfigNodeV2 n{};
    n.id = key;
    n.key = std::move(key);
    n.category = std::move(cat);
    n.title = std::move(title);
    n.description = std::move(desc);
    n.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    n.defaultValue = boolStr(def);
    n.currentValue = boolStr(cur);
    n.hasCurrentValue = true;
    return n;
}

pl::modmenu::ConfigNodeV2 makeSliderFloat(
    std::string key, std::string cat, std::string title, std::string desc,
    float cur, float def, float lo, float hi, float step, std::string unit = {}
) {
    pl::modmenu::ConfigNodeV2 n{};
    n.id = key;
    n.key = std::move(key);
    n.category = std::move(cat);
    n.title = std::move(title);
    n.description = std::move(desc);
    n.type = pl::modmenu::ConfigControlTypeV2::SliderFloat;
    n.defaultValue = fmtFloat(def);
    n.currentValue = fmtFloat(cur);
    n.hasCurrentValue = true;
    n.minValue = fmtFloat(lo);
    n.maxValue = fmtFloat(hi);
    n.step = fmtFloat(step);
    n.unit = std::move(unit);
    return n;
}

pl::modmenu::ConfigNodeV2 makeSliderInt(
    std::string key, std::string cat, std::string title, std::string desc,
    int cur, int def, int lo, int hi, int step, std::string unit = {}
) {
    pl::modmenu::ConfigNodeV2 n{};
    n.id = key;
    n.key = std::move(key);
    n.category = std::move(cat);
    n.title = std::move(title);
    n.description = std::move(desc);
    n.type = pl::modmenu::ConfigControlTypeV2::SliderInt;
    n.defaultValue = std::to_string(def);
    n.currentValue = std::to_string(cur);
    n.hasCurrentValue = true;
    n.minValue = std::to_string(lo);
    n.maxValue = std::to_string(hi);
    n.step = std::to_string(step);
    n.unit = std::move(unit);
    return n;
}

pl::modmenu::ConfigNodeV2 makeChoice(
    std::string key, std::string cat, std::string title, std::string desc,
    std::string cur, std::string def,
    std::vector<std::pair<std::string, std::string>> opts
) {
    pl::modmenu::ConfigNodeV2 n{};
    n.id = key;
    n.key = std::move(key);
    n.category = std::move(cat);
    n.title = std::move(title);
    n.description = std::move(desc);
    n.type = pl::modmenu::ConfigControlTypeV2::Choice;
    n.choiceStyle = pl::modmenu::ConfigChoiceStyleV2::Dropdown;
    n.defaultValue = std::move(def);
    n.currentValue = std::move(cur);
    n.hasCurrentValue = true;
    for (auto& [val, lbl] : opts) {
        pl::modmenu::ConfigOptionV2 o{};
        o.value = std::move(val);
        o.label = std::move(lbl);
        n.options.push_back(std::move(o));
    }
    return n;
}

pl::modmenu::ConfigNodeV2 makeButton(
    std::string key, std::string cat, std::string title, std::string desc
) {
    pl::modmenu::ConfigNodeV2 n{};
    n.id = key;
    n.key = std::move(key);
    n.category = std::move(cat);
    n.title = std::move(title);
    n.description = std::move(desc);
    n.type = pl::modmenu::ConfigControlTypeV2::Button;
    n.actionValue = "true";
    return n;
}

pl::modmenu::ConfigNodeV2 makeInfo(
    std::string id, std::string cat, std::string title, std::string desc
) {
    pl::modmenu::ConfigNodeV2 n{};
    n.id = id;
    n.key = std::move(id);
    n.category = std::move(cat);
    n.title = std::move(title);
    n.description = std::move(desc);
    n.type = pl::modmenu::ConfigControlTypeV2::Info;
    return n;
}

} // namespace

void TouchControls::setConfigPath(const std::filesystem::path& path) {
    mConfigPath = path;
}

void TouchControls::loadConfigFromDisk() {
    if (mConfigPath.empty()) return;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(mConfigPath, ec)) return;
    try {
        std::ifstream f(mConfigPath);
        if (!f) return;
        nlohmann::json j;
        f >> j;
        if (!j.is_object()) return;
        auto gb = [&](const char* k, bool& dst) {
            if (auto it = j.find(k); it != j.end() && it->is_boolean()) dst = it->get<bool>();
        };
        auto gf = [&](const char* k, float& dst, float lo, float hi) {
            if (auto it = j.find(k); it != j.end() && it->is_number()) dst = std::clamp(it->get<float>(), lo, hi);
        };
        auto gi = [&](const char* k, int& dst, int lo, int hi) {
            if (auto it = j.find(k); it != j.end() && it->is_number_integer()) dst = std::clamp(it->get<int>(), lo, hi);
        };
        gb("show_buttons", mButtonsEnabled);
        gb("show_hud", mHudEnabled);
        gb("hold_only", mHoldOnlyHud);
        gb("custom_icons", mCustomIcons);
        gb("render_3d", mRender3D);
        gb("render_arms", mRenderArms);
        gb("sync_arm_skin", mSyncArmSkin);
        gb("dynamic_lighting", mDynamicLighting);
        gb("enable_scope_thermal", mScopeThermal);
        gi("thermal_mode", mThermalModeOverride, 0, 5);
        gb("enable_exp_scope_lens", mExpScopeLens);
        gb("shell_ejection", mShellEjection);
        gb("turn_inertia", mTurnInertia);
        gb("laser_beam", mLaserBeam);
        gb("audio_enabled", mAudioEnabled);
        gb("ads_fov_zoom", mAdsFovZoom);
        gb("camera_recoil", mCameraRecoil);
        gb("ads_low_sens", mAdsLowSens);
        gb("server_ballistics", mServerBallistics);
        gb("fire_drag_look", mCfg.fireDragLook);
        gf("fire_drag_sensitivity", mCfg.fireDragSensitivity, 0.25f, 2.0f);
        gb("aim_toggle", mAimToggle);
        mCfg.holdToAim = !mAimToggle;
        gb("hold_to_crawl", mCfg.holdToCrawl);
        gb("auto_reload", mCfg.autoReload);
        gf("zoom_sens_mult", mCfg.zoomSensitivityMult, 0.10f, 1.50f);
        gf("screen_dist_coeff", mCfg.screenDistanceCoeff, 0.30f, 1.50f);
        gb("kill_amount_enable", mCfg.killAmountEnable);
        gf("kill_amount_duration", mCfg.killAmountDurationSec, 0.5f, 15.0f);
        gb("hit_marker_enable", mCfg.hitMarkerEnable);
        gb("auto_hide_buttons", mCfg.autoHideButtons);
        if (auto it = j.find("crosshair_type"); it != j.end() && it->is_string()) mCfg.crosshairType = it->get<std::string>();
        gb("fp_bullet_tracer", mCfg.fpBulletTracer);
        gi("damage_counter_reset", mCfg.damageCounterResetSec, 1, 30);
        gb("survival_att_lock", mCfg.survivalAttLock);
        gb("creative_consume_ammo", mCfg.creativeConsumeAmmo);
        gb("auto_reload_respawn", mCfg.autoReloadRespawn);
        gb("enable_crawl", mCfg.enableCrawl);
        gb("airborne_inaccuracy", mCfg.airborneInaccuracy);
        gb("destroy_glass", mCfg.destroyGlass);
        gb("explosive_breaks_blocks", mCfg.explosiveBreaksBlocks);
        gb("ignite_block", mCfg.igniteBlock);
        gb("ignite_entity", mCfg.igniteEntity);
        gf("damage_mult", mCfg.damageBaseMult, 0.20f, 5.00f);
        gf("headshot_mult", mCfg.headshotBaseMult, 0.50f, 4.00f);
        gf("armor_ignore_mult", mCfg.armorIgnoreBaseMult, 0.00f, 2.00f);
        gf("bullet_speed_mult", mCfg.bulletSpeedMult, 0.25f, 3.00f);
        gi("sound_alert_dist", mCfg.soundAlertDistance, 0, 128);
        gi("target_sound_dist", mCfg.targetSoundDistance, 16, 256);
        gf("master_volume", mCfg.masterVolume, 0.00f, 1.50f);
        gb("creative_tabs_enabled", mCreativeTabsEnabled);
        gf("ammo_hud_x", mCfg.ammoHudX, -1.0f, 1.0f);
        gf("ammo_hud_y", mCfg.ammoHudY, -1.0f, 1.0f);
        gf("ammo_hud_scale", mCfg.ammoHudScale, 0.50f, 1.80f);
        gf("ammo_hud_opacity", mCfg.ammoHudOpacity, 0.15f, 1.00f);
        gf("refit_hud_x", mCfg.refitHudX, -1.0f, 1.0f);
        gf("refit_hud_y", mCfg.refitHudY, -1.0f, 1.0f);
        gf("refit_hud_scale", mCfg.refitHudScale, 0.60f, 1.50f);
        gf("refit_hud_opacity", mCfg.refitHudOpacity, 0.20f, 1.00f);
        gf("button_opacity", mCfg.buttonOpacity, 0.15f, 1.00f);
        gf("button_scale", mCfg.buttonScale, 0.60f, 1.60f);
        gb("refit_bg_blur", mCfg.refitBgBlur);
        if (auto it = j.find("laser_color"); it != j.end() && it->is_string()) {
            mCfg.laserColorPreset = sanitizeLaserPreset(it->get<std::string>());
        }
        gf("laser_hue", mCfg.laserHue, 0.0f, 1.0f);
        static constexpr const char* kBtnKeys[8] = {
            "btn_fire", "btn_aim", "btn_reload", "btn_mode",
            "btn_inspect", "btn_refit", "btn_melee", "btn_prone"
        };
        for (int i = 0; i < 8; ++i) {
            const std::string kx = std::string(kBtnKeys[i]) + "_x";
            const std::string ky = std::string(kBtnKeys[i]) + "_y";
            gf(kx.c_str(), mCfg.btnX[static_cast<size_t>(i)], -1.0f, 1.0f);
            gf(ky.c_str(), mCfg.btnY[static_cast<size_t>(i)], -1.0f, 1.0f);
        }
        // M15 one-time config migration: M14 saved auto_hide_buttons=false by default;
        // reset once to true on upgrade so buttons auto-hide when unequipping a gun
        // (future user choices in M15+ are preserved via config_ver >= 15).
        int cfgVer = 0;
        gi("config_ver", cfgVer, 0, 999);
        if (cfgVer < 15) {
            mCfg.autoHideButtons = true;
        }
        mCfg.showButtons = mButtonsEnabled;
        mCfg.hudEditMode = false; // Never start in layout edit mode after restart
    } catch (...) {}
}

void TouchControls::saveConfigToDisk() const {
    if (mConfigPath.empty()) return;
    try {
        std::error_code ec;
        std::filesystem::create_directories(mConfigPath.parent_path(), ec);
        nlohmann::json j = {
            {"config_ver", 16},
            {"fire_drag_look", mCfg.fireDragLook},
            {"fire_drag_sensitivity", mCfg.fireDragSensitivity},
            {"show_buttons", mButtonsEnabled},
            {"show_hud", mHudEnabled},
            {"hold_only", mHoldOnlyHud},
            {"custom_icons", mCustomIcons},
            {"render_3d", mRender3D},
            {"render_arms", mRenderArms},
            {"sync_arm_skin", mSyncArmSkin},
            {"dynamic_lighting", mDynamicLighting},
            {"enable_scope_thermal", mScopeThermal},
            {"thermal_mode", mThermalModeOverride},
            {"enable_exp_scope_lens", mExpScopeLens},
            {"shell_ejection", mShellEjection},
            {"turn_inertia", mTurnInertia},
            {"laser_beam", mLaserBeam},
            {"audio_enabled", mAudioEnabled},
            {"ads_fov_zoom", mAdsFovZoom},
            {"camera_recoil", mCameraRecoil},
            {"ads_low_sens", mAdsLowSens},
            {"server_ballistics", mServerBallistics},
            {"aim_toggle", mAimToggle},
            {"hold_to_crawl", mCfg.holdToCrawl},
            {"auto_reload", mCfg.autoReload},
            {"zoom_sens_mult", mCfg.zoomSensitivityMult},
            {"screen_dist_coeff", mCfg.screenDistanceCoeff},
            {"kill_amount_enable", mCfg.killAmountEnable},
            {"kill_amount_duration", mCfg.killAmountDurationSec},
            {"hit_marker_enable", mCfg.hitMarkerEnable},
            {"auto_hide_buttons", mCfg.autoHideButtons},
            {"crosshair_type", mCfg.crosshairType},
            {"fp_bullet_tracer", mCfg.fpBulletTracer},
            {"damage_counter_reset", mCfg.damageCounterResetSec},
            {"survival_att_lock", mCfg.survivalAttLock},
            {"creative_consume_ammo", mCfg.creativeConsumeAmmo},
            {"auto_reload_respawn", mCfg.autoReloadRespawn},
            {"enable_crawl", mCfg.enableCrawl},
            {"airborne_inaccuracy", mCfg.airborneInaccuracy},
            {"destroy_glass", mCfg.destroyGlass},
            {"explosive_breaks_blocks", mCfg.explosiveBreaksBlocks},
            {"ignite_block", mCfg.igniteBlock},
            {"ignite_entity", mCfg.igniteEntity},
            {"damage_mult", mCfg.damageBaseMult},
            {"headshot_mult", mCfg.headshotBaseMult},
            {"armor_ignore_mult", mCfg.armorIgnoreBaseMult},
            {"bullet_speed_mult", mCfg.bulletSpeedMult},
            {"sound_alert_dist", mCfg.soundAlertDistance},
            {"target_sound_dist", mCfg.targetSoundDistance},
            {"master_volume", mCfg.masterVolume},
            {"creative_tabs_enabled", mCreativeTabsEnabled},
            {"ammo_hud_x", mCfg.ammoHudX},
            {"ammo_hud_y", mCfg.ammoHudY},
            {"ammo_hud_scale", mCfg.ammoHudScale},
            {"ammo_hud_opacity", mCfg.ammoHudOpacity},
            {"refit_hud_x", mCfg.refitHudX},
            {"refit_hud_y", mCfg.refitHudY},
            {"refit_hud_scale", mCfg.refitHudScale},
            {"refit_hud_opacity", mCfg.refitHudOpacity},
            {"button_opacity", mCfg.buttonOpacity},
            {"button_scale", mCfg.buttonScale},
            {"refit_bg_blur", mCfg.refitBgBlur},
            {"laser_color", mCfg.laserColorPreset},
            {"laser_hue", mCfg.laserHue},
            {"btn_fire_x", mCfg.btnX[0]},    {"btn_fire_y", mCfg.btnY[0]},
            {"btn_aim_x", mCfg.btnX[1]},     {"btn_aim_y", mCfg.btnY[1]},
            {"btn_reload_x", mCfg.btnX[2]},  {"btn_reload_y", mCfg.btnY[2]},
            {"btn_mode_x", mCfg.btnX[3]},    {"btn_mode_y", mCfg.btnY[3]},
            {"btn_inspect_x", mCfg.btnX[4]}, {"btn_inspect_y", mCfg.btnY[4]},
            {"btn_refit_x", mCfg.btnX[5]},   {"btn_refit_y", mCfg.btnY[5]},
            {"btn_melee_x", mCfg.btnX[6]},   {"btn_melee_y", mCfg.btnY[6]},
            {"btn_prone_x", mCfg.btnX[7]},   {"btn_prone_y", mCfg.btnY[7]},
        };
        std::ofstream f(mConfigPath, std::ios::trunc);
        if (f) f << j.dump(2);
    } catch (...) {}
}

void TouchControls::pushConfigSchema() {
    pl::modmenu::ConfigSchemaBuilder b;
    b.defaultCategory("controls")
        .category("controls", "Touch Controls", "Mobile touch buttons, aiming & reload behavior")
        .category("render", "3D & Optics", "First-person gun view, lighting, thermal/NVG scopes & player skin")
        .category("hud", "HUD & Crosshair", "Weapon HUD, crosshair style & hit feedback")
        .category("audio", "Audio", "Gun sound effects & master volume")
        .category("gameplay", "Gameplay", "Server ballistics, damage scaling & Survival rules")
        .category("tools", "Packs & Tools", "Gunpacks, loadouts & Refit shortcuts");

    // Touch Controls (ZERO keyboard/mouse settings!)
    b.node(makeToggle("show_buttons", "controls", "Show Touch Buttons", "Display crisp Minecraft-style on-screen TaCZ touch controls.", mButtonsEnabled, true));
    b.node(makeToggle("auto_hide_buttons", "controls", "Auto-Hide Buttons (Empty Hand)", "ON = hide all 8 touch buttons when not holding a gun in your hotbar (they still appear inside HUD Editor so you can drag them anytime!).", mCfg.autoHideButtons, true));
    b.node(makeSliderInt("button_opacity", "controls", "Touch Buttons Opacity", "Adjust transparency of all 8 on-screen TaCZ touch buttons (15%–100%). Applies live & saves across restarts.",
        static_cast<int>(std::round(mCfg.buttonOpacity * 100.0f)), 100, 15, 100, 5, "%"));
    b.node(makeSliderFloat("button_scale", "controls", "Touch Buttons Scale", "Resize all 8 on-screen TaCZ touch buttons (0.60x–1.60x).",
        mCfg.buttonScale, 1.00f, 0.60f, 1.60f, 0.05f, "x"));
    b.node(makeToggle("fire_drag_look", "controls", "Fire Button: Drag to Aim", "Keep firing and move the camera with the same finger. OFF restores the fixed fire button. Does not send vanilla attack/mining touches.", mCfg.fireDragLook, true));
    b.node(makeSliderFloat("fire_drag_sensitivity", "controls", "Fire Drag Sensitivity", "Camera travel while dragging FIRE; ADS sensitivity still applies.", mCfg.fireDragSensitivity, 1.0f, 0.25f, 2.0f, 0.05f, "x"));
    b.node(makeToggle("aim_toggle", "controls", "Tap-to-Aim (Toggle ADS)", "ON = tap once to aim; OFF = hold Aim button (upstream holdToAim).", mAimToggle, true));
    b.node(makeToggle("auto_reload", "controls", "Auto-Reload When Empty", "Automatically start reloading when firing the last round in the magazine.", mCfg.autoReload, false));
    b.node(makeToggle("enable_crawl", "controls", "Enable Prone Crawl", "Allow using the Crawl touch button for low-profile prone shooting.", mCfg.enableCrawl, true));
    b.node(makeToggle("ads_low_sens", "controls", "ADS Lower Sensitivity", "Reduce touch look speed while zoomed down sights or scopes.", mAdsLowSens, true));
    b.node(makeSliderFloat("zoom_sens_mult", "controls", "Zoom Sensitivity Multiplier", "Base touch sensitivity factor while aiming (upstream zoomSensitivityBaseMultiplier).", mCfg.zoomSensitivityMult, 0.50f, 0.10f, 1.50f, 0.05f, "x"));

    // 3D Render & Optics
    b.node(makeToggle("render_3d", "render", "3D First-Person Gun", "Enable native GLES3 animated first-person gun rendering.", mRender3D, true));
    b.node(makeToggle("render_arms", "render", "First-Person Player Arms", "Render left and right player arms holding the gun.", mRenderArms, true));
    b.node(makeToggle("sync_arm_skin", "render", "Sync Arms to Player Skin", "Automatically match first-person gun arms (including jacket/sleeve layer) to your Minecraft skin.", mSyncArmSkin, true));
    b.node(makeToggle("dynamic_lighting", "render", "Dynamic Darkness & Torch Lighting", "Adjust 1P gun brightness smoothly at night, in caves, and near torches/lava.", mDynamicLighting, true));
    b.node(makeToggle("enable_scope_thermal", "render", "Thermal & Night-Vision Scopes", "Enable real-time FLIR thermal (REAP-IR, XL50, FMP13) and NVG scope vision shaders.", mScopeThermal, true));
    b.node(makeChoice("thermal_mode", "render", "Scope Vision Override", "Keep Auto to use each optic's authentic mode, or preview any thermal/NVG palette on magnified scopes.",
        thermalIntToChoice(mThermalModeOverride), "auto",
        {{"auto", "Auto (Per Scope)"}, {"white_hot", "Thermal: White Hot"}, {"black_hot", "Thermal: Black Hot"},
         {"ironbow", "Thermal: Ironbow"}, {"nvg_green", "Night Vision: Green"}, {"nvg_white", "Night Vision: White"}}));
    b.node(makeToggle("enable_exp_scope_lens", "render", "Optical Lens Coating & Vignette", "Render subtle optical glass distortion, chromatic edge shift, tint & vignette on magnified scopes.", mExpScopeLens, true));
    b.node(makeToggle("ads_fov_zoom", "render", "ADS World FOV Zoom", "Zoom Minecraft world camera according to equipped optic magnification.", mAdsFovZoom, true));
    b.node(makeToggle("camera_recoil", "render", "Camera Recoil Kick", "Apply upstream spline-based vertical & horizontal camera recoil when firing.", mCameraRecoil, true));
    b.node(makeToggle("shell_ejection", "render", "3D Brass Shell Ejection", "Eject spinning caliber-accurate 3D shell casings when firing.", mShellEjection, true));
    b.node(makeToggle("turn_inertia", "render", "Camera Turn Weapon Sway", "Apply smooth inertia sway to the 1P gun when turning.", mTurnInertia, true));
    b.node(makeToggle("laser_beam", "render", "3D Tactical Laser Beams", "Render additive 3D laser beams from mounted laser attachments.", mLaserBeam, true));
    b.node(makeChoice("laser_color", "render", "Laser Beam Color", "Override tactical laser color across all mounted lasers (upstream gun/LaserColor.h). Pick 'Custom Hue' to use the HSV slider below.",
        mCfg.laserColorPreset, "default",
        {{"default", "Pack Default"}, {"red", "Tactical Red"}, {"green", "NVG Green"},
         {"blue", "Cobalt Blue"}, {"cyan", "Ice Cyan"}, {"gold", "Amber Gold"},
         {"violet", "Violet"}, {"pink", "Hot Pink"}, {"white", "Pure White"},
         {"custom", "Custom HSV Hue"}}));
    b.node(makeSliderFloat("laser_hue", "render", "Custom Laser Hue (HSV)", "Hue angle [0.00–1.00] when Laser Beam Color is set to Custom HSV Hue (red -> yellow -> green -> cyan -> blue -> magenta).",
        mCfg.laserHue, 0.00f, 0.00f, 1.00f, 0.01f, ""));
    b.node(makeToggle("fp_bullet_tracer", "render", "Vanilla TaCZ 3D Bullet Tracers", "Render authentic upstream per-caliber glowing 3D tracer beams from the muzzle (replaces white endrod particles).", mCfg.fpBulletTracer, true));

    // HUD & Crosshair + Drag / Resize / Opacity Layout Editor
    b.node(makeToggle("show_hud", "hud", "Show Weapon Ammo HUD", "Display TaCZ gun silhouette, mag counter, reserve ammo & fire mode.", mHudEnabled, true));
    b.node(makeToggle("hold_only", "hud", "Auto-Hide HUD (Empty Hand)", "Only show the TaCZ HUD while holding a firearm.", mHoldOnlyHud, true));
    b.node(makeToggle("refit_bg_blur", "hud", "Attachment & Workbench Background Blur", "Soft frosted-glass world blur behind the 3D gun during Attachment (Refit) menu and Workbench UI.", mCfg.refitBgBlur, true));
    b.node(makeToggle("hud_edit_mode", "hud", "Edit HUD Layout (Free Drag & Resize)", "Show live draggable frames on-screen for ALL 8 touch buttons, Ammo Reserve, and Attachment Menu (with BTN scale/opacity & corner resize).", mCfg.hudEditMode, false));
    b.node(makeSliderFloat("ammo_hud_scale", "hud", "Ammo Reserve Size", "Scale of the Ammo Reserve HUD panel (0.50x–1.80x).", mCfg.ammoHudScale, 1.00f, 0.50f, 1.80f, 0.01f, "x"));
    b.node(makeSliderInt("ammo_hud_opacity", "hud", "Ammo Reserve Opacity", "Transparency of the Ammo Reserve HUD panel (15%–100%).",
        static_cast<int>(std::round(mCfg.ammoHudOpacity * 100.0f)), 100, 15, 100, 5, "%"));
    b.node(makeSliderFloat("ammo_hud_x", "hud", "Ammo Reserve X Position", "Free horizontal placement (0.00 = left, 1.00 = right). Drag freely in HUD Editor with zero snapping.",
        mCfg.ammoHudX >= 0.0f ? mCfg.ammoHudX : 0.98f, 0.98f, 0.00f, 1.00f, 0.001f, ""));
    b.node(makeSliderFloat("ammo_hud_y", "hud", "Ammo Reserve Y Position", "Free vertical placement (0.00 = top, 1.00 = bottom). Drag freely in HUD Editor with zero snapping.",
        mCfg.ammoHudY >= 0.0f ? mCfg.ammoHudY : 0.97f, 0.97f, 0.00f, 1.00f, 0.001f, ""));
    b.node(makeSliderFloat("refit_hud_scale", "hud", "Attachment Menu Size", "Scale of the Refit attachment slots & dropdown panel (0.60x–1.50x).", mCfg.refitHudScale, 1.00f, 0.60f, 1.50f, 0.01f, "x"));
    b.node(makeSliderInt("refit_hud_opacity", "hud", "Attachment Menu Opacity", "Transparency of the Refit attachment menu (20%–100%).",
        static_cast<int>(std::round(mCfg.refitHudOpacity * 100.0f)), 100, 20, 100, 5, "%"));
    b.node(makeSliderFloat("refit_hud_x", "hud", "Attachment Menu X Position", "Free horizontal placement (0.00 = left, 1.00 = right). Drag freely in HUD Editor with zero snapping.",
        mCfg.refitHudX >= 0.0f ? mCfg.refitHudX : 0.98f, 0.98f, 0.00f, 1.00f, 0.001f, ""));
    b.node(makeSliderFloat("refit_hud_y", "hud", "Attachment Menu Y Position", "Free vertical placement (0.00 = top, 1.00 = bottom). Drag freely in HUD Editor with zero snapping.",
        mCfg.refitHudY >= 0.0f ? mCfg.refitHudY : 0.03f, 0.03f, 0.00f, 1.00f, 0.001f, ""));
    b.node(makeButton("reset_hud_layout", "hud", "Reset HUD & Button Layout", "Restore default positions, sizes (1.0x) and opacity (100%) for Ammo Reserve, Attachment Menu, and Touch Buttons."));
    b.node(makeToggle("custom_icons", "hud", "Custom Gun Slot Icons", "Replace hotbar/inventory icons with high-res gunpack slot artwork.", mCustomIcons, true));
    b.node(makeChoice("crosshair_type", "hud", "Hipfire Crosshair Style", "Select authentic upstream TaCZ hipfire reticle texture (textures/crosshair/normal/*.png).",
        mCfg.crosshairType, "cross_1",
        {{"cross_1", "Cross 1 (Default)"}, {"cross_2", "Cross 2"}, {"cross_3", "Cross 3"}, {"cross_4", "Cross 4"},
         {"cross_5", "Cross 5"}, {"cross_6", "Cross 6"}, {"dot_1", "Center Dot"},
         {"circle_1", "Circle 1"}, {"circle_2", "Circle 2"}, {"circle_3", "Circle 3"},
         {"square_1", "Square 1"}, {"square_2", "Square 2"}, {"square_3", "Square 3"},
         {"square_4", "Square 4"}, {"square_5", "Square 5"}, {"square_6", "Square 6"},
         {"line_1", "Line 1"}, {"line_2", "Line 2"}, {"line_3", "Line 3"},
         {"trident_1", "Trident 1"}, {"trident_2", "Trident 2"}, {"empty", "Hidden"}}));
    b.node(makeToggle("hit_marker_enable", "hud", "Vanilla TaCZ Crosshair HitMarker", "Flash the animated upstream hit_marker.png around your reticle (white on hit, red on headshot, expanding on kill).", mCfg.hitMarkerEnable, true));
    b.node(makeToggle("kill_amount_enable", "hud", "Vanilla TaCZ Killfeed Counter", "Display authentic upstream '☠ x 01' kill streak counter above hotbar with gold-to-crimson HSV progression.", mCfg.killAmountEnable, true));
    b.node(makeSliderFloat("kill_amount_duration", "hud", "Killfeed Streak Duration", "Seconds the '☠ x 01' kill counter stays visible before fading out (upstream killAmountDurationSecond).", mCfg.killAmountDurationSec, 3.0f, 0.5f, 15.0f, 0.5f, "s"));
    b.node(makeSliderInt("damage_counter_reset", "hud", "Target Damage Reset Time", "Seconds before a shooting Target's cumulative damage counter resets.", mCfg.damageCounterResetSec, 5, 1, 30, 1, "s"));

    // Audio
    b.node(makeToggle("audio_enabled", "audio", "Gun Audio (.ogg)", "Play low-latency polyphonic Ogg Vorbis weapon SFX via Android AAudio.", mAudioEnabled, true));
    b.node(makeSliderFloat("master_volume", "audio", "Master Gun Volume", "Overall weapon, reload, and attachment sound volume.", mCfg.masterVolume, 1.00f, 0.00f, 1.50f, 0.05f, "x"));
    b.node(makeSliderInt("sound_alert_dist", "audio", "Gunshot Hearing Radius", "Distance (blocks) gunshots can be heard / processed (upstream gunSoundDistance).", mCfg.soundAlertDistance, 64, 0, 128, 8, "m"));
    b.node(makeSliderInt("target_sound_dist", "audio", "Target Hit Ring Distance", "Max distance (blocks) to hear metallic shooting target ring.", mCfg.targetSoundDistance, 128, 16, 256, 16, "m"));

    // Gameplay & Ballistics
    b.node(makeToggle("server_ballistics", "gameplay", "Authoritative Server Ballistics", "Simulate real projectile damage, pierce, drop, and explosions in-world.", mServerBallistics, true));
    b.node(makeToggle("survival_att_lock", "gameplay", "Survival Attachment Locking", "In Survival, only allow equipping attachments owned in your inventory (consumes/returns items). Creative is always unlocked.", mCfg.survivalAttLock, true));
    b.node(makeToggle("creative_consume_ammo", "gameplay", "Creative Consumes Ammo", "Require & consume ammo items even while in Creative mode (upstream creativePlayerConsumeAmmo).", mCfg.creativeConsumeAmmo, false));
    b.node(makeSliderFloat("damage_mult", "gameplay", "Base Damage Multiplier", "Global firearm damage multiplier (upstream damageBaseMultiplier).", mCfg.damageBaseMult, 1.00f, 0.20f, 5.00f, 0.10f, "x"));
    b.node(makeSliderFloat("headshot_mult", "gameplay", "Headshot Multiplier", "Global headshot damage scale (upstream headShotBaseMultiplier).", mCfg.headshotBaseMult, 1.00f, 0.50f, 4.00f, 0.10f, "x"));
    b.node(makeSliderFloat("armor_ignore_mult", "gameplay", "Armor Ignore Multiplier", "Scale armor-piercing penetration ratio (upstream armorIgnoreBaseMultiplier).", mCfg.armorIgnoreBaseMult, 1.00f, 0.00f, 2.00f, 0.10f, "x"));
    b.node(makeSliderFloat("bullet_speed_mult", "gameplay", "Bullet Speed Multiplier", "Global projectile muzzle velocity scale (upstream globalBulletSpeedModifier).", mCfg.bulletSpeedMult, 1.00f, 0.25f, 3.00f, 0.05f, "x"));
    b.node(makeToggle("airborne_inaccuracy", "gameplay", "Airborne Hipfire Spread", "Enforce hipfire inaccuracy while jumping or falling (upstream useHipFireInaccuracyWhileAirborne).", mCfg.airborneInaccuracy, true));
    b.node(makeToggle("destroy_glass", "gameplay", "Bullets Break Glass", "Allow projectiles to shatter glass blocks & panes.", mCfg.destroyGlass, true));
    b.node(makeToggle("explosive_breaks_blocks", "gameplay", "Explosives Break Blocks", "Allow RPG/grenade explosive ammo to destroy terrain blocks.", mCfg.explosiveBreaksBlocks, false));
    b.node(makeToggle("ignite_block", "gameplay", "Explosive/Incendiary Ignites Blocks", "Allow fire-tagged explosive rounds to ignite struck blocks.", mCfg.igniteBlock, true));
    b.node(makeToggle("ignite_entity", "gameplay", "Incendiary Ignites Entities", "Allow incendiary rounds to ignite hit mobs.", mCfg.igniteEntity, true));

    // Tools & Packs
    b.node(makeToggle("creative_tabs_enabled", "tools", "Built-in TaCZ Creative Tabs (9 Tabs)", "Integrated LeviCreativeTabs 1.0.3 engine (single .levipack — no separate mod required!). Organizes Assault Rifles, Snipers, Pistols, SMG, LMG, Misc, Attachments, Bullets & Other.", mCreativeTabsEnabled, true));
    b.node(makeButton("open_wb_gun", "tools", "Open Gun Smith Table UI", "Quick-open the 70-gun crafting menu (or tap a placed Gun Smith Table block in-world)."));
    b.node(makeButton("open_wb_ammo", "tools", "Open Ammo Workbench UI", "Quick-open the 25-ammo crafting menu (or tap a placed Ammo Workbench block in-world)."));
    b.node(makeButton("open_wb_att", "tools", "Open Attachment Workbench UI", "Quick-open the 104-attachment crafting menu (or tap a placed Attachment Workbench block in-world)."));
    b.node(makeButton("scope_zoom", "tools", "Cycle Scope Zoom", "Switch magnification level on mounted multi-zoom optics."));
    b.node(makeButton("unload_ammo", "tools", "Unload Magazine & Chamber", "Empty loaded rounds back into your Survival inventory (upstream UnloadAmmo.h — also available inside Refit)."));
    b.node(makeButton("refit_slot", "tools", "Refit: Next Attachment Slot", "Switch focused attachment slot while Refit view is open."));
    b.node(makeButton("refit_next", "tools", "Refit: Next Attachment", "Equip next compatible (and owned in Survival) attachment."));
    b.node(makeButton("refit_prev", "tools", "Refit: Previous Attachment", "Equip previous compatible attachment."));
    b.node(makeButton("refit_clear", "tools", "Refit: Remove Attachment", "Uninstall active attachment (returns item in Survival)."));
    b.node(makeButton("reload_packs", "tools", "Reload Gun Packs", "Re-scan and reload all bundled & external TaCZ gunpacks."));
    b.node(makeButton("reset_loadouts", "tools", "Reset Saved Gun Loadouts", "Clear saved per-gun attachment presets (Creative helper)."));
    b.node(makeButton("reset_all_settings", "tools", "Reset Everything (Factory Default)", "Restore ALL TaCZ settings, toggles, sliders, HUD & touch button positions, and saved gun loadouts back to brand-new defaults."));
    b.node(makeInfo("about_m16", "tools", "TaCZ Bedrock Android v1.2.0-beta.1 (M16)",
        "MC 1.26.66.01_RC0 arm64-v8a | Single all-in-one .levipack (LeviCreativeTabs 1.0.3 merged) | Auto-hide touch buttons empty-handed | LeviLauncher HUD Editor touch pass-through + live 10-element preview | Debounced HUD drag | UTF-8 safe & lazy-loaded Workbench UI | Upstream GunPropertyDiagrams (STATS in Refit) & custom LaserColor HSV beams | KillAmount, HitMarker, 3D tracers, 22 crosshairs & Unload."));

    (void)pl::modmenu::setConfigSchemaJson(kModuleId, b.toJson());
}

void TouchControls::registerAll(
    const std::string& modId,
    GunRuntime& runtime,
    Callbacks callbacks
) {
    if (mModuleRegistered) return;
    mModId = modId;
    loadConfigFromDisk();

    auto notify = [cb = callbacks.onDirty]() {
        if (cb) cb();
    };
    auto applyAll = [this, &runtime, callbacks]() {
        mCfg.holdToAim = !mAimToggle;
        mCfg.showButtons = mEnabled && mButtonsEnabled;
        runtime.setAimToggleMode(mAimToggle);
        runtime.setHudVisible(mEnabled && mHudEnabled);
        runtime.setHoldOnlyHud(mHoldOnlyHud);
        runtime.setAdsFovZoomEnabled(mEnabled && mAdsFovZoom);
        runtime.setCameraRecoilEnabled(mEnabled && mCameraRecoil);
        runtime.setAdsLowSensEnabled(mEnabled && mAdsLowSens);
        runtime.setServerBallisticsEnabled(mEnabled && mServerBallistics);
        runtime.setConfig(mCfg);
        if (callbacks.onCustomIconsChanged) callbacks.onCustomIconsChanged(mEnabled && mCustomIcons);
        if (callbacks.onRender3DChanged) callbacks.onRender3DChanged(mEnabled && mRender3D);
        if (callbacks.onArmsChanged) callbacks.onArmsChanged(mEnabled && mRenderArms);
        if (callbacks.onSyncArmSkinChanged) callbacks.onSyncArmSkinChanged(mEnabled && mSyncArmSkin);
        if (callbacks.onDynamicLightingChanged) callbacks.onDynamicLightingChanged(mEnabled && mDynamicLighting);
        if (callbacks.onScopeThermalChanged) callbacks.onScopeThermalChanged(mEnabled && mScopeThermal);
        if (callbacks.onThermalModeChanged) callbacks.onThermalModeChanged(mThermalModeOverride);
        if (callbacks.onExpScopeLensChanged) callbacks.onExpScopeLensChanged(mEnabled && mExpScopeLens);
        if (callbacks.onShellsChanged) callbacks.onShellsChanged(mEnabled && mShellEjection);
        if (callbacks.onTurnInertiaChanged) callbacks.onTurnInertiaChanged(mEnabled && mTurnInertia);
        if (callbacks.onLaserChanged) callbacks.onLaserChanged(mEnabled && mLaserBeam);
        if (callbacks.onLaserColorChanged) {
            callbacks.onLaserColorChanged(resolveLaserColorOverrideRgb(mCfg.laserColorPreset, mCfg.laserHue));
        }
        if (callbacks.onAudioChanged) callbacks.onAudioChanged(mEnabled && mAudioEnabled);
        if (callbacks.onAudioVolumeChanged) callbacks.onAudioVolumeChanged(mCfg.masterVolume);
        if (callbacks.onCreativeTabsChanged) callbacks.onCreativeTabsChanged(mEnabled && mCreativeTabsEnabled);
    };

    mRuntime = &runtime;
    mNotify = notify;

    (void)pl::modmenu::ModuleBuilder(kModuleId, "TaCZ Bedrock")
        .modId(mModId)
        .description("Native TaCZ-Bedrock 1.2.0-beta.1 (M16 stability candidate): default-on Fire Drag Aim, official vanilla material icons, memory budgets, GLES state isolation, persistent diagnostics; single all-in-one .levipack w/ merged LeviCreativeTabs 1.0.3 (9 tabs), 70 guns, 25 ammos, 128 attachments, auto-hide buttons empty-handed, HUD Editor drag w/ touch pass-through, UTF-8 safe lazy-loaded workbenches, Refit GunPropertyDiagrams & custom LaserColor beams.")
        .defaultEnabled(true)
        // Touch Controls
        .config("show_buttons", "Show Touch Buttons", pl::modmenu::ConfigType::Toggle, boolStr(mButtonsEnabled))
        .config("fire_drag_look", "Fire Button: Drag to Aim", pl::modmenu::ConfigType::Toggle, boolStr(mCfg.fireDragLook))
        .config("fire_drag_sensitivity", "Fire Drag Sensitivity", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.fireDragSensitivity), "0.25", "2.00")
        .config("auto_hide_buttons", "Auto-Hide Buttons (Empty Hand)", pl::modmenu::ConfigType::Toggle, boolStr(mCfg.autoHideButtons))
        .config("button_opacity", "Touch Buttons Opacity", pl::modmenu::ConfigType::SliderInt, std::to_string(static_cast<int>(std::round(mCfg.buttonOpacity * 100.0f))), "15", "100")
        .config("button_scale", "Touch Buttons Scale", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.buttonScale), "0.60", "1.60")
        .config("aim_toggle", "Tap-to-Aim (Toggle ADS)", pl::modmenu::ConfigType::Toggle, boolStr(mAimToggle))
        .config("auto_reload", "Auto-Reload When Empty", pl::modmenu::ConfigType::Toggle, boolStr(mCfg.autoReload))
        .config("enable_crawl", "Enable Prone Crawl", pl::modmenu::ConfigType::Toggle, boolStr(mCfg.enableCrawl))
        .config("ads_low_sens", "ADS Lower Sensitivity", pl::modmenu::ConfigType::Toggle, boolStr(mAdsLowSens))
        .config("zoom_sens_mult", "Zoom Sensitivity Multiplier", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.zoomSensitivityMult), "0.10", "1.50")
        // 3D Render & Optics
        .config("render_3d", "3D First-Person Gun", pl::modmenu::ConfigType::Toggle, boolStr(mRender3D))
        .config("render_arms", "1P Player Arms", pl::modmenu::ConfigType::Toggle, boolStr(mRenderArms))
        .config("sync_arm_skin", "Sync 1P Arm Skin", pl::modmenu::ConfigType::Toggle, boolStr(mSyncArmSkin))
        .config("dynamic_lighting", "Dynamic Darkness Lighting", pl::modmenu::ConfigType::Toggle, boolStr(mDynamicLighting))
        .config("enable_scope_thermal", "Thermal & NVG Scopes", pl::modmenu::ConfigType::Toggle, boolStr(mScopeThermal))
        .config("thermal_mode", "Scope Vision Override", pl::modmenu::ConfigType::Text, thermalIntToChoice(mThermalModeOverride))
        .config("enable_exp_scope_lens", "Optical Scope Lens FX", pl::modmenu::ConfigType::Toggle, boolStr(mExpScopeLens))
        .config("shell_ejection", "3D Brass Shell Ejection", pl::modmenu::ConfigType::Toggle, boolStr(mShellEjection))
        .config("turn_inertia", "Camera Turn Weapon Sway", pl::modmenu::ConfigType::Toggle, boolStr(mTurnInertia))
        .config("laser_beam", "3D Tactical Laser Beams", pl::modmenu::ConfigType::Toggle, boolStr(mLaserBeam))
        .config("laser_color", "Laser Beam Color", pl::modmenu::ConfigType::Text, mCfg.laserColorPreset)
        .config("laser_hue", "Custom Laser Hue (HSV)", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.laserHue), "0.00", "1.00")
        .config("fp_bullet_tracer", "1P Bullet Tracers", pl::modmenu::ConfigType::Toggle, boolStr(mCfg.fpBulletTracer))
        .config("ads_fov_zoom", "ADS World FOV Zoom", pl::modmenu::ConfigType::Toggle, boolStr(mAdsFovZoom))
        .config("camera_recoil", "Camera Recoil Kick", pl::modmenu::ConfigType::Toggle, boolStr(mCameraRecoil))
        // HUD, Layout & Crosshair
        .config("show_hud", "Show Weapon HUD", pl::modmenu::ConfigType::Toggle, boolStr(mHudEnabled))
        .config("hold_only", "Auto-Hide HUD (Hold Gun)", pl::modmenu::ConfigType::Toggle, boolStr(mHoldOnlyHud))
        .config("refit_bg_blur", "Refit/Workbench Blur", pl::modmenu::ConfigType::Toggle, boolStr(mCfg.refitBgBlur))
        .config("hud_edit_mode", "Edit HUD Layout", pl::modmenu::ConfigType::Toggle, "false")
        .config("ammo_hud_scale", "Ammo Reserve Size", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.ammoHudScale), "0.50", "1.80")
        .config("ammo_hud_opacity", "Ammo Reserve Opacity", pl::modmenu::ConfigType::SliderInt, std::to_string(static_cast<int>(std::round(mCfg.ammoHudOpacity * 100.0f))), "15", "100")
        .config("ammo_hud_x", "Ammo Reserve X", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.ammoHudX >= 0.0f ? mCfg.ammoHudX : 0.98f), "0.00", "1.00")
        .config("ammo_hud_y", "Ammo Reserve Y", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.ammoHudY >= 0.0f ? mCfg.ammoHudY : 0.97f), "0.00", "1.00")
        .config("refit_hud_scale", "Attachment Menu Size", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.refitHudScale), "0.60", "1.50")
        .config("refit_hud_opacity", "Attachment Menu Opacity", pl::modmenu::ConfigType::SliderInt, std::to_string(static_cast<int>(std::round(mCfg.refitHudOpacity * 100.0f))), "20", "100")
        .config("refit_hud_x", "Attachment Menu X", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.refitHudX >= 0.0f ? mCfg.refitHudX : 0.98f), "0.00", "1.00")
        .config("refit_hud_y", "Attachment Menu Y", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.refitHudY >= 0.0f ? mCfg.refitHudY : 0.03f), "0.00", "1.00")
        // M14: Register all 16 touch button HUD editor keys so LeviLauncher's mod.configs lookup never hits null!
        .config("btn_fire_x", "Fire Button X", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.btnX[0] >= 0.0f ? mCfg.btnX[0] : 0.87f), "0.00", "1.00")
        .config("btn_fire_y", "Fire Button Y", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.btnY[0] >= 0.0f ? mCfg.btnY[0] : 0.56f), "0.00", "1.00")
        .config("btn_aim_x", "ADS Button X", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.btnX[1] >= 0.0f ? mCfg.btnX[1] : 0.74f), "0.00", "1.00")
        .config("btn_aim_y", "ADS Button Y", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.btnY[1] >= 0.0f ? mCfg.btnY[1] : 0.62f), "0.00", "1.00")
        .config("btn_reload_x", "Reload Button X", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.btnX[2] >= 0.0f ? mCfg.btnX[2] : 0.89f), "0.00", "1.00")
        .config("btn_reload_y", "Reload Button Y", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.btnY[2] >= 0.0f ? mCfg.btnY[2] : 0.34f), "0.00", "1.00")
        .config("btn_mode_x", "Mode Button X", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.btnX[3] >= 0.0f ? mCfg.btnX[3] : 0.77f), "0.00", "1.00")
        .config("btn_mode_y", "Mode Button Y", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.btnY[3] >= 0.0f ? mCfg.btnY[3] : 0.38f), "0.00", "1.00")
        .config("btn_inspect_x", "Inspect Button X", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.btnX[4] >= 0.0f ? mCfg.btnX[4] : 0.03f), "0.00", "1.00")
        .config("btn_inspect_y", "Inspect Button Y", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.btnY[4] >= 0.0f ? mCfg.btnY[4] : 0.44f), "0.00", "1.00")
        .config("btn_refit_x", "Refit Button X", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.btnX[5] >= 0.0f ? mCfg.btnX[5] : 0.03f), "0.00", "1.00")
        .config("btn_refit_y", "Refit Button Y", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.btnY[5] >= 0.0f ? mCfg.btnY[5] : 0.26f), "0.00", "1.00")
        .config("btn_melee_x", "Melee Button X", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.btnX[6] >= 0.0f ? mCfg.btnX[6] : 0.63f), "0.00", "1.00")
        .config("btn_melee_y", "Melee Button Y", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.btnY[6] >= 0.0f ? mCfg.btnY[6] : 0.65f), "0.00", "1.00")
        .config("btn_prone_x", "Prone Button X", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.btnX[7] >= 0.0f ? mCfg.btnX[7] : 0.64f), "0.00", "1.00")
        .config("btn_prone_y", "Prone Button Y", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.btnY[7] >= 0.0f ? mCfg.btnY[7] : 0.44f), "0.00", "1.00")
        .config("reset_hud_layout", "Reset HUD Layout", pl::modmenu::ConfigType::Button)
        .config("reset_all_settings", "Reset Everything (Factory Default)", pl::modmenu::ConfigType::Button)
        .config("custom_icons", "Custom Gun Slot Icons", pl::modmenu::ConfigType::Toggle, boolStr(mCustomIcons))
        .config("crosshair_type", "Hipfire Crosshair Style", pl::modmenu::ConfigType::Text, mCfg.crosshairType)
        .config("hit_marker_enable", "Vanilla TaCZ Crosshair HitMarker", pl::modmenu::ConfigType::Toggle, boolStr(mCfg.hitMarkerEnable))
        .config("kill_amount_enable", "Vanilla TaCZ Killfeed Counter", pl::modmenu::ConfigType::Toggle, boolStr(mCfg.killAmountEnable))
        .config("kill_amount_duration", "Killfeed Streak Duration", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.killAmountDurationSec), "0.50", "15.00")
        .config("damage_counter_reset", "Target Damage Reset Time", pl::modmenu::ConfigType::SliderInt, std::to_string(mCfg.damageCounterResetSec), "1", "30")
        // Audio
        .config("audio_enabled", "Gun Audio (.ogg)", pl::modmenu::ConfigType::Toggle, boolStr(mAudioEnabled))
        .config("master_volume", "Master Gun Volume", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.masterVolume), "0.00", "1.50")
        .config("sound_alert_dist", "Gunshot Hearing Radius", pl::modmenu::ConfigType::SliderInt, std::to_string(mCfg.soundAlertDistance), "0", "128")
        .config("target_sound_dist", "Target Hit Ring Distance", pl::modmenu::ConfigType::SliderInt, std::to_string(mCfg.targetSoundDistance), "16", "256")
        // Gameplay & Ballistics
        .config("server_ballistics", "Server Bullets & Damage", pl::modmenu::ConfigType::Toggle, boolStr(mServerBallistics))
        .config("survival_att_lock", "Survival Attachment Locking", pl::modmenu::ConfigType::Toggle, boolStr(mCfg.survivalAttLock))
        .config("creative_consume_ammo", "Creative Consumes Ammo", pl::modmenu::ConfigType::Toggle, boolStr(mCfg.creativeConsumeAmmo))
        .config("damage_mult", "Base Damage Multiplier", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.damageBaseMult), "0.20", "5.00")
        .config("headshot_mult", "Headshot Multiplier", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.headshotBaseMult), "0.50", "4.00")
        .config("armor_ignore_mult", "Armor Ignore Multiplier", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.armorIgnoreBaseMult), "0.00", "2.00")
        .config("bullet_speed_mult", "Bullet Speed Multiplier", pl::modmenu::ConfigType::SliderFloat, fmtFloat(mCfg.bulletSpeedMult), "0.25", "3.00")
        .config("destroy_glass", "Bullets Break Glass", pl::modmenu::ConfigType::Toggle, boolStr(mCfg.destroyGlass))
        .config("explosive_breaks_blocks", "Explosives Break Blocks", pl::modmenu::ConfigType::Toggle, boolStr(mCfg.explosiveBreaksBlocks))
        .config("ignite_block", "Ignite Blocks", pl::modmenu::ConfigType::Toggle, boolStr(mCfg.igniteBlock))
        .config("ignite_entity", "Ignite Entities", pl::modmenu::ConfigType::Toggle, boolStr(mCfg.igniteEntity))
        .config("airborne_inaccuracy", "Airborne Hipfire Spread", pl::modmenu::ConfigType::Toggle, boolStr(mCfg.airborneInaccuracy))
        // Tools & Packs
        .config("creative_tabs_enabled", "Built-in TaCZ Creative Tabs", pl::modmenu::ConfigType::Toggle, boolStr(mCreativeTabsEnabled))
        .config("open_wb_gun", "Open Gun Smith Table", pl::modmenu::ConfigType::Button)
        .config("open_wb_ammo", "Open Ammo Workbench", pl::modmenu::ConfigType::Button)
        .config("open_wb_att", "Open Attachment Workbench", pl::modmenu::ConfigType::Button)
        .config("scope_zoom", "Cycle Scope Zoom", pl::modmenu::ConfigType::Button)
        .config("unload_ammo", "Unload Magazine & Chamber", pl::modmenu::ConfigType::Button)
        .config("refit_slot", "Refit: Next Slot", pl::modmenu::ConfigType::Button)
        .config("refit_next", "Refit: Next Attachment", pl::modmenu::ConfigType::Button)
        .config("refit_prev", "Refit: Prev Attachment", pl::modmenu::ConfigType::Button)
        .config("refit_clear", "Refit: Remove Attachment", pl::modmenu::ConfigType::Button)
        .config("reload_packs", "Reload Gun Packs", pl::modmenu::ConfigType::Button)
        .config("reset_loadouts", "Reset Saved Gun Loadouts", pl::modmenu::ConfigType::Button)
        .onToggle([this, &runtime, notify, applyAll](std::string_view, bool enabled) {
            mEnabled = enabled;
            applyAll();
            if (mEnabled && mButtonsEnabled) {
                registerButtons(runtime, notify);
            } else {
                unregisterButtons();
            }
            {
                std::lock_guard lock(mCtxMutex);
                if (mEnabled && mButtonsEnabled && mWantRefitButtons) registerRefitButtons();
                else unregisterRefitButtons();
                if (mEnabled && mButtonsEnabled && mWantZoomButton) registerZoomButton();
                else unregisterZoomButton();
            }
            notify();
        })
        .onConfigChanged([this, &runtime, notify, callbacks, applyAll](
            std::string_view, std::string_view key, std::string_view value
        ) {
            try {
            bool persist = true;
            bool isHudPosDrag = false;
            bool syncCfg = false;
            bool callDragFreeze = false;
            bool callDragReset = false;
            bool updateLaserColor = false;
            int laserRgb = -1;
            AndroidTaczConfig cfgCopy{};
            {
            std::lock_guard cfgLock(mCfgMutex);
            if (key == "render_3d") {
                mRender3D = parseBool(value);
                if (callbacks.onRender3DChanged) callbacks.onRender3DChanged(mEnabled && mRender3D);
            } else if (key == "render_arms") {
                mRenderArms = parseBool(value);
                if (callbacks.onArmsChanged) callbacks.onArmsChanged(mEnabled && mRenderArms);
            } else if (key == "sync_arm_skin") {
                mSyncArmSkin = parseBool(value);
                if (callbacks.onSyncArmSkinChanged) callbacks.onSyncArmSkinChanged(mEnabled && mSyncArmSkin);
            } else if (key == "dynamic_lighting") {
                mDynamicLighting = parseBool(value);
                if (callbacks.onDynamicLightingChanged) callbacks.onDynamicLightingChanged(mEnabled && mDynamicLighting);
            } else if (key == "enable_scope_thermal") {
                mScopeThermal = parseBool(value);
                if (callbacks.onScopeThermalChanged) callbacks.onScopeThermalChanged(mEnabled && mScopeThermal);
            } else if (key == "thermal_mode") {
                mThermalModeOverride = thermalChoiceToInt(value);
                if (callbacks.onThermalModeChanged) callbacks.onThermalModeChanged(mThermalModeOverride);
            } else if (key == "enable_exp_scope_lens") {
                mExpScopeLens = parseBool(value);
                if (callbacks.onExpScopeLensChanged) callbacks.onExpScopeLensChanged(mEnabled && mExpScopeLens);
            } else if (key == "shell_ejection") {
                mShellEjection = parseBool(value);
                if (callbacks.onShellsChanged) callbacks.onShellsChanged(mEnabled && mShellEjection);
            } else if (key == "turn_inertia") {
                mTurnInertia = parseBool(value);
                if (callbacks.onTurnInertiaChanged) callbacks.onTurnInertiaChanged(mEnabled && mTurnInertia);
            } else if (key == "laser_beam") {
                mLaserBeam = parseBool(value);
                if (callbacks.onLaserChanged) callbacks.onLaserChanged(mEnabled && mLaserBeam);
            } else if (key == "laser_color") {
                mCfg.laserColorPreset = sanitizeLaserPreset(value);
                laserRgb = resolveLaserColorOverrideRgb(mCfg.laserColorPreset, mCfg.laserHue);
                updateLaserColor = true;
                syncCfg = true;
            } else if (key == "laser_hue") {
                mCfg.laserHue = parseFloat(value, mCfg.laserHue, 0.0f, 1.0f);
                laserRgb = resolveLaserColorOverrideRgb(mCfg.laserColorPreset, mCfg.laserHue);
                updateLaserColor = true;
                syncCfg = true;
            } else if (key == "audio_enabled") {
                mAudioEnabled = parseBool(value);
                if (callbacks.onAudioChanged) callbacks.onAudioChanged(mEnabled && mAudioEnabled);
            } else if (key == "master_volume") {
                mCfg.masterVolume = parseFloat(value, mCfg.masterVolume, 0.0f, 1.5f);
                if (callbacks.onAudioVolumeChanged) callbacks.onAudioVolumeChanged(mCfg.masterVolume);
                syncCfg = true;
            } else if (key == "ads_fov_zoom") {
                mAdsFovZoom = parseBool(value);
                runtime.setAdsFovZoomEnabled(mEnabled && mAdsFovZoom);
            } else if (key == "camera_recoil") {
                mCameraRecoil = parseBool(value);
                runtime.setCameraRecoilEnabled(mEnabled && mCameraRecoil);
            } else if (key == "ads_low_sens") {
                mAdsLowSens = parseBool(value);
                runtime.setAdsLowSensEnabled(mEnabled && mAdsLowSens);
            } else if (key == "zoom_sens_mult") {
                mCfg.zoomSensitivityMult = parseFloat(value, mCfg.zoomSensitivityMult, 0.10f, 1.50f);
                syncCfg = true;
            } else if (key == "server_ballistics") {
                mServerBallistics = parseBool(value);
                runtime.setServerBallisticsEnabled(mEnabled && mServerBallistics);
            } else if (key == "show_hud") {
                mHudEnabled = parseBool(value);
                runtime.setHudVisible(mEnabled && mHudEnabled);
            } else if (key == "hold_only") {
                mHoldOnlyHud = parseBool(value);
                runtime.setHoldOnlyHud(mHoldOnlyHud);
            } else if (key == "custom_icons") {
                mCustomIcons = parseBool(value);
                if (callbacks.onCustomIconsChanged) callbacks.onCustomIconsChanged(mEnabled && mCustomIcons);
            } else if (key == "show_buttons") {
                mButtonsEnabled = parseBool(value);
                mCfg.showButtons = mEnabled && mButtonsEnabled;
                syncCfg = true;
                {
                    std::lock_guard lock(mCtxMutex);
                    if (mEnabled && mButtonsEnabled && mWantRefitButtons) registerRefitButtons();
                    else unregisterRefitButtons();
                    if (mEnabled && mButtonsEnabled && mWantZoomButton) registerZoomButton();
                    else unregisterZoomButton();
                }
            } else if (key == "aim_toggle") {
                mAimToggle = parseBool(value);
                mCfg.holdToAim = !mAimToggle;
                runtime.setAimToggleMode(mAimToggle);
                syncCfg = true;
            } else if (key == "fire_drag_look") {
                mCfg.fireDragLook = parseBool(value); syncCfg = true;
            } else if (key == "fire_drag_sensitivity") {
                mCfg.fireDragSensitivity = parseFloat(value, mCfg.fireDragSensitivity, 0.25f, 2.0f); syncCfg = true;
            } else if (key == "auto_hide_buttons") {
                mCfg.autoHideButtons = parseBool(value); syncCfg = true;
            } else if (key == "auto_reload") {
                mCfg.autoReload = parseBool(value); syncCfg = true;
            } else if (key == "enable_crawl") {
                mCfg.enableCrawl = parseBool(value); syncCfg = true;
            } else if (key == "crosshair_type") {
                mCfg.crosshairType = std::string(value); syncCfg = true;
            } else if (key == "fp_bullet_tracer") {
                mCfg.fpBulletTracer = parseBool(value); syncCfg = true;
            } else if (key == "hit_marker_enable") {
                mCfg.hitMarkerEnable = parseBool(value); syncCfg = true;
            } else if (key == "kill_amount_enable") {
                mCfg.killAmountEnable = parseBool(value); syncCfg = true;
            } else if (key == "kill_amount_duration") {
                mCfg.killAmountDurationSec = parseFloat(value, mCfg.killAmountDurationSec, 0.5f, 15.0f); syncCfg = true;
            } else if (key == "damage_counter_reset") {
                mCfg.damageCounterResetSec = parseInt(value, mCfg.damageCounterResetSec, 1, 30); syncCfg = true;
            } else if (key == "sound_alert_dist") {
                mCfg.soundAlertDistance = parseInt(value, mCfg.soundAlertDistance, 0, 128); syncCfg = true;
            } else if (key == "target_sound_dist") {
                mCfg.targetSoundDistance = parseInt(value, mCfg.targetSoundDistance, 16, 256); syncCfg = true;
            } else if (key == "survival_att_lock") {
                mCfg.survivalAttLock = parseBool(value); syncCfg = true;
            } else if (key == "creative_consume_ammo") {
                mCfg.creativeConsumeAmmo = parseBool(value); syncCfg = true;
            } else if (key == "airborne_inaccuracy") {
                mCfg.airborneInaccuracy = parseBool(value); syncCfg = true;
            } else if (key == "destroy_glass") {
                mCfg.destroyGlass = parseBool(value); syncCfg = true;
            } else if (key == "explosive_breaks_blocks") {
                mCfg.explosiveBreaksBlocks = parseBool(value); syncCfg = true;
            } else if (key == "ignite_block") {
                mCfg.igniteBlock = parseBool(value); syncCfg = true;
            } else if (key == "ignite_entity") {
                mCfg.igniteEntity = parseBool(value); syncCfg = true;
            } else if (key == "damage_mult") {
                mCfg.damageBaseMult = parseFloat(value, mCfg.damageBaseMult, 0.20f, 5.00f); syncCfg = true;
            } else if (key == "headshot_mult") {
                mCfg.headshotBaseMult = parseFloat(value, mCfg.headshotBaseMult, 0.50f, 4.00f); syncCfg = true;
            } else if (key == "armor_ignore_mult") {
                mCfg.armorIgnoreBaseMult = parseFloat(value, mCfg.armorIgnoreBaseMult, 0.00f, 2.00f); syncCfg = true;
            } else if (key == "bullet_speed_mult") {
                mCfg.bulletSpeedMult = parseFloat(value, mCfg.bulletSpeedMult, 0.25f, 3.00f); syncCfg = true;
            } else if (key == "refit_slot") {
                runtime.cycleRefitSlot(); persist = false;
            } else if (key == "refit_next") {
                runtime.stepRefitAttachment(1); persist = false;
            } else if (key == "refit_prev") {
                runtime.stepRefitAttachment(-1); persist = false;
            } else if (key == "button_opacity") {
                const float raw = parseFloat(value, mCfg.buttonOpacity * 100.0f, 0.15f, 100.0f);
                mCfg.buttonOpacity = std::clamp(raw > 1.5f ? raw * 0.01f : raw, 0.15f, 1.00f);
                syncCfg = true;
                rebuildButtons();
            } else if (key == "button_scale") {
                mCfg.buttonScale = parseFloat(value, mCfg.buttonScale, 0.60f, 1.60f);
                syncCfg = true;
                rebuildButtons();
            } else if (key == "hud_edit_mode") {
                mCfg.hudEditMode = parseBool(value);
                syncCfg = true;
                persist = false;
                pushConfigSchema();
            } else if (key == "refit_bg_blur") {
                mCfg.refitBgBlur = parseBool(value);
                syncCfg = true;
            } else if (key == "ammo_hud_scale") {
                mCfg.ammoHudScale = parseFloat(value, mCfg.ammoHudScale, 0.50f, 1.80f);
                syncCfg = true;
            } else if (key == "ammo_hud_opacity") {
                const float raw = parseFloat(value, mCfg.ammoHudOpacity * 100.0f, 0.15f, 100.0f);
                mCfg.ammoHudOpacity = std::clamp(raw > 1.5f ? raw * 0.01f : raw, 0.15f, 1.00f);
                syncCfg = true;
            } else if (key == "ammo_hud_x") {
                const auto surf = pl::modmenu::getHudSurfaceSize();
                float bw = 0.0f, bh = 0.0f;
                HudOverlay::computeSharedBoxSize("ammo_hud", surf.width, surf.height, mCfg, bw, bh);
                const float raw = parseFloat(value, mCfg.ammoHudX, 0.0f, 16384.0f);
                const float maxX = std::max(1.0f, surf.width - bw);
                mCfg.ammoHudX = (raw > 1.5f && surf.width > 64.0f) ? std::clamp(raw / maxX, 0.0f, 1.0f) : std::clamp(raw, 0.0f, 1.0f);
                syncCfg = true;
                isHudPosDrag = true;
                callDragFreeze = true;
            } else if (key == "ammo_hud_y") {
                const auto surf = pl::modmenu::getHudSurfaceSize();
                float bw = 0.0f, bh = 0.0f;
                HudOverlay::computeSharedBoxSize("ammo_hud", surf.width, surf.height, mCfg, bw, bh);
                const float raw = parseFloat(value, mCfg.ammoHudY, 0.0f, 16384.0f);
                const float maxY = std::max(1.0f, surf.height - bh);
                mCfg.ammoHudY = (raw > 1.5f && surf.height > 64.0f) ? std::clamp(raw / maxY, 0.0f, 1.0f) : std::clamp(raw, 0.0f, 1.0f);
                syncCfg = true;
                isHudPosDrag = true;
                callDragFreeze = true;
            } else if (key == "refit_hud_scale") {
                mCfg.refitHudScale = parseFloat(value, mCfg.refitHudScale, 0.60f, 1.50f);
                syncCfg = true;
            } else if (key == "refit_hud_opacity") {
                const float raw = parseFloat(value, mCfg.refitHudOpacity * 100.0f, 0.20f, 100.0f);
                mCfg.refitHudOpacity = std::clamp(raw > 1.5f ? raw * 0.01f : raw, 0.20f, 1.00f);
                syncCfg = true;
            } else if (key == "refit_hud_x") {
                const auto surf = pl::modmenu::getHudSurfaceSize();
                float bw = 0.0f, bh = 0.0f;
                HudOverlay::computeSharedBoxSize("refit_hud", surf.width, surf.height, mCfg, bw, bh);
                const float raw = parseFloat(value, mCfg.refitHudX, 0.0f, 16384.0f);
                const float maxX = std::max(1.0f, surf.width - bw);
                mCfg.refitHudX = (raw > 1.5f && surf.width > 64.0f) ? std::clamp(raw / maxX, 0.0f, 1.0f) : std::clamp(raw, 0.0f, 1.0f);
                syncCfg = true;
                isHudPosDrag = true;
                callDragFreeze = true;
            } else if (key == "refit_hud_y") {
                const auto surf = pl::modmenu::getHudSurfaceSize();
                float bw = 0.0f, bh = 0.0f;
                HudOverlay::computeSharedBoxSize("refit_hud", surf.width, surf.height, mCfg, bw, bh);
                const float raw = parseFloat(value, mCfg.refitHudY, 0.0f, 16384.0f);
                const float maxY = std::max(1.0f, surf.height - bh);
                mCfg.refitHudY = (raw > 1.5f && surf.height > 64.0f) ? std::clamp(raw / maxY, 0.0f, 1.0f) : std::clamp(raw, 0.0f, 1.0f);
                syncCfg = true;
                isHudPosDrag = true;
                callDragFreeze = true;
            } else if (key == "reset_hud_layout") {
                mCfg.ammoHudX = -1.0f;
                mCfg.ammoHudY = -1.0f;
                mCfg.ammoHudScale = 1.0f;
                mCfg.ammoHudOpacity = 1.0f;
                mCfg.refitHudX = -1.0f;
                mCfg.refitHudY = -1.0f;
                mCfg.refitHudScale = 1.0f;
                mCfg.refitHudOpacity = 1.0f;
                mCfg.buttonOpacity = 1.0f;
                mCfg.buttonScale = 1.0f;
                mCfg.btnX.fill(-1.0f);
                mCfg.btnY.fill(-1.0f);
                syncCfg = true;
                callDragReset = true;
            } else if (key == "reset_all_settings") {
                // M13: Full factory reset of every setting, toggle, slider, HUD & button layout, and gun loadout!
                mEnabled = true;
                mButtonsEnabled = true;
                mButtonsSuppressed = false;
                mHudEnabled = true;
                mHoldOnlyHud = true;
                mCustomIcons = true;
                mRender3D = true;
                mRenderArms = true;
                mSyncArmSkin = true;
                mDynamicLighting = true;
                mScopeThermal = true;
                mThermalModeOverride = 0;
                mExpScopeLens = true;
                mShellEjection = true;
                mTurnInertia = true;
                mLaserBeam = true;
                mAudioEnabled = true;
                mAdsFovZoom = true;
                mCameraRecoil = true;
                mAdsLowSens = true;
                mServerBallistics = true;
                mAimToggle = true;
                mCreativeTabsEnabled = true;
                mCfg = AndroidTaczConfig{};
                mCfg.showButtons = true;
                applyAll();
                runtime.queueServerConfigSync();
                if (callbacks.onResetLoadouts) callbacks.onResetLoadouts();
                syncCfg = false; // already applied inside applyAll()
                persist = true;  // rewrites tacz_config.json & re-pushes full V2 ModMenu schema!
                callDragReset = true;
            } else if (key == "creative_tabs_enabled") {
                mCreativeTabsEnabled = parseBool(value);
                if (callbacks.onCreativeTabsChanged) callbacks.onCreativeTabsChanged(mEnabled && mCreativeTabsEnabled);
            } else if (key == "open_wb_gun") {
                runtime.triggerOpenWorkbench("gun"); pl::modmenu::requestCloseMenu(); persist = false;
            } else if (key == "open_wb_ammo") {
                runtime.triggerOpenWorkbench("ammo"); pl::modmenu::requestCloseMenu(); persist = false;
            } else if (key == "open_wb_att") {
                runtime.triggerOpenWorkbench("attachment"); pl::modmenu::requestCloseMenu(); persist = false;
            } else if (key == "refit_clear") {
                runtime.clearRefitAttachment(); persist = false;
            } else if (key == "scope_zoom") {
                runtime.cycleScopeZoom(); persist = false;
            } else if (key == "unload_ammo") {
                runtime.triggerUnload(); persist = false;
            } else if (key == "next_gun") {
                runtime.cycleGun(1); persist = false;
            } else if (key == "prev_gun") {
                runtime.cycleGun(-1); persist = false;
            } else if (key == "reload_packs") {
                if (callbacks.onReloadPacks) callbacks.onReloadPacks();
                persist = false;
            } else if (key == "reset_loadouts") {
                if (callbacks.onResetLoadouts) callbacks.onResetLoadouts();
                persist = false;
            } else {
                // M13: Native touch button positions from LeviLauncher HUD Editor (exact 1:1 over sw-bw, sh-bh!)
                static constexpr const char* kBtnKeys[8] = {
                    "btn_fire", "btn_aim", "btn_reload", "btn_mode",
                    "btn_inspect", "btn_refit", "btn_melee", "btn_prone"
                };
                bool matchedBtn = false;
                for (int i = 0; i < 8; ++i) {
                    const std::string kx = std::string(kBtnKeys[i]) + "_x";
                    const std::string ky = std::string(kBtnKeys[i]) + "_y";
                    if (key == kx || key == ky) {
                        const auto surf = pl::modmenu::getHudSurfaceSize();
                        float bw = 0.0f, bh = 0.0f;
                        HudOverlay::computeSharedBoxSize(kBtnKeys[i], surf.width, surf.height, mCfg, bw, bh);
                        const bool isX = (key == kx);
                        float& slot = isX ? mCfg.btnX[static_cast<size_t>(i)] : mCfg.btnY[static_cast<size_t>(i)];
                        const float raw = parseFloat(value, slot, 0.0f, 16384.0f);
                        const float span = isX ? std::max(1.0f, surf.width - bw) : std::max(1.0f, surf.height - bh);
                        const float dim = isX ? surf.width : surf.height;
                        slot = (raw > 1.5f && dim > 64.0f) ? std::clamp(raw / span, 0.0f, 1.0f) : std::clamp(raw, 0.0f, 1.0f);
                        syncCfg = true;
                        isHudPosDrag = true;
                        callDragFreeze = true;
                        matchedBtn = true;
                        break;
                    }
                }
                if (!matchedBtn) persist = false;
            }
            if (syncCfg) cfgCopy = mCfg;
            } // release mCfgMutex before invoking runtime/JNI/file I/O callbacks

            if (callDragFreeze && callbacks.onHudEditorDrag) callbacks.onHudEditorDrag();
            if (callDragReset && callbacks.onHudEditorReset) callbacks.onHudEditorReset();
            if (updateLaserColor && callbacks.onLaserColorChanged) callbacks.onLaserColorChanged(laserRgb);
            if (syncCfg) runtime.setConfig(cfgCopy);
            if (persist) {
                if (isHudPosDrag) {
                    // M14/M15 CRASH FIX: During live HUD Editor drags (which fire on Android UI thread
                    // every frame), NEVER block on disk I/O, call pushConfigSchema(), or flood extra
                    // mutex locks/network packets. Debounce disk save safely on the game render thread.
                    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count();
                    mSaveNotBeforeMs.store(nowMs + 400, std::memory_order_relaxed);
                    mSavePending.store(true, std::memory_order_release);
                } else {
                    mSavePending.store(false, std::memory_order_release);
                    {
                        std::lock_guard cfgLock(mCfgMutex);
                        saveConfigToDisk();
                    }
                    // CRITICAL FIX (M11): preloader's SetRegisteredModuleConfig() only updates legacy
                    // mod.configs, NOT mod.config_schema_json! Re-pushing the V2 schema bumps
                    // config_schema_revision so every toggle/slider/dropdown stays saved on reopen!
                    pushConfigSchema();
                }
            }
            if (!isHudPosDrag) {
                notify();
            }
            } catch (...) {}
        })
        .registerModule();

    pushConfigSchema();
    mModuleRegistered = true;
    applyAll();
    if (mEnabled && mButtonsEnabled) {
        registerButtons(runtime, notify);
    }
}

void TouchControls::rebuildButtons() {
    if (!mRuntime || !mModuleRegistered) return;
    unregisterButtons();
    if (mEnabled && mButtonsEnabled && !mButtonsSuppressed) {
        registerButtons(*mRuntime, mNotify);
    }
}

void TouchControls::setButtonsSuppressed(bool suppressed) {
    if (mButtonsSuppressed == suppressed) return;
    mButtonsSuppressed = suppressed;
    if (!mRuntime || !mModuleRegistered) return;
    if (mButtonsSuppressed) {
        unregisterButtons();
    } else if (mEnabled && mButtonsEnabled) {
        registerButtons(*mRuntime, mNotify);
    }
}

void TouchControls::flushPendingSave() {
    if (!mSavePending.load(std::memory_order_acquire)) return;
    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    if (nowMs < mSaveNotBeforeMs.load(std::memory_order_relaxed)) return;
    if (!mSavePending.exchange(false, std::memory_order_acq_rel)) return;
    std::lock_guard cfgLock(mCfgMutex);
    saveConfigToDisk();
}

void TouchControls::applyHudLayoutPatch(const HudLayoutPatch& patch, bool commit) {
    AndroidTaczConfig cfgCopy{};
    bool exitNow = false;
    {
        std::lock_guard cfgLock(mCfgMutex);
        if (patch.resetAll) {
            mCfg.ammoHudX = -1.0f;
            mCfg.ammoHudY = -1.0f;
            mCfg.ammoHudScale = 1.0f;
            mCfg.ammoHudOpacity = 1.0f;
            mCfg.refitHudX = -1.0f;
            mCfg.refitHudY = -1.0f;
            mCfg.refitHudScale = 1.0f;
            mCfg.refitHudOpacity = 1.0f;
            mCfg.buttonOpacity = 1.0f;
            mCfg.buttonScale = 1.0f;
            mCfg.btnX.fill(-1.0f);
            mCfg.btnY.fill(-1.0f);
        } else {
            if (std::isfinite(patch.ammoX)) mCfg.ammoHudX = (patch.ammoX < 0.0f) ? -1.0f : std::clamp(patch.ammoX, 0.0f, 1.0f);
            if (std::isfinite(patch.ammoY)) mCfg.ammoHudY = (patch.ammoY < 0.0f) ? -1.0f : std::clamp(patch.ammoY, 0.0f, 1.0f);
            if (std::isfinite(patch.ammoScale)) mCfg.ammoHudScale = std::clamp(patch.ammoScale, 0.50f, 1.80f);
            if (std::isfinite(patch.ammoOpacity)) mCfg.ammoHudOpacity = std::clamp(patch.ammoOpacity, 0.15f, 1.00f);
            if (std::isfinite(patch.refitX)) mCfg.refitHudX = (patch.refitX < 0.0f) ? -1.0f : std::clamp(patch.refitX, 0.0f, 1.0f);
            if (std::isfinite(patch.refitY)) mCfg.refitHudY = (patch.refitY < 0.0f) ? -1.0f : std::clamp(patch.refitY, 0.0f, 1.0f);
            if (std::isfinite(patch.refitScale)) mCfg.refitHudScale = std::clamp(patch.refitScale, 0.60f, 1.50f);
            if (std::isfinite(patch.refitOpacity)) mCfg.refitHudOpacity = std::clamp(patch.refitOpacity, 0.20f, 1.00f);
            if (std::isfinite(patch.buttonScale)) mCfg.buttonScale = std::clamp(patch.buttonScale, 0.60f, 1.60f);
            if (std::isfinite(patch.buttonOpacity)) mCfg.buttonOpacity = std::clamp(patch.buttonOpacity, 0.15f, 1.00f);
            for (size_t i = 0; i < 8; ++i) {
                if (std::isfinite(patch.btnX[i])) mCfg.btnX[i] = (patch.btnX[i] < 0.0f) ? -1.0f : std::clamp(patch.btnX[i], 0.0f, 1.0f);
                if (std::isfinite(patch.btnY[i])) mCfg.btnY[i] = (patch.btnY[i] < 0.0f) ? -1.0f : std::clamp(patch.btnY[i], 0.0f, 1.0f);
            }
        }
        if (patch.exitEditMode) {
            mCfg.hudEditMode = false;
            exitNow = true;
        }
        cfgCopy = mCfg;
    }
    if (mRuntime) mRuntime->setConfig(cfgCopy);
    if (commit) {
        // M15: Debounce disk save safely off the Android touch dispatcher thread (thread-safe!)
        const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        mSaveNotBeforeMs.store(nowMs + 250, std::memory_order_relaxed);
        mSavePending.store(true, std::memory_order_release);
        if (exitNow || patch.resetAll) {
            pushConfigSchema();
        }
    }
    if (mNotify) mNotify();
}

void TouchControls::registerButtons(GunRuntime& /*runtime*/, const VoidCallback& /*notify*/) {
    // M13: All 8 TaCZ touch buttons are rendered natively inside HudOverlay using crisp
    // 128x128 RGBA icons from assets/buttons/*.png with instant 1-frame contextual hiding
    // (Refit keeps ONLY REFIT; Inspect keeps ONLY INSP; Workbench hides all 8) and zero
    // LeviLauncher Java cached-View raw-text flicker!
    // Positions are 100% freely draggable edge-to-edge via submitHudEditorElements().
    mButtonsRegistered = false;
}

void TouchControls::unregisterButtons() {
    if (!mButtonsRegistered) return;
    {
        std::lock_guard lock(mCtxMutex);
        unregisterRefitButtons();
        unregisterZoomButton();
    }
    for (const char* id : kButtonIds) {
        pl::modmenu::unregisterButton(id);
    }
    mButtonsRegistered = false;
}

void TouchControls::registerRefitButtons() {
    if (mRefitButtonsRegistered || !mRuntime || !mEnabled || !mButtonsEnabled) return;
    using pl::modmenu::ButtonBehavior;
    using pl::modmenu::ButtonBuilder;
    using pl::modmenu::ButtonEvent;

    // Icon-only pure-geometry SVGs (lunasvg has no system fonts on Android)
    static constexpr const char* kSvgSlot =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="3" y="3" width="7" height="7" rx="1.2"/><rect x="14" y="3" width="7" height="7" rx="1.2"/><rect x="3" y="14" width="7" height="7" rx="1.2"/><rect x="14" y="14" width="7" height="7" rx="1.2"/></svg>)";
    static constexpr const char* kSvgPrev =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2.6" stroke-linecap="round" stroke-linejoin="round"><polyline points="15 18 9 12 15 6"/></svg>)";
    static constexpr const char* kSvgNext =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2.6" stroke-linecap="round" stroke-linejoin="round"><polyline points="9 18 15 12 9 6"/></svg>)";
    static constexpr const char* kSvgClear =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2.4" stroke-linecap="round"><line x1="6" y1="6" x2="18" y2="18"/><line x1="18" y1="6" x2="6" y2="18"/></svg>)";

    GunRuntime* rt = mRuntime;
    VoidCallback notify = mNotify;

    (void)ButtonBuilder("tacz.refit.slot", "TaCZ Refit: Slot")
        .moduleId(kModuleId)
        .modId(mModId)
        .label("SLOT")
        .behavior(ButtonBehavior::Click)
        .defaultVisible(false)
        .styleColors(0xCC0E2230u, 0xE60288D1u, 0xCC4FC3F7u)
        .textColor(0xFFFFFFFFu)
        .sizeScale(0.95f, 0.90f)
        .svgIcon(kSvgSlot, true)
        .onEvent([rt, notify](std::string_view, ButtonEvent ev, float) {
            if (ev == ButtonEvent::Click) {
                rt->cycleRefitSlot();
                if (notify) notify();
            }
        })
        .registerButton();

    (void)ButtonBuilder("tacz.refit.prev", "TaCZ Refit: Prev")
        .moduleId(kModuleId)
        .modId(mModId)
        .label("PREV")
        .behavior(ButtonBehavior::Click)
        .defaultVisible(false)
        .styleColors(0xCC122026u, 0xE600897Bu, 0xCC4AE0A0u)
        .textColor(0xFFFFFFFFu)
        .sizeScale(0.92f, 0.90f)
        .svgIcon(kSvgPrev, true)
        .onEvent([rt, notify](std::string_view, ButtonEvent ev, float) {
            if (ev == ButtonEvent::Click) {
                rt->stepRefitAttachment(-1);
                if (notify) notify();
            }
        })
        .registerButton();

    (void)ButtonBuilder("tacz.refit.next", "TaCZ Refit: Next")
        .moduleId(kModuleId)
        .modId(mModId)
        .label("NEXT")
        .behavior(ButtonBehavior::Click)
        .defaultVisible(false)
        .styleColors(0xCC122026u, 0xE600897Bu, 0xCC4AE0A0u)
        .textColor(0xFFFFFFFFu)
        .sizeScale(0.92f, 0.90f)
        .svgIcon(kSvgNext, true)
        .onEvent([rt, notify](std::string_view, ButtonEvent ev, float) {
            if (ev == ButtonEvent::Click) {
                rt->stepRefitAttachment(1);
                if (notify) notify();
            }
        })
        .registerButton();

    (void)ButtonBuilder("tacz.refit.clear", "TaCZ Refit: Clear")
        .moduleId(kModuleId)
        .modId(mModId)
        .label("CLR")
        .behavior(ButtonBehavior::Click)
        .defaultVisible(false)
        .styleColors(0xCC26161Au, 0xE6C62828u, 0xCCEF5350u)
        .textColor(0xFFFFFFFFu)
        .sizeScale(0.86f, 0.86f)
        .svgIcon(kSvgClear, true)
        .onEvent([rt, notify](std::string_view, ButtonEvent ev, float) {
            if (ev == ButtonEvent::Click) {
                rt->clearRefitAttachment();
                if (notify) notify();
            }
        })
        .registerButton();

    mRefitButtonsRegistered = true;
}

void TouchControls::unregisterRefitButtons() {
    if (!mRefitButtonsRegistered) return;
    pl::modmenu::unregisterButton("tacz.refit.slot");
    pl::modmenu::unregisterButton("tacz.refit.prev");
    pl::modmenu::unregisterButton("tacz.refit.next");
    pl::modmenu::unregisterButton("tacz.refit.clear");
    mRefitButtonsRegistered = false;
}

void TouchControls::registerZoomButton() {
    if (mZoomButtonRegistered || !mRuntime || !mEnabled || !mButtonsEnabled) return;
    using pl::modmenu::ButtonBehavior;
    using pl::modmenu::ButtonBuilder;
    using pl::modmenu::ButtonEvent;

    static constexpr const char* kSvgZoom =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="#FFFFFF" stroke-width="2.1" stroke-linecap="round"><circle cx="10.5" cy="10.5" r="6.5"/><line x1="15.5" y1="15.5" x2="21" y2="21"/><line x1="7.5" y1="10.5" x2="13.5" y2="10.5"/><line x1="10.5" y1="7.5" x2="10.5" y2="13.5"/></svg>)";

    GunRuntime* rt = mRuntime;
    VoidCallback notify = mNotify;

    (void)ButtonBuilder("tacz.zoom", "TaCZ: Scope Zoom")
        .moduleId(kModuleId)
        .modId(mModId)
        .label("ZOOM")
        .behavior(ButtonBehavior::Click)
        .defaultVisible(false)
        .styleColors(0xB8111D28u, 0xDC0288D1u, 0x994FC3F7u)
        .textColor(0xFFFFFFFFu)
        .sizeScale(0.86f, 0.86f)
        .svgIcon(kSvgZoom, true)
        .onEvent([rt, notify](std::string_view, ButtonEvent ev, float) {
            if (ev == ButtonEvent::Click) {
                rt->cycleScopeZoom();
                if (notify) notify();
            }
        })
        .registerButton();

    mZoomButtonRegistered = true;
}

void TouchControls::unregisterZoomButton() {
    if (!mZoomButtonRegistered) return;
    pl::modmenu::unregisterButton("tacz.zoom");
    mZoomButtonRegistered = false;
}

void TouchControls::setContextualButtons(bool refitOpen, bool multiZoomScope) {
    // LeviLauncher reads g_registeredButtons at startup only (ModMenuBridge::RegisterCppButton
    // does not trigger a Java UI refresh mid-session). Optional dedicated buttons are registered
    // upfront in registerButtons(), and active combat buttons smart-remap while Refit/ADS are open.
    std::lock_guard lock(mCtxMutex);
    mWantRefitButtons = refitOpen;
    mWantZoomButton = multiZoomScope && !refitOpen;
}

void TouchControls::unregisterAll() {
    {
        std::lock_guard lock(mCtxMutex);
        unregisterRefitButtons();
        unregisterZoomButton();
    }
    unregisterButtons();
    if (mModuleRegistered) {
        pl::modmenu::unregisterModule(kModuleId);
        mModuleRegistered = false;
    }
    mRuntime = nullptr;
    mNotify = nullptr;
}

} // namespace tacz::android
