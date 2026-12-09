#include "client/ui/SettingsScreen.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <shellapi.h>

#include <fmt/format.h>
#include <glm/vec2.hpp>

#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/event/client/ClientExitLevelEvent.h"
#include "ll/api/event/input/KeyInputEvent.h"
#include "ll/api/event/input/MouseInputEvent.h"
#include "ll/api/event/render/UIRenderEvent.h"
#include "ll/api/io/Logger.h"
#include "ll/api/memory/Hook.h"
#include "ll/api/service/TargetedBedrock.h"
#include "ll/api/thread/ClientThreadExecutor.h"

#include "mc/client/game/IClientInstance.h"
#include "mc/client/gui/GuiData.h"
#include "mc/client/gui/screens/ScreenView.h"
#include "mc/client/gui/screens/UIScene.h"
#include "mc/client/input/KeyboardManager.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/deps/core/math/Color.h"
#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/input/HIDController.h"
#include "mc/deps/input/MouseAction.h"
#include "mc/deps/input/enums/FocusImpact.h"
#include "mc/locale/I18n.h"
#include "mc/locale/Localization.h"

#include "client/gameplay/ClientShooter.h"
#include "client/ui/ModalScene.h"
#include "client/ui/RefitSounds.h"
#include "client/ui/SettingsWidgets.h"
#include "client/ui/UiImages.h"
#include "config/RuntimeConfig.h"
#include "gun/UnloadKey.h"
#include "mod/TaczMod.h"
#include "model/GunHud.h"
#include "model/SettingsLayout.h"
#include "model/TaczConfig.h"
#include "net/GunPackets.h"

namespace tacz::client::settings {
namespace {

using Clock = std::chrono::steady_clock;
using model::config::ClientConfig;
using model::config::ServerGameplayConfig;
using model::settings_ui::NumberInput;
using model::settings_ui::PressOrder;
using model::settings_ui::ScrollBar;
using model::settings_ui::SettingsTableLayout;
using model::settings_ui::TextEdit;
using Zone   = SettingsTableLayout::Zone;
using Column = SettingsTableLayout::Column;

ll::io::Logger& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

struct Click {
    float x     = 0.f;
    float y     = 0.f;
    bool  right = false;
};

struct SettingDef {
    int         tab      = -1; // -1 = hotkeys only, 0..8 category index
    bool        isServer = false;
    enum class Kind { Bool, Int, Double, Keybind, Crosshair, StringList } kind = Kind::Bool;
    std::string id;
    std::string langKey;
    std::string fallbackLabel;
    std::string fallbackDesc;
    double      minVal       = 0.0;
    double      maxVal       = 1.0;
    double      stepVal      = 1.0;
    int         decimals     = 0;
    std::string defaultKey;
    bool        allowDisable = false;

    std::function<bool(ClientConfig const&, ServerGameplayConfig const&)>                                getBool;
    std::function<void(ClientConfig&, ServerGameplayConfig&, bool)>                                      setBool;
    std::function<double(ClientConfig const&, ServerGameplayConfig const&)>                              getNum;
    std::function<void(ClientConfig&, ServerGameplayConfig&, double)>                                    setNum;
    std::function<std::string(ClientConfig const&, ServerGameplayConfig const&)>                         getStr;
    std::function<void(ClientConfig&, ServerGameplayConfig&, std::string const&)>                        setStr;
    std::function<std::vector<std::string>(ClientConfig const&, ServerGameplayConfig const&)>            getList;
    std::function<void(ClientConfig&, ServerGameplayConfig&, std::vector<std::string> const&)>           setList;
    std::function<void(ClientConfig&, ServerGameplayConfig&)>                                            resetDefault;
};

struct CategoryDef {
    std::string langKey;
    std::string label;
    bool        isServer = false;
};

std::array<CategoryDef, 9> const Categories{{
    {"config.tacz.client.key", "按键", false},
    {"config.tacz.client.render", "渲染", false},
    {"config.tacz.client.resource", "资源", false},
    {"config.tacz.client.sound", "音效", false},
    {"config.tacz.client.zoom", "缩放", false},
    {"config.tacz.common.gun", "枪械", true},
    {"config.tacz.common.ammo", "弹药", true},
    {"config.tacz.common.other", "其他", true},
    {"", "同步", true},
}};

// Navigation indices:
//   0: 全部
//   1..9: Categories[0..8]
//   10 (pinned 0): 快捷键
//   11 (pinned 1): 打开枪包文件夹 (action item, opens Explorer without leaving current page)
constexpr int NavAll        = 0;
constexpr int NavFirstCat   = 1;
constexpr int NavHotkeys    = 10;
constexpr int NavPackFolder = 11;
constexpr int NavCount      = 12;

template <typename Field>
SettingDef clientBoolRow(
    int                   tab,
    std::string           id,
    std::string           langKey,
    std::string           fallbackLabel,
    std::string           fallbackDesc,
    Field ClientConfig::* member
) {
    SettingDef r;
    r.tab           = tab;
    r.isServer      = false;
    r.kind          = SettingDef::Kind::Bool;
    r.id            = std::move(id);
    r.langKey       = std::move(langKey);
    r.fallbackLabel = std::move(fallbackLabel);
    r.fallbackDesc  = std::move(fallbackDesc);
    r.getBool       = [member](ClientConfig const& c, ServerGameplayConfig const&) { return c.*member; };
    r.setBool       = [member](ClientConfig& c, ServerGameplayConfig&, bool v) { c.*member = v; };
    r.resetDefault  = [member](ClientConfig& c, ServerGameplayConfig&) { c.*member = ClientConfig{}.*member; };
    return r;
}

template <typename Field>
SettingDef serverBoolRow(
    int                           tab,
    std::string                   id,
    std::string                   langKey,
    std::string                   fallbackLabel,
    std::string                   fallbackDesc,
    Field ServerGameplayConfig::* member
) {
    SettingDef r;
    r.tab           = tab;
    r.isServer      = true;
    r.kind          = SettingDef::Kind::Bool;
    r.id            = std::move(id);
    r.langKey       = std::move(langKey);
    r.fallbackLabel = std::move(fallbackLabel);
    r.fallbackDesc  = std::move(fallbackDesc);
    r.getBool       = [member](ClientConfig const&, ServerGameplayConfig const& s) { return s.*member; };
    r.setBool       = [member](ClientConfig&, ServerGameplayConfig& s, bool v) { s.*member = v; };
    r.resetDefault  = [member](ClientConfig&, ServerGameplayConfig& s) { s.*member = ServerGameplayConfig{}.*member; };
    return r;
}

SettingDef clientIntRow(
    int                 tab,
    std::string         id,
    std::string         langKey,
    std::string         fallbackLabel,
    std::string         fallbackDesc,
    int ClientConfig::* member,
    int                 minV,
    int                 maxV,
    int                 stepV = 1
) {
    SettingDef r;
    r.tab           = tab;
    r.isServer      = false;
    r.kind          = SettingDef::Kind::Int;
    r.id            = std::move(id);
    r.langKey       = std::move(langKey);
    r.fallbackLabel = std::move(fallbackLabel);
    r.fallbackDesc  = std::move(fallbackDesc);
    r.minVal        = minV;
    r.maxVal        = maxV;
    r.stepVal       = stepV;
    r.decimals      = 0;
    r.getNum        = [member](ClientConfig const& c, ServerGameplayConfig const&) { return static_cast<double>(c.*member); };
    r.setNum        = [member, minV, maxV](ClientConfig& c, ServerGameplayConfig&, double v) {
        c.*member = std::clamp(static_cast<int>(std::llround(v)), minV, maxV);
    };
    r.resetDefault = [member](ClientConfig& c, ServerGameplayConfig&) { c.*member = ClientConfig{}.*member; };
    return r;
}

SettingDef serverIntRow(
    int                         tab,
    std::string                 id,
    std::string                 langKey,
    std::string                 fallbackLabel,
    std::string                 fallbackDesc,
    int ServerGameplayConfig::* member,
    int                         minV,
    int                         maxV,
    int                         stepV = 1
) {
    SettingDef r;
    r.tab           = tab;
    r.isServer      = true;
    r.kind          = SettingDef::Kind::Int;
    r.id            = std::move(id);
    r.langKey       = std::move(langKey);
    r.fallbackLabel = std::move(fallbackLabel);
    r.fallbackDesc  = std::move(fallbackDesc);
    r.minVal        = minV;
    r.maxVal        = maxV;
    r.stepVal       = stepV;
    r.decimals      = 0;
    r.getNum        = [member](ClientConfig const&, ServerGameplayConfig const& s) { return static_cast<double>(s.*member); };
    r.setNum        = [member, minV, maxV](ClientConfig&, ServerGameplayConfig& s, double v) {
        s.*member = std::clamp(static_cast<int>(std::llround(v)), minV, maxV);
    };
    r.resetDefault = [member](ClientConfig&, ServerGameplayConfig& s) { s.*member = ServerGameplayConfig{}.*member; };
    return r;
}

SettingDef clientDoubleRow(
    int                    tab,
    std::string            id,
    std::string            langKey,
    std::string            fallbackLabel,
    std::string            fallbackDesc,
    double ClientConfig::* member,
    double                 minV,
    double                 maxV,
    double                 stepV,
    int                    decimals
) {
    SettingDef r;
    r.tab           = tab;
    r.isServer      = false;
    r.kind          = SettingDef::Kind::Double;
    r.id            = std::move(id);
    r.langKey       = std::move(langKey);
    r.fallbackLabel = std::move(fallbackLabel);
    r.fallbackDesc  = std::move(fallbackDesc);
    r.minVal        = minV;
    r.maxVal        = maxV;
    r.stepVal       = stepV;
    r.decimals      = decimals;
    r.getNum        = [member](ClientConfig const& c, ServerGameplayConfig const&) { return c.*member; };
    r.setNum        = [member, minV, maxV](ClientConfig& c, ServerGameplayConfig&, double v) {
        c.*member = std::clamp(v, minV, maxV);
    };
    r.resetDefault = [member](ClientConfig& c, ServerGameplayConfig&) { c.*member = ClientConfig{}.*member; };
    return r;
}

SettingDef serverDoubleRow(
    int                            tab,
    std::string                    id,
    std::string                    langKey,
    std::string                    fallbackLabel,
    std::string                    fallbackDesc,
    double ServerGameplayConfig::* member,
    double                         minV,
    double                         maxV,
    double                         stepV,
    int                            decimals
) {
    SettingDef r;
    r.tab           = tab;
    r.isServer      = true;
    r.kind          = SettingDef::Kind::Double;
    r.id            = std::move(id);
    r.langKey       = std::move(langKey);
    r.fallbackLabel = std::move(fallbackLabel);
    r.fallbackDesc  = std::move(fallbackDesc);
    r.minVal        = minV;
    r.maxVal        = maxV;
    r.stepVal       = stepV;
    r.decimals      = decimals;
    r.getNum        = [member](ClientConfig const&, ServerGameplayConfig const& s) { return s.*member; };
    r.setNum        = [member, minV, maxV](ClientConfig&, ServerGameplayConfig& s, double v) {
        s.*member = std::clamp(v, minV, maxV);
    };
    r.resetDefault = [member](ClientConfig&, ServerGameplayConfig& s) { s.*member = ServerGameplayConfig{}.*member; };
    return r;
}

SettingDef clientKeyRow(
    std::string                 id,
    std::string                 langKey,
    std::string                 fallbackLabel,
    std::string                 fallbackDesc,
    std::string ClientConfig::* member,
    std::string                 defaultKey,
    bool                        allowDisable = false
) {
    SettingDef r;
    r.tab           = -1;
    r.isServer      = false;
    r.kind          = SettingDef::Kind::Keybind;
    r.id            = std::move(id);
    r.langKey       = std::move(langKey);
    r.fallbackLabel = std::move(fallbackLabel);
    r.fallbackDesc  = std::move(fallbackDesc);
    r.defaultKey    = std::move(defaultKey);
    r.allowDisable  = allowDisable;
    r.getStr        = [member](ClientConfig const& c, ServerGameplayConfig const&) { return c.*member; };
    r.setStr        = [member](ClientConfig& c, ServerGameplayConfig&, std::string const& s) { c.*member = s; };
    r.resetDefault  = [member](ClientConfig& c, ServerGameplayConfig&) { c.*member = ClientConfig{}.*member; };
    return r;
}

SettingDef serverStringListRow(
    int                           tab,
    std::string                   id,
    std::string                   langKey,
    std::string                   fallbackLabel,
    std::string                   fallbackDesc,
    std::vector<std::string> ServerGameplayConfig::* member
) {
    SettingDef r;
    r.tab           = tab;
    r.isServer      = true;
    r.kind          = SettingDef::Kind::StringList;
    r.id            = std::move(id);
    r.langKey       = std::move(langKey);
    r.fallbackLabel = std::move(fallbackLabel);
    r.fallbackDesc  = std::move(fallbackDesc);
    r.getList       = [member](ClientConfig const&, ServerGameplayConfig const& s) { return s.*member; };
    r.setList       = [member](ClientConfig&, ServerGameplayConfig& s, std::vector<std::string> const& list) {
        s.*member = list;
    };
    r.resetDefault = [member](ClientConfig&, ServerGameplayConfig& s) { s.*member = ServerGameplayConfig{}.*member; };
    return r;
}

std::vector<SettingDef> const& allDefs() {
    static std::vector<SettingDef> const rows = [] {
        constexpr int           kIntMax = std::numeric_limits<int>::max();
        std::vector<SettingDef> v;

        // Tab 0: Key (Java KeyClothConfig.java)
        v.push_back(clientBoolRow(0, "hold_to_aim", "config.tacz.client.key.hold_to_aim", "长按瞄准", "当设置为 true 时，玩家需要按住按键才能维持瞄准状态", &ClientConfig::holdToAim));
        v.push_back(clientBoolRow(0, "hold_to_crawl", "config.tacz.client.key.hold_to_crawl", "长按爬行", "当设置为 true 时，玩家需要按住按键才能维持爬行状态", &ClientConfig::holdToCrawl));
        v.push_back(clientBoolRow(0, "auto_reload", "config.tacz.client.key.auto_reload", "自动换弹", "当手中物品弹药为空时，尝试自动进行换弹", &ClientConfig::autoReload));

        // Tab 1: Render (Java RenderClothConfig.java exact order)
        v.push_back(clientBoolRow(1, "laser_fadeout", "config.tacz.client.render.laser_fadeout", "镭射渐隐效果", "是否启用镭射激光束的渐隐效果。关闭该项可能有助于改善部分光影下的表现效果。", &ClientConfig::enableLaserFadeOut));
        v.push_back(clientBoolRow(1, "muzzle_smoke", "config.tacz.client.render.muzzle_smoke", "渲染枪口烟雾", "是否渲染 Renew（snowstorm 粒子）枪口烟雾。关闭后仅保留枪口火光。", &ClientConfig::renderMuzzleSmoke));
        v.push_back(clientBoolRow(1, "disable_third_person_offhand_and_hotbar_gun_render", "config.tacz.client.render.disable_third_person_offhand_and_hotbar_gun_render", "关闭副手与快捷栏武器第三人称渲染", "开启后隐藏第三人称下副手和快捷栏未选中槽位中的武器，主手武器正常渲染。", &ClientConfig::disableThirdPersonOffhandAndHotbarGunRender));
        v.push_back(clientIntRow(1, "gun_lod_render_distance", "config.tacz.client.render.gun_lod_render_distance", "低模渲染距离", "距离多远渲染低模，0 意味着永远渲染低模", &ClientConfig::gunLodRenderDistance, 0, kIntMax, 1));
        v.push_back(clientIntRow(1, "bullet_hole_particle_life", "config.tacz.client.render.bullet_hole_particle_life", "弹孔持续时间", "弹孔粒子持续显示的时间，单位为 tick", &ClientConfig::bulletHoleParticleLife, 0, kIntMax, 20));
        v.push_back(clientDoubleRow(1, "bullet_hole_particle_fade_threshold", "config.tacz.client.render.bullet_hole_particle_fade_threshold", "弹孔粒子淡出阈值", "渲染弹孔粒子时，淡出的阈值", &ClientConfig::bulletHoleParticleFadeThreshold, 0.0, 1.0, 0.02, 2));
        v.push_back(clientBoolRow(1, "hit_particle_enable", "config.tacz.client.render.hit_particle_enable", "命中粒子开关", "子弹产生弹孔时，是否生成额外命中粒子", &ClientConfig::hitParticleEnable));
        v.push_back(clientBoolRow(1, "hit_extra_particle_enable", "config.tacz.client.render.hit_extra_particle_enable", "枪械额外命中特效", "是否生成枪械/弹药配置的额外命中特效。关闭后只保留基础方块命中粒子", &ClientConfig::hitExtraParticleEnable));
        v.push_back(clientIntRow(1, "hit_particle_max_distance", "config.tacz.client.render.hit_particle_max_distance", "命中粒子最远距离", "生成额外命中粒子的最远距离，0 表示始终生成", &ClientConfig::hitParticleMaxDistance, 0, kIntMax, 4));
        {
            SettingDef cross;
            cross.tab           = 1;
            cross.isServer      = false;
            cross.kind          = SettingDef::Kind::Crosshair;
            cross.id            = "crosshair_type";
            cross.langKey       = "config.tacz.client.render.crosshair_type";
            cross.fallbackLabel = "准星种类";
            cross.fallbackDesc  = "腰射时显示的准星种类";
            cross.getStr        = [](ClientConfig const& c, ServerGameplayConfig const&) { return c.crosshairType; };
            cross.setStr        = [](ClientConfig& c, ServerGameplayConfig&, std::string const& s) {
                c.crosshairType = model::hud::crosshairType(s);
            };
            cross.resetDefault = [](ClientConfig& c, ServerGameplayConfig&) {
                c.crosshairType = ClientConfig{}.crosshairType;
            };
            v.push_back(std::move(cross));
        }
        v.push_back(clientDoubleRow(1, "hit_market_start_position", "config.tacz.client.render.hit_market_start_position", "击杀标记起点", "当击杀时，击杀标记的起点", &ClientConfig::hitMarketStartPosition, -1024.0, 1024.0, 0.5, 2));
        v.push_back(clientBoolRow(1, "head_shot_debug_hitbox", "config.tacz.client.render.head_shot_debug_hitbox", "爆头范围显示", "调试模式下是否显示爆头受击判定框", &ClientConfig::headShotDebugHitbox));
        v.push_back(clientBoolRow(1, "gun_hud_enable", "config.tacz.client.render.gun_hud_enable", "Gun HUD 界面", "是否显示枪械 HUD", &ClientConfig::gunHudEnable));
        v.push_back(clientBoolRow(1, "kill_amount_enable", "config.tacz.client.render.kill_amount_enable", "连杀计数", "是否显示连杀计数", &ClientConfig::killAmountEnable));
        v.push_back(clientDoubleRow(1, "kill_amount_duration_second", "config.tacz.client.render.kill_amount_duration_second", "连杀冷却", "重置连杀计数的时间间隔，单位为秒", &ClientConfig::killAmountDurationSecond, 0.1, 60.0, 0.5, 2));
        v.push_back(clientIntRow(1, "target_render_distance", "config.tacz.client.render.target_render_distance", "标靶显示距离", "标靶最远显示距离，包括标靶车", &ClientConfig::targetRenderDistance, 0, kIntMax, 8));
        v.push_back(clientBoolRow(1, "first_person_bullet_tracer_enable", "config.tacz.client.render.first_person_bullet_tracer_enable", "第一人称曳光渲染", "是否开启第一人称的曳光弹渲染", &ClientConfig::firstPersonBulletTracerEnable));
        v.push_back(clientBoolRow(1, "disable_interact_hud_text", "config.tacz.client.render.disable_interact_hud_text", "禁止显示交互提示", "禁止在屏幕中央显示交互键提示 HUD", &ClientConfig::disableInteractHudText));
        v.push_back(clientBoolRow(1, "auto_select_gun_smith_table_filter", "config.tacz.client.render.auto_select_gun_smith_table_filter", "自动按手中物品过滤工作台", "打开枪械工作台时，如果主手是枪械、配件或弹药，自动勾选“按手中物品”。", &ClientConfig::autoSelectGunSmithTableFilter));
        v.push_back(clientBoolRow(1, "creative_pack_sidebar", "config.tacz.client.render.creative_pack_sidebar", "创造模式内容包侧栏", "是否显示 TACZ 创造模式物品栏的内容包侧栏。", &ClientConfig::renderCreativePackSidebar));
        v.push_back(clientIntRow(1, "damage_counter_reset_time", "config.tacz.client.render.damage_counter_reset_time", "标靶车伤害计数冷却", "标靶车伤害计数器的重置时间间隔，单位为毫秒", &ClientConfig::damageCounterResetTime, 10, kIntMax, 100));
        v.push_back(clientBoolRow(1, "disable_movement_fov", "config.tacz.client.render.disable_movement_fov", "禁用移速FOV效果", "持枪时完全屏蔽移速属性带来的 FOV 变化", &ClientConfig::disableMovementAttributeFov));
        v.push_back(clientDoubleRow(1, "gun_hurt_bob_multiplier", "config.tacz.client.render.gun_hurt_bob_multiplier", "持枪受伤倾斜倍率", "主手持枪时第一人称原版受伤倾斜的倍率（默认 0.1）。", &ClientConfig::gunHurtBobMultiplier, 0.0, 1.0, 0.05, 2));
        v.push_back(clientBoolRow(1, "enable_tooltip_id", "config.tacz.client.render.enable_tooltip_id", "显示tacz的物品ID", "在 tooltips 中显示 TaCZ 的枪械/弹药/配件 ID", &ClientConfig::enableTaczIdInTooltip));
        v.push_back(clientBoolRow(1, "enable_translucent", "config.tacz.client.render.enable_translucent", "启用方块实体半透明", "是否在渲染枪械工作台/雕像时启用半透明。", &ClientConfig::enableBlockEntityTranslucent));
        v.push_back(clientBoolRow(1, "display_gun_vbo", "config.tacz.client.render.display_gun_vbo", "展示枪械 VBO（实验性）", "对展示柜和挂板中的枪械使用实验性 VBO 渲染。", &ClientConfig::enableExperimentalDisplayGunVbo));
        v.push_back(clientBoolRow(1, "static_item_gun_vbo", "config.tacz.client.render.static_item_gun_vbo", "静态物品枪械 VBO（实验性）", "对第三人称手持、掉落物及展示框中的枪械使用实验性 VBO 渲染。", &ClientConfig::enableStaticItemGunVbo));
        v.push_back(clientBoolRow(1, "scope_lens_enable", "config.tacz.client.render.scope_lens_enable", "实验性镜片效果", "在现有瞄准镜窗口内启用各配件 display 配置指定的镜片效果。", &ClientConfig::enableExperimentalScopeLens));
        v.push_back(clientBoolRow(1, "scope_thermal_enable", "config.tacz.client.render.scope_thermal_enable", "瞄准镜热成像", "允许配置了热成像的配件使用热成像。", &ClientConfig::enableScopeThermal));
        v.push_back(clientBoolRow(1, "ocular_inflate_enable", "config.tacz.client.render.ocular_inflate_enable", "启用目镜方块膨胀", "防止开镜时出现闪烁黑斑（修改后实时重建缓存）。", &ClientConfig::enableOcularInflate));
        v.push_back(clientDoubleRow(1, "ocular_inflate", "config.tacz.client.render.ocular_inflate", "目镜方块膨胀量", "在原有 inflate 上追加的膨胀量，使用 Bedrock 模型单位。", &ClientConfig::ocularInflate, 0.0, 0.1, 0.0001, 4));

        // Tab 2: Resource (Java ResourceClothConfig.java)
        v.push_back(clientBoolRow(2, "enable_lazy_client_asset_load", "config.tacz.client.resource.enable_lazy_client_asset_load", "客户端资源懒加载", "按需构建模型、动画状态机等较重的客户端资源。", &ClientConfig::enableLazyClientAssetLoad));

        // Tab 3: Sound (Java SoundClothConfig.java exact order)
        v.push_back(clientIntRow(3, "hit_sound_concurrency_limit", "config.tacz.client.sound.hit_sound_concurrency_limit", "命中音效并发限制", "同一实体、同一音效 ID 同时保留的命中反馈音效数量。0 表示关闭此限制。", &ClientConfig::hitSoundConcurrencyLimit, 0, 128, 1));
        v.push_back(clientIntRow(3, "default_sound_concurrency_limit", "config.tacz.client.sound.default_sound_concurrency_limit", "默认音效并发限制", "同一实体、同一音效 ID 同时保留的普通枪械音效数量。0 表示关闭此限制。", &ClientConfig::defaultSoundConcurrencyLimit, 0, 128, 1));
        v.push_back(clientIntRow(3, "high_frequency_sound_concurrency_limit", "config.tacz.client.sound.high_frequency_sound_concurrency_limit", "高频音效并发限制", "同一实体、同一音效 ID 同时保留的高频枪械音效数量。0 表示关闭此限制。", &ClientConfig::highFrequencySoundConcurrencyLimit, 0, 128, 1));
        v.push_back(clientBoolRow(3, "first_person_animation_sound_tracking", "config.tacz.client.sound.first_person_animation_sound_tracking", "第一人称动画音效实体跟随", "使用实体跟随世界音源播放第一人称动画关键帧音效。", &ClientConfig::firstPersonAnimationSoundTracking));

        // Tab 4: Zoom (Java ZoomClothConfig.java exact order)
        v.push_back(clientDoubleRow(4, "screen_distance_coefficient", "config.tacz.client.zoom.screen_distance_coefficient", "荧幕距离系数", "缩放时的荧幕距离系数，使用 MDV 标准，默认为 MDV133", &ClientConfig::screenDistanceCoefficient, 0.0, 3.0, 0.01, 2));
        v.push_back(clientDoubleRow(4, "zoom_sensitivity_base_multiplier", "config.tacz.client.zoom.zoom_sensitivity_base_multiplier", "开镜灵敏度基础乘数", "开镜灵敏度最终会乘上这个系数", &ClientConfig::zoomSensitivityBaseMultiplier, 0.0, 2.0, 0.05, 2));

        // Tab 5: Server - Gun (Java GunClothConfig.java exact order)
        v.push_back(serverIntRow(5, "default_gun_fire_sound_distance", "config.tacz.common.gun.default_gun_fire_sound_distance", "默认枪声范围", "默认枪声会传播的范围（格）", &ServerGameplayConfig::defaultGunFireSoundDistance, 0, 1024, 4));
        v.push_back(serverIntRow(5, "default_gun_silence_sound_distance", "config.tacz.common.gun.default_gun_silence_sound_distance", "默认消音枪声范围", "默认消音枪声会传播的范围（格）", &ServerGameplayConfig::defaultGunSilenceSoundDistance, 0, 1024, 4));
        v.push_back(serverIntRow(5, "default_gun_other_sound_distance", "config.tacz.common.gun.default_gun_other_sound_distance", "其他枪声范围", "默认其他枪声（如换弹）传播的范围（格）", &ServerGameplayConfig::defaultGunOtherSoundDistance, 0, 1024, 4));
        v.push_back(serverBoolRow(5, "enable_gun_sound_anger", "config.tacz.common.gun.enable_gun_sound_anger", "枪声激怒生物", "开启后，开火枪声会激怒附近中立生物并吸引敌对生物", &ServerGameplayConfig::enableGunSoundAnger));
        v.push_back(serverIntRow(5, "default_gun_sound_neutral_mob_anger_distance", "config.tacz.common.gun.default_gun_sound_neutral_mob_anger_distance", "枪声激怒中立生物范围", "开火枪声激怒中立生物的默认范围（格），最大 64", &ServerGameplayConfig::defaultGunSoundNeutralMobAngerDistance, 0, 64, 2));
        v.push_back(serverIntRow(5, "default_gun_sound_hostile_mob_anger_distance", "config.tacz.common.gun.default_gun_sound_hostile_mob_anger_distance", "枪声吸引敌对生物范围", "开火枪声吸引敌对生物的默认范围（格），最大 64", &ServerGameplayConfig::defaultGunSoundHostileMobAngerDistance, 0, 64, 2));
        v.push_back(serverBoolRow(5, "creative_player_consume_ammo", "config.tacz.common.gun.creative_player_consume_ammo", "创造模式玩家消耗弹药", "玩家处于创造模式时，是否会消耗枪械内弹药", &ServerGameplayConfig::creativePlayerConsumeAmmo));
        v.push_back(serverBoolRow(5, "auto_reload_when_respawn", "config.tacz.common.gun.auto_reload_when_respawn", "重生后自动重载弹药", "重生后，自动重载玩家背包内全部枪械弹药，主要用于 PVP 服务器", &ServerGameplayConfig::autoReloadWhenRespawn));

        // Tab 6: Server - Ammo (Java AmmoClothConfig.java exact order)
        v.push_back(serverBoolRow(6, "explosive_ammo_destroys_blocks", "config.tacz.common.ammo.explosive_ammo_destroys_blocks", "爆炸弹药破坏方块", "警告：如果开启，那么具有爆炸属性的弹药可以破坏方块", &ServerGameplayConfig::explosiveAmmoDestroysBlock));
        v.push_back(serverBoolRow(6, "explosive_ammo_fire", "config.tacz.common.ammo.explosive_ammo_fire", "爆炸弹药引燃方块", "警告：如果开启，那么具有爆炸性的弹药会使周围环境着火", &ServerGameplayConfig::explosiveAmmoFire));
        v.push_back(serverBoolRow(6, "explosive_ammo_knock_back", "config.tacz.common.ammo.explosive_ammo_knock_back", "爆炸弹药击退", "具有爆炸属性的弹药可以施加击退效果", &ServerGameplayConfig::explosiveAmmoKnockBack));
        v.push_back(serverIntRow(6, "explosive_ammo_visible_distance", "config.tacz.common.ammo.explosive_ammo_visible_distance", "爆炸弹药可见距离", "可以看到爆炸物的距离（比如 RPG-7 火箭弹）", &ServerGameplayConfig::explosiveAmmoVisibleDistance, 0, 1024, 8));
        v.push_back(serverStringListRow(6, "pass_through_blocks", "config.tacz.common.ammo.pass_through_blocks", "穿透方块", "子弹可以穿过的方块 ID 或标签列表（如 #minecraft:leaves）。", &ServerGameplayConfig::passThroughBlocks));
        v.push_back(serverBoolRow(6, "destroy_glass", "config.tacz.common.ammo.destroy_glass", "破坏玻璃", "允许子弹摧毁可破坏方块列表中的方块，不产生掉落物。", &ServerGameplayConfig::destroyGlass));
        v.push_back(serverStringListRow(6, "destroy_blocks", "config.tacz.common.ammo.destroy_blocks", "可破坏方块列表", "开启“破坏玻璃”时子弹可直接击碎的方块 ID 或标签列表（受硬度阈值限制）。", &ServerGameplayConfig::destroyBlocks));
        v.push_back(serverDoubleRow(6, "destroy_block_hardness_threshold", "config.tacz.common.ammo.destroy_block_hardness_threshold", "方块破坏硬度阈值", "子弹直接破坏方块的最大硬度。", &ServerGameplayConfig::destroyBlockHardnessThreshold, 0.0, 1000.0, 0.5, 2));
        v.push_back(serverBoolRow(6, "ignite_block", "config.tacz.common.ammo.ignite_block", "引燃方块", "燃烧弹是否可以引燃方块", &ServerGameplayConfig::igniteBlock));
        v.push_back(serverBoolRow(6, "ignite_entity", "config.tacz.common.ammo.ignite_entity", "引燃实体", "燃烧弹是否可以引燃实体", &ServerGameplayConfig::igniteEntity));
        v.push_back(serverBoolRow(6, "ignore_team_friendly_fire", "config.tacz.common.ammo.ignore_team_friendly_fire", "子弹穿过队伍友军", "队伍关闭友伤时，子弹穿过同队成员且不消耗穿透次数。", &ServerGameplayConfig::ignoreTeamFriendlyFire));
        v.push_back(serverBoolRow(6, "enable_bullet_damage_ignore_list", "config.tacz.common.ammo.enable_bullet_damage_ignore_list", "启用子弹伤害免疫实体列表", "开启后，子弹穿过列表中的实体且不消耗穿透次数。", &ServerGameplayConfig::enableBulletDamageIgnoreList));
        v.push_back(serverStringListRow(6, "bullet_damage_ignore_list", "config.tacz.common.ammo.bullet_damage_ignore_list", "子弹伤害免疫实体列表", "开启“启用子弹伤害免疫实体列表”后，子弹穿过且不造成伤害的实体 ID 列表。", &ServerGameplayConfig::bulletDamageIgnoreList));
        v.push_back(serverDoubleRow(6, "global_speed_modifier", "config.tacz.common.ammo.global_speed_modifier", "全局弹速修正", "全局弹速修正系数，所有弹药的弹速都将乘以此系数", &ServerGameplayConfig::globalBulletSpeedModifier, 0.01, 20.0, 0.1, 2));

        // Tab 7: Server - Other (Java OtherClothConfig.java exact order)
        v.push_back(serverBoolRow(7, "default_pack_debug", "config.tacz.common.other.default_pack_debug", "默认枪包调试模式", "启用后保留默认枪包修改；关闭时随版本或内置资源变化覆盖。", &ServerGameplayConfig::defaultPackDebug));
        v.push_back(serverIntRow(7, "target_sound_distance", "config.tacz.common.other.target_sound_distance", "标靶声音范围", "标靶最远声音范围（格），包括标靶车", &ServerGameplayConfig::targetSoundDistance, 0, 1024, 8));
        v.push_back(serverBoolRow(7, "enable_table_filter", "config.tacz.common.other.enable_table_filter", "默认枪械工作台配方限制", "是否启用对默认枪械工作台的配方限制", &ServerGameplayConfig::enableDefaultGunSmithTableFilter));

        // Tab 8: Server - Sync & Bedrock gameplay parameters
        v.push_back(serverDoubleRow(8, "damage_base_mult", "", "基础伤害全局乘数", "缩放所有枪械最终基础伤害（默认 1.0）。", &ServerGameplayConfig::damageBaseMultiplier, 0.0, 100.0, 0.05, 2));
        v.push_back(serverDoubleRow(8, "headshot_base_mult", "", "爆头倍率全局乘数", "缩放爆头伤害倍率（默认 1.0）。", &ServerGameplayConfig::headShotBaseMultiplier, 0.0, 100.0, 0.05, 2));
        v.push_back(serverDoubleRow(8, "armor_ignore_base_mult", "", "穿甲率全局乘数", "缩放护甲穿透系数（默认 1.0）。", &ServerGameplayConfig::armorIgnoreBaseMultiplier, 0.0, 100.0, 0.05, 2));
        v.push_back(serverDoubleRow(8, "weight_speed_mult", "", "枪械负重减速系数", "每点枪械重量扣除的移速比例（默认 0.015）。", &ServerGameplayConfig::weightSpeedMultiplier, -1.0, 10.0, 0.005, 3));
        v.push_back(serverIntRow(8, "ammo_box_stack_size", "", "弹药盒每级容量倍数 (组)", "控制铁/金/钻弹药盒可装弹药的基础组数（默认 3）。", &ServerGameplayConfig::ammoBoxStackSize, 1, 64, 1));
        v.push_back(serverBoolRow(8, "enable_crawl", "", "允许玩家匍匐", "服务器总开关：是否允许战术匍匐与俯仰限制。", &ServerGameplayConfig::enableCrawl));
        v.push_back(serverBoolRow(8, "enable_crawl_without_gun", "", "允许空手匍匐", "允许未手持枪械时按下爬行键匍匐。", &ServerGameplayConfig::enableCrawlWithoutGun));
        v.push_back(serverDoubleRow(8, "crawl_max_up", "", "匍匐最大仰角 (度)", "匍匐时视角向上抬头的最大角度。", &ServerGameplayConfig::crawlMaxUpAngle, 0.0, 90.0, 1.0, 1));
        v.push_back(serverDoubleRow(8, "crawl_max_down", "", "匍匐最大俯角 (度)", "匍匐时视角向下低头的最大角度。", &ServerGameplayConfig::crawlMaxDownAngle, 0.0, 90.0, 1.0, 1));
        v.push_back(serverBoolRow(8, "airborne_hipfire", "", "滞空强制腰射散布", "在空中时无论是否开镜/潜行均按腰射散布计算。", &ServerGameplayConfig::useHipFireInaccuracyWhileAirborne));
        v.push_back(serverIntRow(8, "bullet_hole_send_dist", "", "弹孔/击中特效同步半径 (格)", "超过该距离的其他玩家不接收弹孔方块粒子包（默认 128）。", &ServerGameplayConfig::bulletHitBlockEffectSendDistance, 0, 1024, 8));
        v.push_back(serverDoubleRow(8, "server_hitbox_offset", "", "服务端玩家 Hitbox 前移量", "玩家移动受击框补偿 tick 数（默认 3.0）。", &ServerGameplayConfig::serverHitboxOffset, -64.0, 64.0, 0.5, 2));
        v.push_back(serverBoolRow(8, "server_hitbox_latency_fix", "", "服务端延迟补偿修正", "启用基于 RTT 历史位置回溯的命中判定补偿。", &ServerGameplayConfig::serverHitboxLatencyFix));
        v.push_back(serverDoubleRow(8, "server_hitbox_latency_max_save_ms", "", "延迟补偿最大历史时间 (ms)", "玩家位置快照保留上限（默认 1000 ms）。", &ServerGameplayConfig::serverHitboxLatencyMaxSaveMs, 250.0, 10000.0, 50.0, 0));
        v.push_back(serverBoolRow(8, "shoot_network_check", "", "服务端开火时差校验", "防作弊：拒绝客户端时钟偏移异常的开火包。", &ServerGameplayConfig::serverShootNetworkCheck));
        v.push_back(serverBoolRow(8, "shoot_cooldown_check", "", "服务端射速冷却校验", "防作弊：校验两次开火之间的射速间隔。", &ServerGameplayConfig::serverShootCooldownCheck));
        v.push_back(serverBoolRow(8, "debug_mode", "", "TaCZ 调试日志模式", "同步 /tacz debug 开关（显示近战范围粒子等调试标记）。", &ServerGameplayConfig::debugMode));

        // Hotkeys (tab = -1, NavHotkeys only; exact Java key.tacz.*.desc names and order)
        v.push_back(clientKeyRow("unload_key", "key.tacz.unload.desc", "卸弹", "卸载枪膛与弹匣内弹药（默认 Alt+R）。", &ClientConfig::unloadKey, "Alt+R", false));
        v.push_back(clientKeyRow("crawl_key", "key.tacz.crawl.desc", "爬行", "进入或退出战术匍匐状态（默认 C，Delete 可禁用）。", &ClientConfig::crawlKey, "C", true));
        v.push_back(clientKeyRow("reload_key", "key.tacz.reload.desc", "换弹", "触发战术或空仓换弹（默认 R）。", &ClientConfig::reloadKey, "R", false));
        v.push_back(clientKeyRow("inspect_key", "key.tacz.inspect.desc", "检视", "播放枪械检视动画（默认 H）。", &ClientConfig::inspectKey, "H", false));
        v.push_back(clientKeyRow("fire_select_key", "key.tacz.fire_select.desc", "开火模式", "切换全自动/半自动/连发模式（默认 G）。", &ClientConfig::fireSelectKey, "G", false));
        v.push_back(clientKeyRow("melee_key", "key.tacz.melee.desc", "近战", "使用刺刀或枪托进行近战攻击（默认 V，Delete 可禁用）。", &ClientConfig::meleeKey, "V", true));
        v.push_back(clientKeyRow("zoom_key", "key.tacz.zoom.desc", "缩放", "瞄准状态下切换多倍率瞄具挡位（默认 V）。", &ClientConfig::zoomKey, "V", false));
        v.push_back(clientKeyRow("interact_key", "key.tacz.interact.desc", "持械时互动", "持枪按住该键优先与方块/实体交互（默认 O，Delete 可禁用）。", &ClientConfig::interactKey, "O", true));
        v.push_back(clientKeyRow("refit_key", "key.tacz.refit.desc", "改装", "手持枪械打开配件改装界面（默认 Z）。", &ClientConfig::refitKey, "Z", false));
        v.push_back(clientKeyRow("open_config_key", "key.tacz.open_config.desc", "打开 TAC 配置文件", "在游戏内打开 TaCZ 设置界面（默认 Alt+T）。", &ClientConfig::openConfigKey, "Alt+T", false));

        return v;
    }();
    return rows;
}

struct DisplayRow {
    enum class RowKind : uint8_t { Section, Setting, ListItem, ListAdd };
    RowKind     rowKind   = RowKind::Setting;
    bool        isSection = false;
    int         defIndex  = -1;
    int         tab       = 0;
    int         listIndex = -1;
    std::string sectionTitle;
};

struct ListItemGeom {
    float barX = 0.f;
    float idxX = 0.f;
    float boxX = 0.f;
    float boxW = 0.f;
    float delX = 0.f;
    float delW = 16.f;
};

ListItemGeom listItemGeometry(SettingsTableLayout const& t) {
    ListItemGeom g;
    g.barX = t.nameX + 3.f;
    g.idxX = t.nameX + 8.f;
    g.delW = 16.f;
    g.delX = t.keyX + t.keyWidth - g.delW;
    g.boxX = g.idxX + 20.f;
    g.boxW = std::max(40.f, g.delX - 4.f - g.boxX);
    return g;
}

struct ListAddGeom {
    float barX = 0.f;
    float addX = 0.f;
    float addW = 58.f;
    float defX = 0.f;
    float defW = 50.f;
};

ListAddGeom listAddGeometry(SettingsTableLayout const& t) {
    ListAddGeom g;
    g.barX = t.nameX + 3.f;
    g.addX = t.nameX + 8.f;
    g.addW = 58.f;
    g.defX = g.addX + g.addW + 6.f;
    g.defW = 50.f;
    return g;
}

struct WheelMsg {
    float x         = 0.f;
    float y         = 0.f;
    int   direction = 0; // negative = up, positive = down
};

struct HeldScroll {
    ScrollBar bar;
    float     grab   = 0.f;
    int       target = 0; // 1 = listFirst, 2 = helpFirst
};

std::recursive_mutex mutex;

IClientInstance*               client = nullptr;
std::shared_ptr<AbstractScene> scene;
bool                           closing               = false;
float                          screenScale           = 1.f;
float                          displayedInverseScale = 0.f;
glm::vec2                      lastPointer{-1.f, -1.f};

ClientConfig         editingClient;
ServerGameplayConfig editingServer;

int                  activeNav = NavAll;
TextEdit             searchQuery;
bool                 searchFocused = false;
int                  listFirst     = 0;
int                  selectedRow   = -1;
bool                 keyboardTip   = false;
glm::vec2            tipPointer{-1.f, -1.f};
SettingsTableLayout  displayedLayout;

int                     editingNumberRow = -1;
NumberInput             numberInput;
bool                    numberDirty = false;
int                     captureDefIdx = -1;
int                     captureVisRow = -1;
bool                    resetArmed    = false;
std::unordered_set<int> expandedListDefs;
int                     editingListDefIdx  = -1;
int                     editingListItemIdx = -1;
int                     editingListVisRow  = -1;
TextEdit                listItemEdit;
std::string             listItemOriginal;
bool                    listItemIsNew = false;

std::vector<DisplayRow>  visibleRows;
int                      helpDescRow   = -1;
std::string              helpText;
float                    helpWrapWidth = -1.f;
std::vector<std::string> helpWrapped;
int                      helpFirst     = 0;

std::string footerStatus;
bool        footerStatusWarns = false;

std::optional<Click>  pendingClick;
std::vector<WheelMsg> pendingWheels;
std::vector<int>      pendingKeys;
bool                  pendingSearch  = false;
bool                  pendingClose   = false;
bool                  pendingRelease = false;
PressOrder            pressOrder;
std::optional<HeldScroll> heldScroll;

std::vector<int>  uiHeldKeys;
std::atomic<bool> openQueued{false};

HIDController* observedHid        = nullptr;
bool           textKeyboardOwned  = false;
bool           textKeyboardNumber = false;
int            textKeyboardRow    = -1;

std::array<ll::event::ListenerPtr, 4> listeners;
bool                                  textHooked       = false;
size_t                                clientListenerId = 0;
size_t                                serverListenerId = 0;

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return out;
}

bool containsCaseInsensitive(std::string_view hay, std::string_view needle) {
    if (needle.empty()) return true;
    return toLowerAscii(hay).find(toLowerAscii(needle)) != std::string::npos;
}

std::string clipboardText() {
    if (!OpenClipboard(nullptr)) return {};
    std::string out;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (auto const* ws = static_cast<wchar_t const*>(GlobalLock(h))) {
            int const bytes = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
            if (bytes > 1) {
                out.resize(static_cast<size_t>(bytes - 1));
                WideCharToMultiByte(CP_UTF8, 0, ws, -1, out.data(), bytes, nullptr, nullptr);
            }
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return out;
}

void copyClipboardText(std::string_view text) {
    if (!OpenClipboard(nullptr)) return;
    EmptyClipboard();
    int const wlen = text.empty()
                       ? 1
                       : MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (wlen > 0) {
        size_t const bytes = static_cast<size_t>(text.empty() ? 1 : (wlen + 1)) * sizeof(wchar_t);
        if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
            if (auto* dst = static_cast<wchar_t*>(GlobalLock(h))) {
                if (!text.empty()) {
                    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), dst, wlen);
                    dst[wlen] = L'\0';
                } else {
                    dst[0] = L'\0';
                }
                GlobalUnlock(h);
                SetClipboardData(CF_UNICODETEXT, h);
            } else {
                GlobalFree(h);
            }
        }
    }
    CloseClipboard();
}

bool isKeyHeldCode(int vk) { return (GetKeyState(vk) & 0x8000) != 0; }
bool heldCtrl() { return isKeyHeldCode(VK_CONTROL) || isKeyHeldCode(VK_LCONTROL) || isKeyHeldCode(VK_RCONTROL); }
bool heldShift() { return isKeyHeldCode(VK_SHIFT) || isKeyHeldCode(VK_LSHIFT) || isKeyHeldCode(VK_RSHIFT); }
unsigned currentMods() {
    return (isKeyHeldCode(VK_MENU) || isKeyHeldCode(VK_LMENU) || isKeyHeldCode(VK_RMENU) ? gun::unload::Alt : 0u)
         | (heldCtrl() ? gun::unload::Ctrl : 0u) | (heldShift() ? gun::unload::Shift : 0u);
}

bool isModifierKey(int vk) {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT || vk == VK_CONTROL || vk == VK_LCONTROL
        || vk == VK_RCONTROL || vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU;
}

void observeHeldKey(int vk, bool down) {
    if (!down) {
        std::erase(uiHeldKeys, vk);
    } else if (std::find(uiHeldKeys.begin(), uiHeldKeys.end(), vk) == uiHeldKeys.end()) {
        uiHeldKeys.push_back(vk);
    }
}

void seedOpenBindingHeld() {
    auto const kb = gun::unload::parseKey(config::clientConfig().openConfigKey)
                        .value_or(gun::unload::KeyBinding{'T', gun::unload::Alt});
    if (kb.key > 0 && isKeyHeldCode(kb.key)) {
        observeHeldKey(kb.key, true);
    }
}

bool ownsTop() { return client && scene && !closing && modal::isTop(*client, scene.get()); }

void setStatusMessage(std::string text) {
    footerStatus      = std::move(text);
    footerStatusWarns = true;
}

void setStatusInfo(std::string text) {
    footerStatus      = std::move(text);
    footerStatusWarns = false;
}

void clearStatus() { footerStatus.clear(); }

void releaseTextKeyboard() {
    if (!textKeyboardOwned) return;
    textKeyboardOwned  = false;
    textKeyboardNumber = false;
    textKeyboardRow    = -1;
    if (client) {
        auto& km = client->getKeyboardManager();
        km.disableKeyboard();
        km.releaseKeyboardOwnership();
    }
}

void syncTextKeyboard(float x, float y) {
    x *= screenScale;
    y *= screenScale;
    bool const wanted = !closing && captureDefIdx < 0
                     && (searchFocused || editingNumberRow >= 0 || editingListDefIdx >= 0);
    bool const number = (editingNumberRow >= 0);
    int const  rowKey = number ? editingNumberRow
                               : (editingListDefIdx >= 0 ? (10000 + editingListVisRow) : -1);
    if (textKeyboardOwned && (!wanted || number != textKeyboardNumber || rowKey != textKeyboardRow)) {
        releaseTextKeyboard();
    }
    if (!wanted || textKeyboardOwned || !client) return;

    auto& keyboard = client->getKeyboardManager();
    if (!keyboard.tryClaimKeyboardOwnership()) return;
    // Match amatouhake/Lamium: empty initial buffer, limitInput=true, numbersOnly=false,
    // isMultiline=false, position=Vec2{x, y}, controlHeight=20.0f. We own text and selection;
    // native keyboard supplies UTF-8/IME events (with 0x08 composition rewrites) via $handleTextChar.
    bool const enabled = keyboard.tryEnableKeyboard({}, number ? 24 : 128, true, false, false, Vec2{x, y}, 20.0f);
    if (!enabled) {
        keyboard.releaseKeyboardOwnership();
        return;
    }
    textKeyboardOwned  = true;
    textKeyboardNumber = number;
    textKeyboardRow    = rowKey;
}

std::optional<char> mapFallbackAscii(int keyCode, bool shift) {
    if (keyCode >= 'A' && keyCode <= 'Z') {
        return static_cast<char>(shift ? keyCode : (keyCode - 'A' + 'a'));
    }
    if (keyCode == '3' && shift) return '#';
    if (keyCode >= '0' && keyCode <= '9' && !shift) {
        return static_cast<char>(keyCode);
    }
    if (keyCode >= VK_NUMPAD0 && keyCode <= VK_NUMPAD9) {
        return static_cast<char>('0' + (keyCode - VK_NUMPAD0));
    }
    if (keyCode == VK_SPACE) return ' ';
    if (keyCode == VK_OEM_1) return shift ? ':' : ';';
    if (keyCode == VK_OEM_2 && !shift) return '/';
    if (keyCode == VK_OEM_PLUS) return shift ? '+' : '=';
    if (keyCode == VK_OEM_MINUS) return shift ? '_' : '-';
    if (keyCode == VK_OEM_PERIOD || keyCode == VK_DECIMAL) return '.';
    return std::nullopt;
}

std::string resolveLang(
    pack::GunPackRegistry const& packs,
    std::string const&           locale,
    std::string const&           key,
    std::string_view             fallback
) {
    if (!key.empty()) {
        auto s = packs.localize(key, locale);
        if (!s.empty() && s != key) return s;
    }
    return std::string(fallback);
}

std::string resolveLabel(SettingDef const& row, pack::GunPackRegistry const& packs, std::string const& locale) {
    return resolveLang(packs, locale, row.langKey, row.fallbackLabel);
}

std::string resolveDesc(SettingDef const& row, pack::GunPackRegistry const& packs, std::string const& locale) {
    if (row.kind != SettingDef::Kind::Keybind && !row.langKey.empty()) {
        auto const descKey = row.langKey + ".desc";
        auto       s       = packs.localize(descKey, locale);
        if (!s.empty() && s != descKey) return s;
    }
    return row.fallbackDesc;
}

std::string formatSettingNum(SettingDef const& def, double val) {
    return NumberInput::formatValue(val, def.decimals, def.kind == SettingDef::Kind::Int);
}

std::string formatBound(SettingDef const& def, double val) {
    if (def.kind == SettingDef::Kind::Int && val >= static_cast<double>(std::numeric_limits<int>::max())) {
        return "无上限";
    }
    return NumberInput::formatValue(val, def.decimals, def.kind == SettingDef::Kind::Int);
}

std::vector<std::string> splitKeyChord(std::string_view keyStr) {
    if (keyStr.empty() || keyStr == "Disabled") return {};
    std::vector<std::string> parts;
    size_t                   start = 0;
    while (start <= keyStr.size()) {
        size_t const plus = keyStr.find('+', start);
        std::string_view tok =
            (plus == std::string_view::npos) ? keyStr.substr(start) : keyStr.substr(start, plus - start);
        if (!tok.empty()) parts.emplace_back(tok);
        if (plus == std::string_view::npos) break;
        start = plus + 1;
    }
    return parts;
}

std::vector<int> conflictingDefIndices(int defIdx) {
    auto const& defs = allDefs();
    if (defIdx < 0 || defIdx >= static_cast<int>(defs.size())) return {};
    auto const& target = defs[static_cast<size_t>(defIdx)];
    if (target.kind != SettingDef::Kind::Keybind) return {};
    std::string const val = target.getStr(editingClient, editingServer);
    if (val.empty() || val == "Disabled") return {};
    auto const parsed = gun::unload::parseKey(val);
    if (!parsed) return {};

    std::vector<int> out;
    for (int i = 0; i < static_cast<int>(defs.size()); ++i) {
        if (i == defIdx || defs[static_cast<size_t>(i)].kind != SettingDef::Kind::Keybind) continue;
        std::string const& otherId = defs[static_cast<size_t>(i)].id;
        if ((target.id == "melee_key" && otherId == "zoom_key")
            || (target.id == "zoom_key" && otherId == "melee_key")) {
            continue;
        }
        std::string const otherVal = defs[static_cast<size_t>(i)].getStr(editingClient, editingServer);
        auto const        otherK   = gun::unload::parseKey(otherVal);
        if (otherK && otherK->key == parsed->key && otherK->modifiers == parsed->modifiers) {
            out.push_back(i);
        }
    }
    return out;
}

void rebuildVisibleRows(pack::GunPackRegistry const& packs, std::string const& locale, bool keepSelection) {
    int prevDef                              = -1;
    DisplayRow::RowKind prevRowKind          = DisplayRow::RowKind::Setting;
    int                 prevListIdx          = -1;
    if (keepSelection && selectedRow >= 0 && selectedRow < static_cast<int>(visibleRows.size())) {
        prevDef     = visibleRows[static_cast<size_t>(selectedRow)].defIndex;
        prevRowKind = visibleRows[static_cast<size_t>(selectedRow)].rowKind;
        prevListIdx = visibleRows[static_cast<size_t>(selectedRow)].listIndex;
    }

    auto const& defs     = allDefs();
    bool const  hotkeys  = (activeNav == NavHotkeys);
    bool const  filtering = !searchQuery.empty();
    visibleRows.clear();

    auto appendSettingWithChildren = [&](int i, int tab, SettingDef const& def) {
        visibleRows.push_back({DisplayRow::RowKind::Setting, false, i, tab, -1, {}});
        if (def.kind == SettingDef::Kind::StringList && expandedListDefs.count(i) && def.getList) {
            auto const items = def.getList(editingClient, editingServer);
            for (int idx = 0; idx < static_cast<int>(items.size()); ++idx) {
                visibleRows.push_back({DisplayRow::RowKind::ListItem, false, i, tab, idx, {}});
            }
            visibleRows.push_back({DisplayRow::RowKind::ListAdd, false, i, tab, -1, {}});
        }
    };

    if (hotkeys) {
        for (int i = 0; i < static_cast<int>(defs.size()); ++i) {
            if (defs[static_cast<size_t>(i)].kind != SettingDef::Kind::Keybind) continue;
            if (filtering) {
                auto const lbl = resolveLabel(defs[static_cast<size_t>(i)], packs, locale);
                auto const dsc = resolveDesc(defs[static_cast<size_t>(i)], packs, locale);
                auto const key = defs[static_cast<size_t>(i)].getStr(editingClient, editingServer);
                if (!containsCaseInsensitive(lbl, searchQuery.value())
                    && !containsCaseInsensitive(defs[static_cast<size_t>(i)].id, searchQuery.value())
                    && !containsCaseInsensitive(dsc, searchQuery.value())
                    && !containsCaseInsensitive(key, searchQuery.value())) {
                    continue;
                }
            }
            visibleRows.push_back({DisplayRow::RowKind::Setting, false, i, 0, -1, {}});
        }
    } else if (filtering || activeNav == NavAll) {
        int lastTab = -2;
        for (int i = 0; i < static_cast<int>(defs.size()); ++i) {
            auto const& def = defs[static_cast<size_t>(i)];
            if (filtering) {
                auto const lbl = resolveLabel(def, packs, locale);
                auto const dsc = resolveDesc(def, packs, locale);
                std::string key;
                if (def.kind == SettingDef::Kind::Keybind && def.getStr) {
                    key = def.getStr(editingClient, editingServer);
                }
                bool listHit = false;
                if (def.kind == SettingDef::Kind::StringList && def.getList) {
                    for (auto const& item : def.getList(editingClient, editingServer)) {
                        if (containsCaseInsensitive(item, searchQuery.value())) {
                            listHit = true;
                            break;
                        }
                    }
                }
                if (!containsCaseInsensitive(lbl, searchQuery.value())
                    && !containsCaseInsensitive(def.id, searchQuery.value())
                    && !containsCaseInsensitive(dsc, searchQuery.value())
                    && !listHit
                    && (key.empty() || !containsCaseInsensitive(key, searchQuery.value()))) {
                    continue;
                }
                appendSettingWithChildren(i, def.tab, def);
                continue;
            }
            if (def.tab < 0) continue;
            if (def.tab != lastTab) {
                lastTab         = def.tab;
                auto const& cat = Categories[static_cast<size_t>(def.tab)];
                visibleRows.push_back(
                    {DisplayRow::RowKind::Section, true, -1, def.tab, -1, resolveLang(packs, locale, cat.langKey, cat.label)}
                );
            }
            appendSettingWithChildren(i, def.tab, def);
        }
    } else {
        int const wantTab = activeNav - NavFirstCat;
        for (int i = 0; i < static_cast<int>(defs.size()); ++i) {
            if (defs[static_cast<size_t>(i)].tab == wantTab) {
                appendSettingWithChildren(i, wantTab, defs[static_cast<size_t>(i)]);
            }
        }
    }

    if (editingListDefIdx >= 0) {
        editingListVisRow = -1;
        for (int i = 0; i < static_cast<int>(visibleRows.size()); ++i) {
            if (visibleRows[static_cast<size_t>(i)].rowKind == DisplayRow::RowKind::ListItem
                && visibleRows[static_cast<size_t>(i)].defIndex == editingListDefIdx
                && visibleRows[static_cast<size_t>(i)].listIndex == editingListItemIdx) {
                editingListVisRow = i;
                break;
            }
        }
    }

    selectedRow = -1;
    if (prevDef >= 0) {
        for (int i = 0; i < static_cast<int>(visibleRows.size()); ++i) {
            auto const& r = visibleRows[static_cast<size_t>(i)];
            if (r.defIndex == prevDef && r.rowKind == prevRowKind && r.listIndex == prevListIdx) {
                selectedRow = i;
                break;
            }
        }
        if (selectedRow < 0) {
            for (int i = 0; i < static_cast<int>(visibleRows.size()); ++i) {
                if (visibleRows[static_cast<size_t>(i)].defIndex == prevDef) {
                    selectedRow = i;
                    break;
                }
            }
        }
    }
    if (selectedRow < 0) {
        for (int i = 0; i < static_cast<int>(visibleRows.size()); ++i) {
            if (!visibleRows[static_cast<size_t>(i)].isSection) {
                selectedRow = i;
                break;
            }
        }
    }
    listFirst = SettingsTableLayout::clampFirst(listFirst, static_cast<int>(visibleRows.size()), displayedLayout.visible);
}

int nextSelectableRow(int from, int step) {
    int const n = static_cast<int>(visibleRows.size());
    for (int r = from; r >= 0 && r < n; r += step) {
        if (!visibleRows[static_cast<size_t>(r)].isSection) return r;
    }
    return -1;
}

void moveSelection(int step) {
    int const n      = static_cast<int>(visibleRows.size());
    if (n <= 0) return;
    int target = (selectedRow >= 0 && selectedRow < n) ? (selectedRow + step) : (step > 0 ? 0 : n - 1);
    target     = std::clamp(target, 0, n - 1);
    int found  = nextSelectableRow(target, step > 0 ? 1 : -1);
    if (found < 0) found = nextSelectableRow(target, step > 0 ? -1 : 1);
    if (found >= 0) {
        selectedRow = found;
        listFirst   = SettingsTableLayout::reveal(listFirst, selectedRow, displayedLayout.visible);
    }
}

void commitClientConfig() {
    editingClient.clamp();
    config::setClientConfig(editingClient, true);
}

void commitServerConfig() {
    if (!config::clientCanEditServerConfig()) {
        setStatusMessage("仅管理员可修改服务器配置（只读模式）");
        return;
    }
    if (!net::ServerConfigUpdatePacket::canSendToServer()) {
        editingServer = config::activeServerConfig();
        setStatusMessage("未连接到服务端，无法保存服务器配置");
        return;
    }
    editingServer.clamp();
    net::ServerConfigUpdatePacket{model::config::encodeJson(editingServer)}.sendToServer();
}

void commitDef(SettingDef const& def) {
    if (def.isServer) commitServerConfig();
    else commitClientConfig();
}

void applyNumericStep(SettingDef const& def, int dir, bool bigStep) {
    if (def.isServer && !config::clientCanEditServerConfig()) {
        setStatusMessage("仅管理员可修改服务器配置（只读模式）");
        return;
    }
    double const prev = def.getNum(editingClient, editingServer);
    double const mul  = bigStep ? 10.0 : 1.0;
    double const next = std::clamp(prev + static_cast<double>(dir) * def.stepVal * mul, def.minVal, def.maxVal);
    def.setNum(editingClient, editingServer, next);
    if (std::abs(def.getNum(editingClient, editingServer) - prev) > 1e-9) {
        commitDef(def);
    }
    clearStatus();
}

void applyCrosshairStep(SettingDef const& def, int dir) {
    auto const  cur = model::hud::crosshairType(def.getStr(editingClient, editingServer));
    size_t      idx = 0;
    for (size_t c = 0; c < model::hud::Crosshairs.size(); ++c) {
        if (model::hud::Crosshairs[c] == cur) {
            idx = c;
            break;
        }
    }
    size_t const n    = model::hud::Crosshairs.size();
    size_t const next = (idx + static_cast<size_t>((dir % static_cast<int>(n) + static_cast<int>(n)) % static_cast<int>(n))) % n;
    def.setStr(editingClient, editingServer, std::string(model::hud::Crosshairs[next]));
    commitDef(def);
    clearStatus();
}

void beginNumberEdit(int visRow, SettingDef const& def) {
    if (def.isServer && !config::clientCanEditServerConfig()) {
        setStatusMessage("仅管理员可修改服务器配置（只读模式）");
        return;
    }
    editingNumberRow = visRow;
    numberInput.begin(def.getNum(editingClient, editingServer), def.decimals, def.kind == SettingDef::Kind::Int);
    numberDirty = false;
    clearStatus();
}

void applyNumberEdit(bool clampOnFinish) {
    if (editingNumberRow < 0 || editingNumberRow >= static_cast<int>(visibleRows.size())) return;
    int const defIdx = visibleRows[static_cast<size_t>(editingNumberRow)].defIndex;
    if (defIdx < 0) return;
    auto const& def = allDefs()[static_cast<size_t>(defIdx)];
    if (def.isServer && !config::clientCanEditServerConfig()) return;

    auto val = clampOnFinish ? numberInput.committed(def.minVal, def.maxVal) : numberInput.parsed(def.minVal, def.maxVal);
    if (!val) {
        if (!clampOnFinish) {
            setStatusMessage(fmt::format(
                "输入范围需在 {} ~ {} 之间", formatBound(def, def.minVal), formatBound(def, def.maxVal)
            ));
        }
        return;
    }
    clearStatus();
    double const prev = def.getNum(editingClient, editingServer);
    def.setNum(editingClient, editingServer, *val);
    if (std::abs(def.getNum(editingClient, editingServer) - prev) > 1e-9) {
        commitDef(def);
    }
}

void finishNumberEdit() {
    if (editingNumberRow < 0) return;
    applyNumberEdit(true);
    editingNumberRow = -1;
    numberDirty      = false;
    clearStatus();
    releaseTextKeyboard();
}

void cancelNumberEdit() {
    if (editingNumberRow < 0) return;
    numberInput.restore();
    applyNumberEdit(true);
    editingNumberRow = -1;
    numberDirty      = false;
    clearStatus();
    releaseTextKeyboard();
}

void cancelKeyCapture() {
    captureDefIdx = -1;
    captureVisRow = -1;
    clearStatus();
}

void clearListItemEditState() {
    editingListDefIdx  = -1;
    editingListItemIdx = -1;
    editingListVisRow  = -1;
    listItemEdit.clear();
    listItemOriginal.clear();
    listItemIsNew = false;
}

void beginListItemEdit(int defIdx, int itemIdx, int visRow, bool isNew) {
    auto const& defs = allDefs();
    if (defIdx < 0 || defIdx >= static_cast<int>(defs.size())) return;
    auto const& def = defs[static_cast<size_t>(defIdx)];
    if (def.kind != SettingDef::Kind::StringList || !def.getList) return;
    if (def.isServer && !config::clientCanEditServerConfig()) {
        setStatusMessage("仅管理员可修改服务器配置（只读模式）");
        return;
    }
    auto const items = def.getList(editingClient, editingServer);
    if (itemIdx < 0 || itemIdx >= static_cast<int>(items.size())) return;
    editingListDefIdx  = defIdx;
    editingListItemIdx = itemIdx;
    editingListVisRow  = visRow;
    listItemOriginal   = items[static_cast<size_t>(itemIdx)];
    listItemIsNew      = isNew;
    listItemEdit.set(listItemOriginal);
    clearStatus();
}

void finishListItemEdit(pack::GunPackRegistry const* packs, std::string const* locale) {
    if (editingListDefIdx < 0) return;
    int const         defIdx  = editingListDefIdx;
    int const         itemIdx = editingListItemIdx;
    std::string const trimmed = model::settings_ui::trimListToken(listItemEdit.value());
    clearListItemEditState();
    releaseTextKeyboard();

    auto const& defs = allDefs();
    if (defIdx >= 0 && defIdx < static_cast<int>(defs.size())) {
        auto const& def = defs[static_cast<size_t>(defIdx)];
        if (def.kind == SettingDef::Kind::StringList && def.getList && def.setList
            && !(def.isServer && !config::clientCanEditServerConfig())) {
            auto items = def.getList(editingClient, editingServer);
            if (itemIdx >= 0 && itemIdx < static_cast<int>(items.size())) {
                bool changed = false;
                if (trimmed.empty()) {
                    items.erase(items.begin() + itemIdx);
                    changed = true;
                } else if (items[static_cast<size_t>(itemIdx)] != trimmed) {
                    items[static_cast<size_t>(itemIdx)] = trimmed;
                    changed                             = true;
                }
                if (changed) {
                    def.setList(editingClient, editingServer, items);
                    commitDef(def);
                }
            }
        }
    }
    if (packs && locale) {
        rebuildVisibleRows(*packs, *locale, true);
    }
}

void cancelListItemEdit(pack::GunPackRegistry const* packs, std::string const* locale) {
    if (editingListDefIdx < 0) return;
    int const  defIdx  = editingListDefIdx;
    int const  itemIdx = editingListItemIdx;
    bool const wasNew  = listItemIsNew;
    clearListItemEditState();
    releaseTextKeyboard();

    if (wasNew) {
        auto const& defs = allDefs();
        if (defIdx >= 0 && defIdx < static_cast<int>(defs.size())) {
            auto const& def = defs[static_cast<size_t>(defIdx)];
            if (def.kind == SettingDef::Kind::StringList && def.getList && def.setList) {
                auto items = def.getList(editingClient, editingServer);
                if (itemIdx >= 0 && itemIdx < static_cast<int>(items.size())) {
                    items.erase(items.begin() + itemIdx);
                    def.setList(editingClient, editingServer, items);
                }
            }
        }
    }
    if (packs && locale) {
        rebuildVisibleRows(*packs, *locale, true);
    }
}

void deleteListItem(
    int                          defIdx,
    int                          itemIdx,
    pack::GunPackRegistry const& packs,
    std::string const&           locale
) {
    auto const& defs = allDefs();
    if (defIdx < 0 || defIdx >= static_cast<int>(defs.size())) return;
    auto const& def = defs[static_cast<size_t>(defIdx)];
    if (def.isServer && !config::clientCanEditServerConfig()) {
        setStatusMessage("仅管理员可修改服务器配置（只读模式）");
        return;
    }
    if (editingListDefIdx == defIdx && editingListItemIdx == itemIdx) {
        clearListItemEditState();
        releaseTextKeyboard();
    } else if (editingListDefIdx == defIdx && editingListItemIdx > itemIdx) {
        --editingListItemIdx;
    }
    if (def.kind == SettingDef::Kind::StringList && def.getList && def.setList) {
        auto items = def.getList(editingClient, editingServer);
        if (itemIdx >= 0 && itemIdx < static_cast<int>(items.size())) {
            items.erase(items.begin() + itemIdx);
            def.setList(editingClient, editingServer, items);
            commitDef(def);
        }
    }
    rebuildVisibleRows(packs, locale, true);
}

void addAndEditListItem(int defIdx, pack::GunPackRegistry const& packs, std::string const& locale) {
    auto const& defs = allDefs();
    if (defIdx < 0 || defIdx >= static_cast<int>(defs.size())) return;
    auto const& def = defs[static_cast<size_t>(defIdx)];
    if (def.isServer && !config::clientCanEditServerConfig()) {
        setStatusMessage("仅管理员可修改服务器配置（只读模式）");
        return;
    }
    if (def.kind != SettingDef::Kind::StringList || !def.getList || !def.setList) return;
    finishListItemEdit(&packs, &locale);
    expandedListDefs.insert(defIdx);
    auto items = def.getList(editingClient, editingServer);
    int const newIdx = static_cast<int>(items.size());
    items.emplace_back();
    def.setList(editingClient, editingServer, items);
    editingListDefIdx  = defIdx;
    editingListItemIdx = newIdx;
    editingListVisRow  = -1;
    listItemOriginal.clear();
    listItemIsNew = true;
    listItemEdit.clear();
    rebuildVisibleRows(packs, locale, false);
    if (editingListVisRow >= 0) {
        selectedRow = editingListVisRow;
        listFirst   = SettingsTableLayout::reveal(listFirst, selectedRow, displayedLayout.visible);
    }
    clearStatus();
}

enum class ResetScope { None, All, Category, Keys };
ResetScope currentResetScope() {
    if (activeNav == NavHotkeys) return ResetScope::Keys;
    if (!searchQuery.empty()) return ResetScope::None;
    if (activeNav == NavAll) return ResetScope::All;
    if (activeNav >= NavFirstCat && activeNav < NavHotkeys) {
        if (Categories[static_cast<size_t>(activeNav - NavFirstCat)].isServer && !config::clientCanEditServerConfig()) {
            return ResetScope::None;
        }
        return ResetScope::Category;
    }
    return ResetScope::None;
}

void applyReset(ResetScope scope) {
    clearListItemEditState();
    releaseTextKeyboard();
    bool const canSrv = config::clientCanEditServerConfig();
    bool changedClient = false;
    bool changedServer = false;
    auto const& defs   = allDefs();
    for (auto const& def : defs) {
        if (!def.resetDefault) continue;
        if (scope == ResetScope::Keys && def.kind != SettingDef::Kind::Keybind) continue;
        if (scope == ResetScope::Category && def.tab != activeNav - NavFirstCat) continue;
        if (scope == ResetScope::All && def.tab < 0) continue;
        if (def.isServer && !canSrv) continue;
        def.resetDefault(editingClient, editingServer);
        if (def.isServer) changedServer = true;
        else changedClient = true;
    }
    if (changedClient) commitClientConfig();
    if (changedServer) commitServerConfig();
    if (scope == ResetScope::Category && Categories[static_cast<size_t>(activeNav - NavFirstCat)].isServer && !canSrv) {
        setStatusMessage("仅管理员可重置服务器配置");
    } else if (scope == ResetScope::All && !canSrv) {
        setStatusInfo("已重置客户端配置（服务器配置需管理员权限）");
    } else {
        setStatusInfo("已重置为默认值");
    }
}

void openGunPackFolder() {
    auto dir = TaczMod::getInstance().gunPackDir();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    auto wide = dir.wstring();
    auto res  = ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<intptr_t>(res) <= 32) {
        setStatusMessage("打开枪包目录失败");
    } else {
        setStatusInfo("已打开枪包目录");
    }
}

void clearState() {
    releaseTextKeyboard();
    scene.reset();
    client                = nullptr;
    closing               = false;
    screenScale           = 1.f;
    displayedInverseScale = 0.f;
    searchQuery.clear();
    searchFocused    = false;
    listFirst        = 0;
    selectedRow      = -1;
    keyboardTip      = false;
    editingNumberRow = -1;
    numberDirty      = false;
    captureDefIdx    = -1;
    captureVisRow    = -1;
    resetArmed       = false;
    expandedListDefs.clear();
    clearListItemEditState();
    helpDescRow      = -1;
    helpText.clear();
    helpWrapWidth = -1.f;
    helpWrapped.clear();
    helpFirst = 0;
    footerStatus.clear();
    pendingClick.reset();
    pendingWheels.clear();
    pendingKeys.clear();
    pendingSearch  = false;
    pendingClose   = false;
    pendingRelease = false;
    pressOrder.clear();
    heldScroll.reset();
    uiHeldKeys.clear();
}

void onModalPopped() {
    std::lock_guard lock(mutex);
    clearState();
}

void closeModal() {
    resetArmed = false;
    cancelKeyCapture();
    finishNumberEdit();
    finishListItemEdit(nullptr, nullptr);
    releaseTextKeyboard();
    if (ownsTop()) {
        closing = true;
        modal::scheduleClose(*client, scene.get());
    }
}

void selectNavTab(
    int                          navIdx,
    pack::GunPackRegistry const& packs,
    std::string const&           locale
) {
    if (navIdx == NavPackFolder) {
        refit::sounds::click();
        openGunPackFolder();
        return;
    }
    if (navIdx < 0 || navIdx >= NavHotkeys + 1) return;
    refit::sounds::click();
    finishNumberEdit();
    finishListItemEdit(nullptr, nullptr);
    cancelKeyCapture();
    resetArmed    = false;
    searchFocused = false;
    releaseTextKeyboard();
    searchQuery.clear();
    activeNav = navIdx;
    listFirst = 0;
    clearStatus();
    rebuildVisibleRows(packs, locale, false);
}

std::string buildDescription(
    int                          visRow,
    pack::GunPackRegistry const& packs,
    std::string const&           locale,
    bool                         canEditServer
) {
    if (captureDefIdx >= 0 && captureDefIdx < static_cast<int>(allDefs().size())) {
        auto const& def = allDefs()[static_cast<size_t>(captureDefIdx)];
        return resolveLabel(def, packs, locale) + " — 按下新的按键或组合键，点击右侧 [清除]/[重置]/[取消]";
    }
    if (resetArmed) {
        auto scope = currentResetScope();
        if (scope == ResetScope::Keys) return "再次点击 [确认重置?] 将所有热键恢复默认。";
        if (scope == ResetScope::All) return "再次点击 [确认重置?] 将当前有权限的设置恢复默认。";
        return "再次点击 [确认重置?] 将本分类设置恢复默认。";
    }
    if (visRow < 0 || visRow >= static_cast<int>(visibleRows.size())) {
        return !searchQuery.empty() ? ("未找到匹配 \"" + searchQuery.value() + "\" 的设置项") : std::string{};
    }
    int const defIdx = visibleRows[static_cast<size_t>(visRow)].defIndex;
    if (defIdx < 0) return {};
    auto const& def = allDefs()[static_cast<size_t>(defIdx)];
    std::string out = resolveDesc(def, packs, locale);
    if (def.kind == SettingDef::Kind::Int || def.kind == SettingDef::Kind::Double) {
        out += "\n范围: " + formatBound(def, def.minVal) + " ~ " + formatBound(def, def.maxVal) + " | 默认: "
             + NumberInput::formatValue(
                   def.getNum(ClientConfig{}, ServerGameplayConfig{}), def.decimals, def.kind == SettingDef::Kind::Int
             );
    } else if (def.kind == SettingDef::Kind::Keybind) {
        out += "\n默认快捷键: " + def.defaultKey + (def.allowDisable ? "（支持清除/禁用）" : "");
    } else if (def.kind == SettingDef::Kind::StringList && def.getList) {
        auto const items = def.getList(editingClient, editingServer);
        out += "\n当前条目 (" + std::to_string(items.size()) + "): " + model::settings_ui::formatListSummary(items);
    }
    if (def.isServer) {
        out += canEditServer ? " | [服务器配置: 管理员实时同步]" : " | [服务器配置: 仅管理员可修改]";
    }
    return out;
}

std::string buildHintLine(int visRow) {
    if (!footerStatus.empty()) return footerStatus;
    if (captureDefIdx >= 0) return "按键录制中：按下新按键（支持 Ctrl/Alt/Shift），Esc 取消，Delete 清除/还原";
    if (searchFocused) return "输入关键词筛选设置项 | Esc 退出搜索 | Down 选中第一项";
    if (editingNumberRow >= 0) return "输入数字后按 Enter 确认，或 Esc 还原原值";
    if (editingListDefIdx >= 0) return "输入方块/实体 ID 或 #标签 后按 Enter 保存，留空 Enter 删除，Esc 取消";
    if (visRow >= 0 && visRow < static_cast<int>(visibleRows.size())) {
        auto const& vrow   = visibleRows[static_cast<size_t>(visRow)];
        int const   defIdx = vrow.defIndex;
        if (defIdx >= 0) {
            auto const kind = allDefs()[static_cast<size_t>(defIdx)].kind;
            if (vrow.rowKind == DisplayRow::RowKind::ListItem) {
                return "点击文本框编辑条目 | 点击右侧 [×] 或按 Delete 删除条目";
            }
            if (vrow.rowKind == DisplayRow::RowKind::ListAdd) {
                return "点击 [+ 添加条目] 新增一项，或点击 [恢复默认] 还原默认列表";
            }
            if (kind == SettingDef::Kind::StringList) {
                return "点击展开或收起列表，在子行内新增、编辑或删除条目";
            }
            if (kind == SettingDef::Kind::Int || kind == SettingDef::Kind::Double) {
                return "点击右侧输入框直接输入数值 | 左/右方向键微调（按住 Shift 10 倍）";
            }
            if (kind == SettingDef::Kind::Keybind) {
                return "点击右侧键帽录制新按键 | 悬停冲突键帽查看冲突项";
            }
        }
    }
    return "Ctrl+F 搜索 | Tab 切换分类 | 滚轮滚动 | 所有修改实时生效并保存";
}

void processKeyQueue(
    pack::GunPackRegistry const& packs,
    std::string const&           locale,
    bool                         canEditServer
) {
    auto const& defs = allDefs();
    for (int key : std::exchange(pendingKeys, {})) {
        if (captureDefIdx >= 0 && captureDefIdx < static_cast<int>(defs.size())) {
            if (key == VK_ESCAPE) {
                cancelKeyCapture();
                continue;
            }
            if (isModifierKey(key)) continue;
            auto const& def = defs[static_cast<size_t>(captureDefIdx)];
            if (key == VK_DELETE || key == VK_BACK) {
                def.setStr(editingClient, editingServer, def.allowDisable ? std::string{"Disabled"} : def.defaultKey);
                commitDef(def);
                refit::sounds::click();
                cancelKeyCapture();
                rebuildVisibleRows(packs, locale, true);
                continue;
            }
            gun::unload::KeyBinding kb{key, currentMods()};
            auto                    txt = kb.text();
            if (!txt.empty() && gun::unload::parseKey(txt)) {
                def.setStr(editingClient, editingServer, txt);
                commitDef(def);
                refit::sounds::click();
                cancelKeyCapture();
                rebuildVisibleRows(packs, locale, true);
            } else {
                setStatusMessage("不支持的按键组合");
            }
            continue;
        }

        if (editingNumberRow >= 0) {
            if (key == VK_RETURN || key == VK_TAB) {
                refit::sounds::click();
                finishNumberEdit();
            } else if (key == VK_ESCAPE) {
                cancelNumberEdit();
            } else if (key == VK_BACK) {
                if (numberInput.backspace()) {
                    numberDirty = true;
                }
            } else if (key == VK_DELETE) {
                if (numberInput.erase()) {
                    numberDirty = true;
                }
            } else if (key == VK_LEFT) {
                numberInput.left(heldCtrl());
            } else if (key == VK_RIGHT) {
                numberInput.right(heldCtrl());
            } else if (key == VK_HOME) {
                numberInput.home();
            } else if (key == VK_END) {
                numberInput.end();
            } else if (!textKeyboardOwned) {
                if (numberInput.digitKey(key)) numberDirty = true;
            }
            continue;
        }

        if (editingListDefIdx >= 0) {
            if (key == VK_RETURN || key == VK_TAB) {
                refit::sounds::click();
                finishListItemEdit(&packs, &locale);
            } else if (key == VK_ESCAPE) {
                cancelListItemEdit(&packs, &locale);
            } else if (key == VK_BACK) {
                listItemEdit.backspace();
            } else if (key == VK_DELETE) {
                listItemEdit.erase();
            } else if (key == VK_LEFT) {
                listItemEdit.left(heldCtrl());
            } else if (key == VK_RIGHT) {
                listItemEdit.right(heldCtrl());
            } else if (key == VK_HOME) {
                listItemEdit.home();
            } else if (key == VK_END) {
                listItemEdit.end();
            } else if (!textKeyboardOwned) {
                if (auto ch = mapFallbackAscii(key, heldShift())) {
                    listItemEdit.type(std::string_view(&*ch, 1), 128);
                }
            }
            continue;
        }

        if (searchFocused) {
            if (key == VK_ESCAPE) {
                searchFocused = false;
                releaseTextKeyboard();
            } else if (key == VK_RETURN || key == VK_TAB || key == VK_DOWN) {
                searchFocused = false;
                releaseTextKeyboard();
                selectedRow = nextSelectableRow(0, 1);
                listFirst   = 0;
            } else if (key == VK_BACK) {
                if (searchQuery.backspace()) {
                    listFirst = 0;
                    rebuildVisibleRows(packs, locale, false);
                }
            } else if (key == VK_DELETE) {
                if (searchQuery.erase()) {
                    listFirst = 0;
                    rebuildVisibleRows(packs, locale, false);
                }
            } else if (key == VK_LEFT) {
                searchQuery.left(heldCtrl());
            } else if (key == VK_RIGHT) {
                searchQuery.right(heldCtrl());
            } else if (key == VK_HOME) {
                searchQuery.home();
            } else if (key == VK_END) {
                searchQuery.end();
            } else if (!textKeyboardOwned) {
                if (auto ch = mapFallbackAscii(key, heldShift())) {
                    if (searchQuery.type(std::string_view(&*ch, 1), 128)) {
                        listFirst = 0;
                        rebuildVisibleRows(packs, locale, false);
                    }
                }
            }
            continue;
        }

        int const page = std::max(1, displayedLayout.visible - 1);
        switch (key) {
        case VK_ESCAPE:
            if (!searchQuery.empty()) {
                searchQuery.clear();
                listFirst = 0;
                rebuildVisibleRows(packs, locale, false);
            } else {
                closeModal();
                return;
            }
            break;
        case VK_UP:
            moveSelection(-1);
            keyboardTip = true;
            break;
        case VK_DOWN:
            moveSelection(1);
            keyboardTip = true;
            break;
        case VK_PRIOR:
            moveSelection(-page);
            keyboardTip = true;
            break;
        case VK_NEXT:
            moveSelection(page);
            keyboardTip = true;
            break;
        case VK_HOME:
            selectedRow = -1;
            moveSelection(1);
            keyboardTip = true;
            break;
        case VK_END:
            selectedRow = static_cast<int>(visibleRows.size());
            moveSelection(-1);
            keyboardTip = true;
            break;
        case VK_TAB: {
            int const totalTabs = NavHotkeys + 1;
            int const nextTab   = (activeNav + (heldShift() ? totalTabs - 1 : 1)) % totalTabs;
            selectNavTab(nextTab, packs, locale);
            break;
        }
        case VK_LEFT:
        case VK_RIGHT: {
            if (selectedRow >= 0 && selectedRow < static_cast<int>(visibleRows.size())) {
                auto const& vrow   = visibleRows[static_cast<size_t>(selectedRow)];
                int const   defIdx = vrow.defIndex;
                if (defIdx >= 0 && vrow.rowKind == DisplayRow::RowKind::Setting) {
                    auto const& def = defs[static_cast<size_t>(defIdx)];
                    int const   dir = (key == VK_RIGHT) ? 1 : -1;
                    if (def.kind == SettingDef::Kind::Int || def.kind == SettingDef::Kind::Double) {
                        refit::sounds::click();
                        applyNumericStep(def, dir, heldShift());
                    } else if (def.kind == SettingDef::Kind::Crosshair) {
                        refit::sounds::click();
                        applyCrosshairStep(def, dir);
                    } else if (def.kind == SettingDef::Kind::Bool && !(def.isServer && !canEditServer)) {
                        refit::sounds::click();
                        def.setBool(editingClient, editingServer, !def.getBool(editingClient, editingServer));
                        commitDef(def);
                    } else if (def.kind == SettingDef::Kind::StringList) {
                        refit::sounds::click();
                        if (dir > 0) expandedListDefs.insert(defIdx);
                        else expandedListDefs.erase(defIdx);
                        rebuildVisibleRows(packs, locale, true);
                    }
                }
            }
            break;
        }
        case VK_DELETE: {
            if (selectedRow >= 0 && selectedRow < static_cast<int>(visibleRows.size())) {
                auto const& vrow = visibleRows[static_cast<size_t>(selectedRow)];
                if (vrow.rowKind == DisplayRow::RowKind::ListItem && vrow.defIndex >= 0 && vrow.listIndex >= 0) {
                    refit::sounds::click();
                    deleteListItem(vrow.defIndex, vrow.listIndex, packs, locale);
                }
            }
            break;
        }
        case VK_RETURN:
        case VK_SPACE: {
            if (selectedRow >= 0 && selectedRow < static_cast<int>(visibleRows.size())) {
                auto const& vrow   = visibleRows[static_cast<size_t>(selectedRow)];
                int const   defIdx = vrow.defIndex;
                if (defIdx >= 0) {
                    auto const& def = defs[static_cast<size_t>(defIdx)];
                    if (vrow.rowKind == DisplayRow::RowKind::ListItem) {
                        if (key == VK_RETURN && vrow.listIndex >= 0) {
                            refit::sounds::click();
                            beginListItemEdit(defIdx, vrow.listIndex, selectedRow, false);
                        }
                    } else if (vrow.rowKind == DisplayRow::RowKind::ListAdd) {
                        if (key == VK_RETURN) {
                            refit::sounds::click();
                            addAndEditListItem(defIdx, packs, locale);
                        }
                    } else if (def.kind == SettingDef::Kind::StringList) {
                        refit::sounds::click();
                        if (!expandedListDefs.insert(defIdx).second) {
                            expandedListDefs.erase(defIdx);
                        }
                        rebuildVisibleRows(packs, locale, true);
                    } else if (def.kind == SettingDef::Kind::Bool) {
                        if (def.isServer && !canEditServer) {
                            setStatusMessage("仅管理员可修改服务器配置（只读模式）");
                        } else {
                            refit::sounds::click();
                            def.setBool(editingClient, editingServer, !def.getBool(editingClient, editingServer));
                            commitDef(def);
                        }
                    } else if (def.kind == SettingDef::Kind::Crosshair) {
                        refit::sounds::click();
                        applyCrosshairStep(def, 1);
                    } else if (def.kind == SettingDef::Kind::Keybind) {
                        refit::sounds::click();
                        captureDefIdx = defIdx;
                        captureVisRow = selectedRow;
                        clearStatus();
                    } else if (key == VK_RETURN && (def.kind == SettingDef::Kind::Int || def.kind == SettingDef::Kind::Double)) {
                        refit::sounds::click();
                        beginNumberEdit(selectedRow, def);
                    }
                }
            }
            break;
        }
        default:
            break;
        }
    }
}

void handleClick(
    Click const&                 click,
    SettingsTableLayout const&   t,
    pack::GunPackRegistry const& packs,
    std::string const&           locale,
    bool                         canEditServer
) {
    if (!click.right && t.onListScrollbar(click.x, click.y)) {
        ScrollBar const bar = t.listBar();
        if (bar.scrolls()) {
            float const grab = bar.grabAt(click.y);
            listFirst = SettingsTableLayout::clampFirst(
                static_cast<int>(std::lround(bar.posAt(click.y, grab))),
                static_cast<int>(visibleRows.size()),
                t.visible
            );
            heldScroll = HeldScroll{bar, grab, 1};
        }
        return;
    }
    if (!click.right && t.onDescriptionScrollbar(click.x, click.y, static_cast<int>(helpWrapped.size()))) {
        ScrollBar const bar = t.descriptionBar(static_cast<int>(helpWrapped.size()), helpFirst);
        if (bar.scrolls()) {
            float const grab = bar.grabAt(click.y);
            helpFirst = SettingsTableLayout::clampFirst(
                static_cast<int>(std::lround(bar.posAt(click.y, grab))),
                static_cast<int>(helpWrapped.size()),
                SettingsTableLayout::descriptionLines
            );
            heldScroll = HeldScroll{bar, grab, 2};
        }
        return;
    }

    auto const& defs     = allDefs();
    bool const  hotkeys  = (activeNav == NavHotkeys);
    auto const  scope    = (captureDefIdx >= 0) ? ResetScope::None : currentResetScope();
    bool const  headHit  = (scope != ResetScope::None) && t.headAction(click.x, click.y, hotkeys);
    if (!headHit || click.right) resetArmed = false;
    if (headHit && !click.right) {
        refit::sounds::click();
        finishNumberEdit();
        if (!resetArmed) {
            resetArmed = true;
        } else {
            resetArmed = false;
            applyReset(scope);
            rebuildVisibleRows(packs, locale, true);
        }
        return;
    }

    auto hit = t.hit(click.x, click.y, NavCount);
    if (editingNumberRow >= 0 && (hit.zone != Zone::Row || hit.index != editingNumberRow)) {
        finishNumberEdit();
    }
    if (editingListDefIdx >= 0 && (hit.zone != Zone::Row || hit.index != editingListVisRow)) {
        int const    prevVis   = editingListVisRow;
        size_t const prevCount = visibleRows.size();
        finishListItemEdit(&packs, &locale);
        if (hit.zone == Zone::Row && visibleRows.size() < prevCount && hit.index > prevVis) {
            --hit.index;
        }
        if (hit.zone == Zone::Row && (hit.index < 0 || hit.index >= static_cast<int>(visibleRows.size()))) {
            return;
        }
    }

    if (captureDefIdx >= 0) {
        if (!click.right && captureVisRow >= 0) {
            auto const& def      = defs[static_cast<size_t>(captureDefIdx)];
            int const   btnCount = def.allowDisable ? 3 : 2;
            int const   btn      = t.captureButton(click.x, click.y, t.rowY(captureVisRow), btnCount);
            if (btn >= 0) {
                refit::sounds::click();
                int const logical = def.allowDisable ? btn : (btn + 1); // 0=Clear, 1=Reset, 2=Cancel
                if (logical == 0) {
                    def.setStr(editingClient, editingServer, "Disabled");
                    commitDef(def);
                } else if (logical == 1) {
                    def.setStr(editingClient, editingServer, def.defaultKey);
                    commitDef(def);
                }
                cancelKeyCapture();
                rebuildVisibleRows(packs, locale, true);
                return;
            }
        }
        cancelKeyCapture();
        return;
    }

    if (click.right && hit.zone != Zone::Row) return;

    switch (hit.zone) {
    case Zone::Close:
        refit::sounds::click();
        closeModal();
        return;
    case Zone::Search:
        searchFocused = true;
        return;
    case Zone::Version:
        copyClipboardText(std::string("TaCZ Bedrock v") + TACZ_VERSION);
        setStatusInfo("已复制版本号");
        return;
    case Zone::Nav:
        selectNavTab(hit.index, packs, locale);
        return;
    case Zone::Row:
        break;
    default:
        searchFocused = false;
        return;
    }

    searchFocused = false;
    keyboardTip   = false;
    if (hit.index < 0 || hit.index >= static_cast<int>(visibleRows.size())) return;
    auto const& vrow = visibleRows[static_cast<size_t>(hit.index)];
    if (vrow.isSection || vrow.defIndex < 0) return;

    selectedRow     = hit.index;
    auto const& def = defs[static_cast<size_t>(vrow.defIndex)];
    bool const  ro  = def.isServer && !canEditServer;

    if (vrow.rowKind == DisplayRow::RowKind::ListItem) {
        if (click.right) return;
        auto const li = listItemGeometry(t);
        if (click.x >= li.delX && click.x < li.delX + li.delW) {
            refit::sounds::click();
            deleteListItem(vrow.defIndex, vrow.listIndex, packs, locale);
        } else if (click.x >= li.boxX && click.x < li.delX - 2.f && vrow.listIndex >= 0) {
            if (editingListDefIdx == vrow.defIndex && editingListItemIdx == vrow.listIndex) {
                // Keep focus inside the item text box.
            } else {
                refit::sounds::click();
                beginListItemEdit(vrow.defIndex, vrow.listIndex, hit.index, false);
            }
        }
        return;
    }

    if (vrow.rowKind == DisplayRow::RowKind::ListAdd) {
        if (click.right) return;
        auto const la = listAddGeometry(t);
        if (click.x >= la.addX && click.x < la.addX + la.addW) {
            refit::sounds::click();
            addAndEditListItem(vrow.defIndex, packs, locale);
        } else if (click.x >= la.defX && click.x < la.defX + la.defW) {
            if (ro) {
                setStatusMessage("仅管理员可修改服务器配置（只读模式）");
                return;
            }
            refit::sounds::click();
            if (def.resetDefault) {
                def.resetDefault(editingClient, editingServer);
                commitDef(def);
                setStatusInfo("已恢复该列表默认条目");
                rebuildVisibleRows(packs, locale, true);
            }
        }
        return;
    }

    if (def.kind == SettingDef::Kind::StringList) {
        refit::sounds::click();
        if (!expandedListDefs.insert(vrow.defIndex).second) {
            expandedListDefs.erase(vrow.defIndex);
        }
        rebuildVisibleRows(packs, locale, true);
        return;
    }

    if (click.right) {
        if (ro) {
            setStatusMessage("仅管理员可修改服务器配置（只读模式）");
            return;
        }
        refit::sounds::click();
        if (def.kind == SettingDef::Kind::Bool) {
            def.setBool(editingClient, editingServer, !def.getBool(editingClient, editingServer));
            commitDef(def);
        } else if (def.kind == SettingDef::Kind::Int || def.kind == SettingDef::Kind::Double) {
            applyNumericStep(def, -1, heldShift());
        } else if (def.kind == SettingDef::Kind::Crosshair) {
            applyCrosshairStep(def, -1);
        }
        return;
    }

    if (def.kind == SettingDef::Kind::Bool) {
        if (hit.column != Column::Name || !ro) {
            if (ro) {
                setStatusMessage("仅管理员可修改服务器配置（只读模式）");
                return;
            }
            refit::sounds::click();
            def.setBool(editingClient, editingServer, !def.getBool(editingClient, editingServer));
            commitDef(def);
        }
        return;
    }

    if (def.kind == SettingDef::Kind::Keybind) {
        if (hit.column == Column::Key || hotkeys) {
            refit::sounds::click();
            captureDefIdx = vrow.defIndex;
            captureVisRow = hit.index;
            clearStatus();
        }
        return;
    }

    if (def.kind == SettingDef::Kind::Crosshair) {
        int const part = t.stepperPart(click.x);
        if (part == -1 || part == 1) {
            refit::sounds::click();
            applyCrosshairStep(def, part);
        } else if (part == 0) {
            refit::sounds::click();
            applyCrosshairStep(def, 1);
        }
        return;
    }

    // Int / Double: numeric text input box (matching Java ClothConfig IntField / DoubleField).
    if (ro) {
        setStatusMessage("仅管理员可修改服务器配置（只读模式）");
        return;
    }
    if (editingNumberRow == hit.index) {
        if (click.x >= t.keyX && click.x < t.keyX + t.keyWidth) {
            // Keep focus inside the numeric input box.
        } else {
            finishNumberEdit();
        }
        return;
    }
    refit::sounds::click();
    beginNumberEdit(hit.index, def);
}

void followScrollDrag(float pointerY) {
    if (!heldScroll) return;
    float const pos = heldScroll->bar.posAt(pointerY, heldScroll->grab);
    if (heldScroll->target == 1) {
        listFirst = SettingsTableLayout::clampFirst(
            static_cast<int>(std::lround(pos)), static_cast<int>(visibleRows.size()), displayedLayout.visible
        );
    } else if (heldScroll->target == 2) {
        helpFirst = SettingsTableLayout::clampFirst(
            static_cast<int>(std::lround(pos)),
            static_cast<int>(helpWrapped.size()),
            SettingsTableLayout::descriptionLines
        );
    }
}

void drawSidebar(
    MinecraftUIRenderContext&    ctx,
    SettingsTableLayout const&   t,
    SettingsTableLayout::Hit const& hover,
    pack::GunPackRegistry const& packs,
    std::string const&           locale
) {
    ui::fill(ctx, t.tableLeft - 1.f, t.navTop, 1.f, t.navBottom - t.navTop, ui::palette::white, 0.14f);
    int const pinnedStart = NavCount - SettingsTableLayout::pinnedItems;
    for (int i = 0; i < NavCount; ++i) {
        bool const  pinned = i >= pinnedStart;
        float const y      = pinned ? t.pinnedItemY(i - pinnedStart) : t.navItemY(i);
        float const x      = t.left + 1.f;
        float const w      = SettingsTableLayout::sidebarWidth - 2.f;

        if (i == pinnedStart) {
            ui::fill(ctx, x + 6.f, y - 4.f, w - 12.f, 1.f, ui::palette::white, 0.14f);
        }
        bool const active = (i != NavPackFolder)
                         && ((!searchQuery.empty() && activeNav != NavHotkeys) ? (i == NavAll) : (i == activeNav));
        bool const over = (hover.zone == Zone::Nav && hover.index == i);
        if (active) {
            ui::fill(ctx, x, y, w, t.navStep, ui::palette::accent, 0.16f);
            ui::fill(ctx, x, y, 2.f, t.navStep, ui::palette::accent);
        } else if (over) {
            ui::fill(ctx, x, y, w, t.navStep, ui::palette::white, 0.07f);
        }

        std::string txt;
        if (i == NavAll) txt = resolveLang(packs, locale, "gui.tacz.creative_pack_filter.all", "全部");
        else if (i == NavHotkeys) txt = locale.starts_with("zh") ? "快捷键" : "Hotkeys";
        else if (i == NavPackFolder) txt = resolveLang(packs, locale, "config.tacz.open_gunpack_folder", "打开枪包文件夹");
        else {
            auto const& cat = Categories[static_cast<size_t>(i - NavFirstCat)];
            txt             = resolveLang(packs, locale, cat.langKey, cat.label);
        }

        float const   ty  = y + (t.navStep - 8.f) * 0.5f;
        ui::Rgb const col = active || over ? ui::palette::text : ui::palette::dim;
        ui::label(ctx, x + 7.f, ty, w - 12.f, std::move(txt), col);
    }
}

void drawConflictTooltip(
    MinecraftUIRenderContext&    ctx,
    SettingsTableLayout const&   t,
    int                          visRow,
    int                          defIdx,
    pack::GunPackRegistry const& packs,
    std::string const&           locale
) {
    auto const conflicts = conflictingDefIndices(defIdx);
    if (conflicts.empty()) return;
    auto const& defs = allDefs();

    float const pad        = 4.f;
    float const lineHeight = 12.f;
    std::string header     = fmt::format("按键冲突 ({} 项)", conflicts.size());
    float       w          = ui::textWidth(ctx, header) + 2.f * pad;
    for (int ci : conflicts) {
        std::string name = "与 " + resolveLabel(defs[static_cast<size_t>(ci)], packs, locale) + " 冲突";
        w                = std::max(w, ui::textWidth(ctx, name) + 2.f * pad);
    }
    w = std::clamp(w, 120.f, std::max(120.f, t.width - 2.f * SettingsTableLayout::pad));
    float const h         = 2.f * pad + lineHeight * static_cast<float>(1 + conflicts.size());
    float const rowTop    = t.rowY(visRow);
    float const rowBottom = rowTop + SettingsTableLayout::rowHeight;
    bool const  under     = (rowBottom + 1.f + h) <= (t.top + t.height - 2.f);
    float const x         = std::max(t.left + 2.f, t.keyX + t.keyWidth - w);
    float const y         = under ? (rowBottom + 1.f) : (rowTop - 1.f - h);

    ui::drawTipBox(ctx, x, y, w, h, true);
    ui::label(ctx, x + pad, y + pad, w - 2.f * pad, std::move(header), ui::palette::warning);
    for (size_t i = 0; i < conflicts.size(); ++i) {
        std::string name = "与 " + resolveLabel(defs[static_cast<size_t>(conflicts[i])], packs, locale) + " 冲突";
        ui::label(
            ctx,
            x + pad,
            y + pad + lineHeight * static_cast<float>(i + 1),
            w - 2.f * pad,
            std::move(name),
            ui::palette::text
        );
    }
}

void drawVersionTooltip(MinecraftUIRenderContext& ctx, SettingsTableLayout const& t, SettingsTableLayout::Hit const& hover) {
    if (hover.zone != Zone::Version) return;
    constexpr float pad = 4.f, lineH = 12.f;
    std::string const line = std::string("TaCZ Bedrock v") + TACZ_VERSION;
    std::string const role = config::clientCanEditServerConfig()
                               ? "服务端权限: 管理员 (可在线修改同步)"
                               : "服务端权限: 只读 (仅 OP 可改服务端项)";
    std::string const hint = "点击复制版本号";
    float const       w    = std::min(
        t.width - 2.f * SettingsTableLayout::pad,
        std::max({ui::textWidth(ctx, line), ui::textWidth(ctx, role), ui::textWidth(ctx, hint)}) + 2.f * pad
    );
    float const h = 3.f * lineH + 2.f * pad;
    float const x = std::min(t.versionX, t.left + t.width - SettingsTableLayout::pad - w);
    float const y = t.top + SettingsTableLayout::headerHeight + 1.f;
    ui::drawTipBox(ctx, x, y, w, h, false);
    ui::label(ctx, x + pad, y + pad, w - 2.f * pad, line, ui::palette::text);
    ui::label(
        ctx,
        x + pad,
        y + pad + lineH,
        w - 2.f * pad,
        role,
        config::clientCanEditServerConfig() ? ui::palette::accent : ui::palette::warning
    );
    ui::label(ctx, x + pad, y + pad + 2.f * lineH, w - 2.f * pad, hint, ui::palette::faint);
}

void renderFrame(ll::event::BeforeUIRenderEvent& event) {
    auto& ctx = event.uiRenderContext();
    auto& ci  = ctx.mClient;
    auto  gui = ci.getGuiData();
    glm::vec2 const viewSize = event.screenView().mSize;
    if (viewSize.x <= 0.f || viewSize.y <= 0.f || !std::isfinite(viewSize.x) || !std::isfinite(viewSize.y)) return;

    displayedInverseScale = gui->mInvGuiScale;
    screenScale           = SettingsTableLayout::scaleFor(viewSize.x, viewSize.y, NavCount);
    glm::vec2 const size  = viewSize / screenScale;
    lastPointer           = glm::vec2(event.screenView().mPointerLocationPrevious) / screenScale;

    auto const locale   = getI18n().getCurrentLanguage()->getFullLanguageCode();
    auto const packsPtr = TaczMod::getInstance().gunPacksSnapshot();
    auto const& packs   = *packsPtr;
    bool const canEditServer = config::clientCanEditServerConfig();

    rebuildVisibleRows(packs, locale, true);

    if (pendingSearch) {
        pendingSearch = false;
        finishNumberEdit();
        finishListItemEdit(&packs, &locale);
        cancelKeyCapture();
        searchFocused = true;
        searchQuery.selectAll();
    }

    if (pendingClose) {
        pendingClose = false;
        closeModal();
        return;
    }

    if (numberDirty && editingNumberRow >= 0) {
        numberDirty = false;
        applyNumberEdit(false);
    }

    processKeyQueue(packs, locale, canEditServer);
    if (!scene || closing) return;

    if (numberDirty && editingNumberRow >= 0) {
        numberDirty = false;
        applyNumberEdit(false);
    }

    displayedLayout = SettingsTableLayout::fit(size.x, size.y, static_cast<int>(visibleRows.size()), listFirst, NavCount);

    for (auto const& w : std::exchange(pendingWheels, {})) {
        auto const hit = displayedLayout.hit(w.x, w.y, NavCount);
        if (helpWrapped.size() > SettingsTableLayout::descriptionLines && hit.zone == Zone::Footer) {
            helpFirst = SettingsTableLayout::clampFirst(
                helpFirst + (w.direction > 0 ? 1 : -1),
                static_cast<int>(helpWrapped.size()),
                SettingsTableLayout::descriptionLines
            );
        } else {
            listFirst = SettingsTableLayout::clampFirst(
                listFirst + w.direction, static_cast<int>(visibleRows.size()), displayedLayout.visible
            );
            displayedLayout.first = listFirst;
        }
    }

    bool const released     = std::exchange(pendingRelease, false);
    bool const releaseAfter = pressOrder.takeReleaseAfterPress();
    if (released && !releaseAfter) {
        heldScroll.reset();
    }
    if (auto click = std::exchange(pendingClick, std::nullopt)) {
        handleClick(*click, displayedLayout, packs, locale, canEditServer);
        if (!scene || closing) return;
    }
    if (released && releaseAfter) {
        heldScroll.reset();
    }
    followScrollDrag(lastPointer.y);

    displayedLayout = SettingsTableLayout::fit(size.x, size.y, static_cast<int>(visibleRows.size()), listFirst, NavCount);
    listFirst       = displayedLayout.first;

    ui::DrawScale const scaleScope{screenScale};

    ui::fill(ctx, 0.f, 0.f, size.x, size.y, ui::palette::shade, 0.20f);

    if (!displayedLayout.usable()) {
        releaseTextKeyboard();
        ui::label(ctx, 4.f, 4.f, std::max(1.f, size.x - 8.f), "窗口过小，请放大游戏窗口");
        ctx.flushText(0.f, std::nullopt);
        return;
    }

    displayedLayout.placeVersion(ui::textWidth(ctx, "TaCZ"), ui::textWidth(ctx, std::string("v") + TACZ_VERSION));

    auto const hover = displayedLayout.hit(lastPointer.x, lastPointer.y, NavCount);
    if (lastPointer != tipPointer) {
        keyboardTip = false;
        tipPointer  = lastPointer;
    }

    int const descRow =
        (hover.zone == Zone::Row && !keyboardTip && hover.index >= 0 && hover.index < static_cast<int>(visibleRows.size())
         && !visibleRows[static_cast<size_t>(hover.index)].isSection)
            ? hover.index
            : selectedRow;
    if (descRow != helpDescRow) {
        helpDescRow = descRow;
        helpFirst   = 0;
    }
    std::string const newHelp = buildDescription(descRow, packs, locale, canEditServer);
    float const       descW   = displayedLayout.width - 2.f * SettingsTableLayout::pad - SettingsTableLayout::gap;
    if (newHelp != helpText || std::abs(helpWrapWidth - descW) > 0.5f) {
        helpText      = newHelp;
        helpWrapWidth = descW;
        helpWrapped   = model::settings_ui::wrapFullText(helpText, descW, [&](std::string_view part) {
            return ui::textWidth(ctx, part);
        });
    }
    helpFirst = SettingsTableLayout::clampFirst(
        helpFirst, static_cast<int>(helpWrapped.size()), SettingsTableLayout::descriptionLines
    );

    if (!closing && captureDefIdx < 0 && editingNumberRow >= 0
        && editingNumberRow < static_cast<int>(visibleRows.size())) {
        syncTextKeyboard(displayedLayout.keyX, displayedLayout.rowY(editingNumberRow) + 1.f);
    } else if (!closing && captureDefIdx < 0 && editingListDefIdx >= 0 && editingListVisRow >= 0
               && editingListVisRow < static_cast<int>(visibleRows.size())) {
        auto const li = listItemGeometry(displayedLayout);
        syncTextKeyboard(li.boxX, displayedLayout.rowY(editingListVisRow) + 1.f);
    } else if (!closing && captureDefIdx < 0 && searchFocused) {
        syncTextKeyboard(displayedLayout.searchX, displayedLayout.top + 4.f);
    } else {
        releaseTextKeyboard();
    }

    auto const& t = displayedLayout;

    // 1. Panel & Header
    ui::panel(ctx, t.left, t.top, t.width, t.height, ui::opacity::screen);
    ui::frame(ctx, t.left, t.top, t.width, t.height, ui::palette::white, 0.14f);

    ui::label(ctx, t.left + SettingsTableLayout::pad, t.top + 6.f, 80.f, "TaCZ");
    if (t.versionWidth > 0.f) {
        ui::label(
            ctx,
            t.versionX,
            t.top + 6.f,
            t.versionWidth + 2.f,
            std::string("v") + TACZ_VERSION,
            hover.zone == Zone::Version ? ui::palette::dim : ui::palette::faint
        );
    }
    ui::drawFieldBox(ctx, t.searchX, t.top + 4.f, t.searchWidth, 12.f, searchFocused);
    if (searchFocused) {
        size_t compStart = 0;
        size_t compEnd   = 0;
        if (observedHid && observedHid->mIsComposing) {
            compStart = model::settings_ui::utf8::byteOffsetForUtf16Index(searchQuery.value(), observedHid->mCompositionStart);
            compEnd   = model::settings_ui::utf8::byteOffsetForUtf16Index(searchQuery.value(), observedHid->mCompositionEnd);
        }
        ui::drawEditField(
            ctx,
            t.searchX + 4.f,
            t.top + 4.f,
            12.f,
            t.searchWidth - 8.f,
            searchQuery,
            ui::Align::Left,
            ui::palette::text,
            true,
            compStart,
            compEnd
        );
    } else if (searchQuery.empty()) {
        ui::label(
            ctx,
            t.searchX + 4.f,
            t.top + 5.f + ui::boxTextInset(),
            t.searchWidth - 8.f,
            "搜索设置  Ctrl+F",
            ui::palette::faint
        );
    } else {
        ui::label(ctx, t.searchX + 4.f, t.top + 5.f + ui::boxTextInset(), t.searchWidth - 8.f, searchQuery.value());
    }
    bool const closeHover = hover.zone == Zone::Close;
    if (closeHover) ui::fill(ctx, t.closeX, t.top + 4.f, SettingsTableLayout::closeWidth, 12.f, ui::palette::white, 0.07f);
    ui::frame(ctx, t.closeX, t.top + 4.f, SettingsTableLayout::closeWidth, 12.f, ui::palette::keyEdge);
    ui::label(
        ctx,
        t.closeX,
        t.top + 5.f + ui::boxTextInset(),
        SettingsTableLayout::closeWidth,
        "关闭",
        closeHover ? ui::palette::text : ui::palette::dim,
        ui::Align::Center
    );
    ui::fill(ctx, t.left, t.top + SettingsTableLayout::headerHeight - 1.f, t.width, 1.f, ui::palette::white, 0.14f);

    // 2. Sidebar
    drawSidebar(ctx, t, hover, packs, locale);

    // 3. Column Headings
    bool const  hotkeys = (activeNav == NavHotkeys);
    float const theadY  = t.theadTop + 2.f;
    if (hotkeys) {
        ui::label(ctx, t.nameX, theadY, t.keyX - t.nameX - SettingsTableLayout::gap, "操作", ui::palette::faint);
        ui::label(ctx, t.keyX, theadY, t.keyWidth, "快捷键", ui::palette::faint);
    } else {
        ui::label(ctx, t.nameX, theadY, t.stateX - t.nameX - SettingsTableLayout::gap, "设置项", ui::palette::faint);
        ui::label(ctx, t.stateX - 6.f, theadY, SettingsTableLayout::stateWidth + 12.f, "状态", ui::palette::faint, ui::Align::Center);
        ui::label(ctx, t.keyX, theadY, t.keyWidth, "数值", ui::palette::faint);
    }
    if (auto const scope = (captureDefIdx >= 0) ? ResetScope::None : currentResetScope(); scope != ResetScope::None) {
        std::string const baseLabel = (scope == ResetScope::Keys) ? "重置按键"
                                    : (scope == ResetScope::All)  ? "重置全部"
                                                                  : "重置本页";
        std::string const shown     = resetArmed ? "确认重置?" : baseLabel;
        ui::drawDangerButton(
            ctx,
            t.headActionX(hotkeys),
            t.theadTop,
            SettingsTableLayout::headActionWidth,
            11.f,
            shown,
            t.headAction(lastPointer.x, lastPointer.y, hotkeys),
            resetArmed
        );
    }
    ui::fill(ctx, t.tableLeft, t.rowsTop - 1.f, t.tableWidth, 1.f, ui::palette::white, 0.14f);

    // 4. Rows
    auto const& defs = allDefs();
    if (visibleRows.empty()) {
        ui::label(
            ctx,
            t.nameX,
            t.rowsTop + 4.f,
            t.tableWidth - 2.f * SettingsTableLayout::pad,
            "未找到匹配的设置项",
            ui::palette::faint
        );
    }

    int hoveredKeyRow   = -1;
    int hoveredKeyDefId = -1;
    std::vector<std::tuple<float, float, std::string>> crosshairPrevs;

    for (int i = t.first; i < t.first + t.visible && i < static_cast<int>(visibleRows.size()); ++i) {
        float const y        = t.rowY(i);
        float const rowLeft  = t.tableLeft + 1.f;
        float const rowWidth = t.rowWidth();
        auto const& vrow     = visibleRows[static_cast<size_t>(i)];
        if (vrow.isSection) {
            ui::label(
                ctx,
                t.nameX,
                y + 4.f,
                t.tableWidth - 2.f * SettingsTableLayout::pad,
                vrow.sectionTitle,
                ui::palette::accent
            );
            ui::fill(ctx, rowLeft, y + SettingsTableLayout::rowHeight - 1.f, rowWidth, 1.f, ui::palette::accent, 0.30f);
            continue;
        }

        if (i % 2) ui::fill(ctx, rowLeft, y, rowWidth, SettingsTableLayout::rowHeight, ui::palette::white, 0.025f);
        bool const isHovered = (hover.zone == Zone::Row && hover.index == i);
        ui::rowBackground(ctx, rowLeft, y, rowWidth, SettingsTableLayout::rowHeight, selectedRow == i, isHovered);

        auto const& def          = defs[static_cast<size_t>(vrow.defIndex)];
        bool const  ro           = def.isServer && !canEditServer;
        bool const  editingCap   = (captureDefIdx == vrow.defIndex && captureVisRow == i);
        ui::DrawOpacity const roDim{ro ? 0.55f : 1.f};

        if (vrow.rowKind == DisplayRow::RowKind::ListItem) {
            auto const  li            = listItemGeometry(t);
            float const boxY          = y + 1.f;
            float const boxH          = SettingsTableLayout::rowHeight - 2.f;
            bool const  editingItem   = (editingListDefIdx == vrow.defIndex && editingListItemIdx == vrow.listIndex);
            auto const  items         = def.getList ? def.getList(editingClient, editingServer) : std::vector<std::string>{};
            std::string itemVal       = (vrow.listIndex >= 0 && vrow.listIndex < static_cast<int>(items.size()))
                                          ? items[static_cast<size_t>(vrow.listIndex)]
                                          : std::string{};
            ui::fill(ctx, li.barX, y, 1.5f, SettingsTableLayout::rowHeight, ui::palette::accent, 0.35f);
            ui::label(
                ctx,
                li.idxX,
                y + 3.f,
                18.f,
                fmt::format("#{}", vrow.listIndex + 1),
                ui::palette::faint
            );
            ui::drawFieldBox(ctx, li.boxX, boxY, li.boxW, boxH, editingItem);
            if (editingItem) {
                size_t compStart = 0;
                size_t compEnd   = 0;
                if (observedHid && observedHid->mIsComposing) {
                    compStart = model::settings_ui::utf8::byteOffsetForUtf16Index(
                        listItemEdit.value(), observedHid->mCompositionStart
                    );
                    compEnd = model::settings_ui::utf8::byteOffsetForUtf16Index(
                        listItemEdit.value(), observedHid->mCompositionEnd
                    );
                }
                ui::drawEditField(
                    ctx,
                    li.boxX + 4.f,
                    boxY,
                    boxH,
                    li.boxW - 8.f,
                    listItemEdit,
                    ui::Align::Left,
                    ui::palette::text,
                    true,
                    compStart,
                    compEnd
                );
            } else {
                std::string const shown = itemVal.empty() ? "(空)" : itemVal;
                ui::label(
                    ctx,
                    li.boxX + 4.f,
                    boxY + (boxH - 10.f) * 0.5f + ui::boxTextInset(),
                    li.boxW - 8.f,
                    shown,
                    itemVal.empty() ? ui::palette::faint : (ro ? ui::palette::dim : ui::palette::text),
                    ui::Align::Left
                );
            }
            bool const overDel = !ro && isHovered && lastPointer.x >= li.delX && lastPointer.x < li.delX + li.delW;
            ui::drawDangerButton(ctx, li.delX, boxY, li.delW, boxH, "X", overDel, false);
            continue;
        }

        if (vrow.rowKind == DisplayRow::RowKind::ListAdd) {
            auto const  la   = listAddGeometry(t);
            float const btnY = y + 1.f;
            float const btnH = SettingsTableLayout::rowHeight - 2.f;
            ui::fill(ctx, la.barX, y, 1.5f, SettingsTableLayout::rowHeight - 2.f, ui::palette::accent, 0.35f);
            bool const overAdd = !ro && isHovered && lastPointer.x >= la.addX && lastPointer.x < la.addX + la.addW;
            bool const overDef = !ro && isHovered && lastPointer.x >= la.defX && lastPointer.x < la.defX + la.defW;
            ui::drawButton(ctx, la.addX, btnY, la.addW, btnH, "+ 添加条目", overAdd, ui::ButtonKind::Primary, !ro);
            ui::drawButton(ctx, la.defX, btnY, la.defW, btnH, "恢复默认", overDef, ui::ButtonKind::Plain, !ro);
            continue;
        }

        std::string const lbl = resolveLabel(def, packs, locale);
        if (editingCap) {
            int const   btnCount = def.allowDisable ? 3 : 2;
            float const buttonsX = t.captureButtonX(0, btnCount);
            ui::label(ctx, t.nameX, y + 3.f, std::max(24.f, buttonsX - SettingsTableLayout::gap - t.nameX), lbl, ui::palette::text);
            float const keyX = t.keyX;
            ui::label(ctx, keyX, y + 3.f, t.keyWidth, "按下按键...", ui::palette::accent);
            ui::caretBar(ctx, keyX - 2.f, y + 1.f, ui::CapHeight + 2.f, ui::palette::accent);
            for (int b = 0; b < btnCount; ++b) {
                float const bx      = t.captureButtonX(b, btnCount);
                float const by      = y + 1.5f;
                int const   logical = def.allowDisable ? b : (b + 1);
                bool const  over    = t.captureButton(lastPointer.x, lastPointer.y, y, btnCount) == b;
                ui::drawButton(
                    ctx,
                    bx,
                    by,
                    SettingsTableLayout::captureButtonWidth,
                    SettingsTableLayout::footerButtonHeight,
                    logical == 0 ? "清除" : (logical == 1 ? "重置" : "取消"),
                    over
                );
            }
            continue;
        }

        if (def.kind == SettingDef::Kind::Bool) {
            ui::label(
                ctx,
                t.nameX,
                y + 3.f,
                t.stateX - SettingsTableLayout::gap - t.nameX,
                lbl,
                ui::palette::text
            );
            ui::toggleSwitch(
                ctx,
                t.stateX + (SettingsTableLayout::stateWidth - ui::SwitchWidth) * 0.5f,
                y + (SettingsTableLayout::rowHeight - ui::SwitchHeight) * 0.5f,
                def.getBool(editingClient, editingServer),
                !ro
            );
        } else if (def.kind == SettingDef::Kind::Int || def.kind == SettingDef::Kind::Double) {
            ui::label(
                ctx,
                t.nameX,
                y + 3.f,
                t.keyX - SettingsTableLayout::gap - t.nameX,
                lbl,
                ui::palette::text
            );
            float const boxY = y + 1.f;
            float const boxH = SettingsTableLayout::rowHeight - 2.f;
            if (editingNumberRow == i) {
                bool const warn = !numberInput.parsed(def.minVal, def.maxVal).has_value();
                ui::drawFieldBox(ctx, t.keyX, boxY, t.keyWidth, boxH, true);
                if (warn) ui::frame(ctx, t.keyX, boxY, t.keyWidth, boxH, ui::palette::warning);
                ui::drawEditField(
                    ctx,
                    t.keyX + 4.f,
                    boxY,
                    boxH,
                    t.keyWidth - 8.f,
                    numberInput,
                    ui::Align::Left,
                    warn ? ui::palette::warning : ui::palette::text
                );
            } else {
                ui::drawFieldBox(ctx, t.keyX, boxY, t.keyWidth, boxH, false);
                ui::label(
                    ctx,
                    t.keyX + 4.f,
                    boxY + (boxH - 10.f) * 0.5f + ui::boxTextInset(),
                    t.keyWidth - 8.f,
                    formatSettingNum(def, def.getNum(editingClient, editingServer)),
                    ro ? ui::palette::dim : ui::palette::text,
                    ui::Align::Left
                );
            }
        } else if (def.kind == SettingDef::Kind::Crosshair) {
            ui::label(
                ctx,
                t.nameX,
                y + 3.f,
                std::max(24.f, t.stepperX() - 20.f - t.nameX),
                lbl,
                ui::palette::text
            );
            auto const crossName = model::hud::crosshairType(def.getStr(editingClient, editingServer));
            crosshairPrevs.emplace_back(
                t.stepperX() - 16.f, y + 1.f, "assets/tacz/textures/crosshair/normal/" + crossName + ".png"
            );
            ui::StepperLook look;
            look.pointerX = lastPointer.x;
            look.pointerY = lastPointer.y;
            ui::drawStepper(
                ctx,
                t.stepperX(),
                y + 1.f,
                t.stepperWidth(),
                SettingsTableLayout::rowHeight - 2.f,
                false,
                crossName,
                look
            );
        } else if (def.kind == SettingDef::Kind::StringList) {
            bool const   expanded = expandedListDefs.count(vrow.defIndex) > 0;
            size_t const count    = def.getList ? def.getList(editingClient, editingServer).size() : 0u;
            ui::label(
                ctx,
                t.nameX,
                y + 3.f,
                t.keyX - SettingsTableLayout::gap - t.nameX,
                std::string(expanded ? "v " : "> ") + lbl,
                expanded ? ui::palette::accent : ui::palette::text
            );
            float const boxY = y + 1.f;
            float const boxH = SettingsTableLayout::rowHeight - 2.f;
            ui::drawButton(
                ctx,
                t.keyX,
                boxY,
                t.keyWidth,
                boxH,
                fmt::format("{} 项 · {}", count, expanded ? "收起" : "展开"),
                isHovered,
                expanded ? ui::ButtonKind::Primary : ui::ButtonKind::Plain,
                true
            );
        } else if (def.kind == SettingDef::Kind::Keybind) {
            ui::label(ctx, t.nameX, y + 3.f, t.keyX - SettingsTableLayout::gap - t.nameX, lbl, ui::palette::text);
            auto const keys = splitKeyChord(def.getStr(editingClient, editingServer));
            if (keys.empty()) {
                ui::label(ctx, t.keyX, y + 3.f, t.keyWidth, "未绑定", ui::palette::faint);
            } else {
                bool const  hasConflict = !conflictingDefIndices(vrow.defIndex).empty();
                ui::KeyTone tone        = hasConflict ? ui::KeyTone::Filled : ui::KeyTone::Plain;
                ui::keycaps(ctx, t.keyX, y + 2.f, t.keyWidth, keys, tone);
            }
            if ((isHovered && hover.column == Column::Key) || (keyboardTip && selectedRow == i)) {
                hoveredKeyRow   = i;
                hoveredKeyDefId = vrow.defIndex;
            }
        }
    }

    if (static_cast<int>(visibleRows.size()) > t.visible) {
        ScrollBar const bar = t.listBar();
        ui::drawScrollbar(
            ctx,
            bar.x,
            bar.top,
            bar.track,
            bar.thumbTop(),
            bar.thumb,
            (heldScroll && heldScroll->target == 1) || t.onListScrollbar(lastPointer.x, lastPointer.y)
        );
    }

    // 5. Crosshair previews (scaled to final GUI coordinates)
    for (auto const& [cx, cy, texPath] : crosshairPrevs) {
        hud::drawUiImage(
            ctx,
            texPath,
            {cx * ui::drawScale(), cy * ui::drawScale()},
            {12.f * ui::drawScale(), 12.f * ui::drawScale()},
            mce::Color{1.f, 1.f, 1.f, 1.f},
            1.f
        );
    }

    // 6. Footer (description + scrollbar + status/hint)
    ui::fill(ctx, t.left, t.footerTop, t.width, 1.f, ui::palette::white, 0.14f);
    float const textLeft = t.left + SettingsTableLayout::pad;
    float const textW    = t.width - 2.f * SettingsTableLayout::pad;
    for (int i = 0; i < SettingsTableLayout::descriptionLines && helpFirst + i < static_cast<int>(helpWrapped.size()); ++i) {
        ui::label(
            ctx,
            textLeft,
            t.footerTop + 3.f + static_cast<float>(i) * SettingsTableLayout::descriptionLineHeight,
            descW,
            helpWrapped[static_cast<size_t>(helpFirst + i)],
            ui::palette::text
        );
    }
    if (helpWrapped.size() > SettingsTableLayout::descriptionLines) {
        ScrollBar const dbar = t.descriptionBar(static_cast<int>(helpWrapped.size()), helpFirst);
        ui::drawScrollbar(
            ctx,
            dbar.x,
            dbar.top,
            dbar.track,
            dbar.thumbTop(),
            dbar.thumb,
            (heldScroll && heldScroll->target == 2)
                || t.onDescriptionScrollbar(lastPointer.x, lastPointer.y, static_cast<int>(helpWrapped.size()))
        );
    }
    ui::Rgb const hintCol = footerStatus.empty() ? ui::palette::faint
                                                 : (footerStatusWarns ? ui::palette::warning : ui::palette::text);
    ui::label(ctx, textLeft, t.descriptionHintY(), textW, buildHintLine(descRow), hintCol);

    // 7. Floating tooltips above everything else (drawTipBox flushes text first!)
    if (captureDefIdx < 0 && hoveredKeyRow >= 0 && hoveredKeyDefId >= 0) {
        drawConflictTooltip(ctx, t, hoveredKeyRow, hoveredKeyDefId, packs, locale);
    }
    drawVersionTooltip(ctx, t, hover);

    ctx.flushText(0.f, std::nullopt);
}

void logControlText(std::string const& text) {
    static int logged = 0;
    if (logged >= 12
        || std::none_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 32; })) {
        return;
    }
    ++logged;
    std::string shown;
    for (unsigned char c : text) {
        shown += c < 32 ? fmt::format("\\x{:02x}", static_cast<unsigned>(c)) : std::string(1, c);
    }
    logger().info("[settings-ime] text with control chars: {}", shown);
}

LL_TYPE_INSTANCE_HOOK(
    SettingsTextCharHook,
    ll::memory::HookPriority::Normal,
    UIScene,
    &UIScene::$handleTextChar,
    void,
    std::string const& text,
    FocusImpact        impact
) {
    {
        std::lock_guard lock(mutex);
        if (modal::isActive(reinterpret_cast<AbstractScene const*>(this)) && client
            && modal::isTop(*client, reinterpret_cast<AbstractScene const*>(this))) {
            if (captureDefIdx < 0) {
                logControlText(text);
                if (editingNumberRow >= 0 && editingNumberRow < static_cast<int>(visibleRows.size())) {
                    int const  defIdx   = visibleRows[static_cast<size_t>(editingNumberRow)].defIndex;
                    bool const allowNeg = defIdx >= 0 && allDefs()[static_cast<size_t>(defIdx)].minVal < 0.0;
                    if (numberInput.typeNumeric(text, allowNeg)) {
                        numberDirty = true;
                    }
                    return;
                }
                if (editingListDefIdx >= 0) {
                    listItemEdit.type(text, 128);
                    return;
                }
                if (searchFocused) {
                    if (searchQuery.type(text, 128)) {
                        listFirst         = 0;
                        auto const locale = getI18n().getCurrentLanguage()->getFullLanguageCode();
                        if (auto const packsPtr = TaczMod::getInstance().gunPacksSnapshot()) {
                            rebuildVisibleRows(*packsPtr, locale, false);
                        }
                    }
                    return;
                }
            }
            return;
        }
    }
    origin(text, impact);
}

} // namespace

bool isOpen() {
    std::lock_guard lock(mutex);
    return scene != nullptr && !closing;
}

void open(IClientInstance& current) {
    std::lock_guard lock(mutex);
    if (!modal::ready() || scene || modal::isOpen()) return;
    auto* player = current.getLocalPlayer();
    if (!player || !shooter::ownsClient(&current)) return;

    clearState();
    client        = &current;
    editingClient = config::clientConfig();
    editingServer = config::activeServerConfig();
    seedOpenBindingHeld();
    if (auto packs = TaczMod::getInstance().gunPacksSnapshot()) {
        rebuildVisibleRows(*packs, getI18n().getCurrentLanguage()->getFullLanguageCode(), false);
    }
    scene = modal::open(current, {onModalPopped});
    if (!scene) {
        clearState();
        return;
    }
    logger().info("[settings] opened Lamium-style TaCZ settings modal");
}

void enable() {
    textHooked = SettingsTextCharHook::hook() == 0;
    if (!textHooked) logger().warn("[settings] cannot hook UIScene::$handleTextChar; IME input fallback only");

    auto& bus = ll::event::EventBus::getInstance();

    clientListenerId = config::addClientListener([](ClientConfig const& cfg) {
        std::lock_guard lock(mutex);
        if (captureDefIdx < 0 && editingNumberRow < 0) editingClient = cfg;
    });
    serverListenerId = config::addServerListener([](ServerGameplayConfig const& srv) {
        std::lock_guard lock(mutex);
        if (editingNumberRow < 0 && editingListDefIdx < 0) editingServer = srv;
    });

    listeners[0] = bus.emplaceListener<ll::event::BeforeUIRenderEvent>([](ll::event::BeforeUIRenderEvent& event) {
        if (openQueued.exchange(false)) {
            open(event.uiRenderContext().mClient);
        }
        std::lock_guard lock(mutex);
        if (!scene || !client || &event.uiRenderContext().mClient != client) return;
        if (!ownsTop()) return;
        if (!modal::isRenderingModalView(event.screenView())) return;
        event.cancel();
        try {
            renderFrame(event);
        } catch (std::exception const& e) {
            logger().warn("[settings] render error: {}", e.what());
        }
    });

    listeners[1] = bus.emplaceListener<ll::event::input::MouseInputEvent>([](ll::event::input::MouseInputEvent& event) {
        std::lock_guard lock(mutex);
        if (!ownsTop()) return;
        auto const btn = event.actionButtonId();
        if (btn == MouseAction::ActionMove || btn == MouseAction::ActionMoveRelative) return;

        bool const wheel = (btn == MouseAction::ActionWheel);
        if (wheel && event.buttonData() == 0) return;

        if (!wheel && event.buttonData() == MouseAction::DataUp) {
            if (btn == MouseAction::ActionLeft) {
                pendingRelease = true;
                pressOrder.released();
            }
            return;
        }

        event.cancel();
        if (!std::isfinite(displayedInverseScale) || displayedInverseScale <= 0.f || screenScale <= 0.f) return;

        float const x = event.x() * displayedInverseScale / screenScale;
        float const y = event.y() * displayedInverseScale / screenScale;

        if (wheel) {
            int const step = static_cast<signed char>(event.buttonData()) > 0 ? -3 : 3;
            pendingWheels.push_back({lastPointer.x, lastPointer.y, step});
            return;
        }
        if (event.buttonData() == MouseAction::DataDown) {
            if (btn == MouseAction::ActionLeft) {
                pendingClick = Click{x, y, false};
                pressOrder.pressed();
            } else if (btn == MouseAction::ActionRight) {
                pendingClick = Click{x, y, true};
            }
        }
    });

    listeners[2] = bus.emplaceListener<ll::event::input::KeyInputEvent>([](ll::event::input::KeyInputEvent& event) {
        unsigned const mods = currentMods();
        {
            std::lock_guard lock(mutex);
            observedHid = &event.controller();
            if (ownsTop()) {
                bool const repeat =
                    event.isDown() && std::find(uiHeldKeys.begin(), uiHeldKeys.end(), event.keyCode()) != uiHeldKeys.end();
                observeHeldKey(event.keyCode(), event.isDown());

                if (!event.isDown()) return; // Never swallow key-up so vanilla keys don't stick.

                int const key = event.keyCode();
                if (key == VK_F11) return;

                if (captureDefIdx >= 0) {
                    event.cancel();
                    if (pendingKeys.size() < 128) pendingKeys.push_back(key);
                    return;
                }

                if (repeat && key == VK_ESCAPE) {
                    event.cancel();
                    return;
                }

                bool const typingField = (searchFocused || editingNumberRow >= 0 || editingListDefIdx >= 0);
                if (!typingField && !repeat) {
                    auto const openBind = gun::unload::parseKey(config::clientConfig().openConfigKey)
                                              .value_or(gun::unload::KeyBinding{'T', gun::unload::Alt});
                    if (openBind.matches(key, mods)) {
                        event.cancel();
                        pendingClose = true;
                        return;
                    }
                }

                if (typingField && (event.controller().mIsComposing || key == VK_PROCESSKEY)) {
                    return; // Native TSF / IME owns candidate navigation, selection, commit, and cancellation.
                }

                if (key == 'F' && heldCtrl()) {
                    event.cancel();
                    pendingSearch = true;
                    return;
                }

                bool const selectAll = (key == 'A' && heldCtrl());
                bool const copyKey   = (key == 'C' && heldCtrl());
                bool const pasteKey  = (key == 'V' && heldCtrl());
                if (typingField) {
                    if (selectAll) {
                        event.cancel();
                        if (editingNumberRow >= 0) {
                            numberInput.selectAll();
                        } else if (editingListDefIdx >= 0) {
                            listItemEdit.selectAll();
                        } else {
                            searchQuery.selectAll();
                        }
                        return;
                    }
                    if (copyKey) {
                        event.cancel();
                        copyClipboardText(
                            editingNumberRow >= 0 ? numberInput.value()
                            : editingListDefIdx >= 0 ? listItemEdit.value()
                                                     : searchQuery.value()
                        );
                        return;
                    }
                    if (pasteKey) {
                        event.cancel();
                        std::string clip = clipboardText();
                        if (editingNumberRow >= 0) {
                            int const  defIdx   = visibleRows[static_cast<size_t>(editingNumberRow)].defIndex;
                            bool const allowNeg = defIdx >= 0 && allDefs()[static_cast<size_t>(defIdx)].minVal < 0.0;
                            if (numberInput.typeNumeric(clip, allowNeg)) {
                                numberDirty = true;
                            }
                        } else if (editingListDefIdx >= 0) {
                            listItemEdit.paste(clip, 128);
                        } else if (searchQuery.paste(clip, 128)) {
                            listFirst = 0;
                            if (auto packs = TaczMod::getInstance().gunPacksSnapshot()) {
                                rebuildVisibleRows(*packs, getI18n().getCurrentLanguage()->getFullLanguageCode(), false);
                            }
                        }
                        return;
                    }
                    bool const cmd = key == VK_BACK || key == VK_DELETE || key == VK_ESCAPE || key == VK_RETURN
                                  || key == VK_TAB || key == VK_LEFT || key == VK_RIGHT || key == VK_HOME
                                  || key == VK_END || (searchFocused && key == VK_DOWN);
                    if (!cmd) {
                        if (textKeyboardOwned) {
                            return; // Let CoreTextEditContext / handleTextChar process printable input and IME triggers.
                        }
                    }
                }

                event.cancel();
                if (pendingKeys.size() < 128) pendingKeys.push_back(key);
                return;
            }
        }

        if (!event.isDown() || event.controller().mTextboxIsFocused || modal::isOpen() || !shooter::inGameplay()) {
            return;
        }
        auto const openBind = gun::unload::parseKey(config::clientConfig().openConfigKey)
                                  .value_or(gun::unload::KeyBinding{'T', gun::unload::Alt});
        if (openBind.matches(event.keyCode(), mods)) {
            event.cancel();
            openQueued.store(true, std::memory_order_release);
            ll::thread::ClientThreadExecutor::getDefault().execute([] {
                if (!openQueued.exchange(false)) return;
                if (auto ci = ll::service::getClientInstance(); ci && shooter::inGameplay() && !modal::isOpen()) {
                    open(*ci);
                }
            });
        }
    });

    listeners[3] = bus.emplaceListener<ll::event::ClientExitLevelEvent>([](auto&) {
        std::lock_guard lock(mutex);
        modal::clear(scene.get());
        clearState();
    });
}

void disable() {
    auto& bus = ll::event::EventBus::getInstance();
    for (auto& listener : listeners) {
        if (listener) bus.removeListener(listener);
        listener = nullptr;
    }
    if (textHooked) {
        SettingsTextCharHook::unhook();
        textHooked = false;
    }
    if (clientListenerId) {
        config::removeClientListener(clientListenerId);
        clientListenerId = 0;
    }
    if (serverListenerId) {
        config::removeServerListener(serverListenerId);
        serverListenerId = 0;
    }
    std::lock_guard lock(mutex);
    modal::clear(scene.get());
    clearState();
    observedHid = nullptr;
}

} // namespace tacz::client::settings
