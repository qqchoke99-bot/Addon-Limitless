#include "android/SettingsValues.h"

#include <array>
#include <cstdlib>
#include <string_view>

namespace tacz::android {
namespace {

using model::config::ClientConfig;

// Keys are stable: they are what the launcher stores, so renaming one would reset a
// player's setting.
constexpr std::array<SettingKey, 8> kSettings{{
    { "hold_to_aim",          "Hold to aim",                  "true"  },
    { "auto_reload",          "Auto reload",                  "false" },
    { "gun_hud",              "Gun HUD",                      "true"  },
    { "crosshair_type",       "Crosshair",                    "dot_1" },
    { "bullet_hole_life",     "Bullet hole life (ms)",        "400"   },
    { "tracer_fade",          "Tracer fade",                  "true"  },
    { "third_person_offhand", "Hide third-person offhand gun", "false" },
    { "render_distance",      "Gun render distance",          "0"     },
}};

bool parseBool(std::string_view text, bool& out) {
    if (text == "true" || text == "1" || text == "on") {
        out = true;
        return true;
    }
    if (text == "false" || text == "0" || text == "off") {
        out = false;
        return true;
    }
    return false;
}

bool parseInt(std::string_view text, int& out) {
    std::string copy(text);
    char* end = nullptr;
    auto const number = std::strtol(copy.c_str(), &end, 10);
    if (end == copy.c_str() || end == nullptr || *end != '\0') return false;
    if (number < 0 || number > 100000) return false;
    out = static_cast<int>(number);
    return true;
}

std::string flag(bool value) {
    return value ? "true" : "false";
}

} // namespace

SettingKey const* settings(std::size_t& count) {
    count = kSettings.size();
    return kSettings.data();
}

std::string settingValue(ClientConfig const& config, std::string const& key) {
    if (key == "hold_to_aim") return flag(config.holdToAim);
    if (key == "auto_reload") return flag(config.autoReload);
    if (key == "gun_hud") return flag(config.gunHudEnable);
    if (key == "crosshair_type") return config.crosshairType;
    if (key == "bullet_hole_life") return std::to_string(config.bulletHoleParticleLife);
    if (key == "tracer_fade") return flag(config.enableLaserFadeOut);
    if (key == "third_person_offhand") {
        return flag(config.disableThirdPersonOffhandAndHotbarGunRender);
    }
    if (key == "render_distance") return std::to_string(config.gunLodRenderDistance);
    return {};
}

bool applySettingValue(ClientConfig& config, std::string const& key, std::string const& value) {
    if (key == "hold_to_aim") {
        bool out = config.holdToAim;
        if (!parseBool(value, out)) return false;
        config.holdToAim = out;
        return true;
    }
    if (key == "auto_reload") {
        bool out = config.autoReload;
        if (!parseBool(value, out)) return false;
        config.autoReload = out;
        return true;
    }
    if (key == "gun_hud") {
        bool out = config.gunHudEnable;
        if (!parseBool(value, out)) return false;
        config.gunHudEnable = out;
        return true;
    }
    if (key == "tracer_fade") {
        bool out = config.enableLaserFadeOut;
        if (!parseBool(value, out)) return false;
        config.enableLaserFadeOut = out;
        return true;
    }
    if (key == "third_person_offhand") {
        bool out = config.disableThirdPersonOffhandAndHotbarGunRender;
        if (!parseBool(value, out)) return false;
        config.disableThirdPersonOffhandAndHotbarGunRender = out;
        return true;
    }
    if (key == "crosshair_type") {
        if (value.empty()) return false;
        config.crosshairType = value;
        return true;
    }
    if (key == "bullet_hole_life") {
        int out = config.bulletHoleParticleLife;
        if (!parseInt(value, out)) return false;
        config.bulletHoleParticleLife = out;
        return true;
    }
    if (key == "render_distance") {
        int out = config.gunLodRenderDistance;
        if (!parseInt(value, out)) return false;
        config.gunLodRenderDistance = out;
        return true;
    }
    return false;
}

} // namespace tacz::android
