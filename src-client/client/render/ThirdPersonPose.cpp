#include "client/render/ThirdPersonPose.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "ll/api/memory/Hook.h"
#include "ll/api/service/TargetedBedrock.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/options/IOptionRegistry.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/legacy/ActorRuntimeID.h"
#include "mc/world/actor/RenderParams.h"
#include "mc/world/actor/animation/ActorSkeletalAnimationPlayer.h"
#include "mc/world/actor/animation/BoneOrientation.h"
#include "mc/world/actor/animation/BoneTransformType.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/item/ItemStack.h"

#include "client/gameplay/ClientAim.h"
#include "client/gameplay/ClientShooter.h"
#include "mod/TaczMod.h"
#include "model/ThirdPersonPose.h"
#include "nbt/GunItem.h"

namespace tacz::client::render {
namespace {

using ApplyToPoseSignature = void (ActorSkeletalAnimationPlayer::*)(
    ApplyAnimationContext const&,
    RenderParams&,
    std::unordered_map<SkeletalHierarchyIndex, std::vector<BoneOrientation>>&,
    float
);
static_assert(std::is_same_v<decltype(&ActorSkeletalAnimationPlayer::$applyToPose), ApplyToPoseSignature>);

using BoneOrientationMap = std::unordered_map<SkeletalHierarchyIndex, std::vector<BoneOrientation>>;
constexpr auto Rotation = static_cast<std::size_t>(BoneTransformType::Rotation);
bool hooked = false;
std::atomic<std::uint64_t> lastLoggedWorld{0};

auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

Vec2 headAngles(Player const& player, std::vector<BoneOrientation> const& bones) {
    auto head = std::ranges::find_if(bones, [](BoneOrientation const& bone) {
        return bone.mName->getString() == "head";
    });
    if (head != bones.end()) {
        auto const& rotation = head->mTransform->mData[Rotation].get();
        return {rotation.x, rotation.y};
    }
    auto relativeYaw = player.getInterpolatedHeadRot(1.f) - player.getInterpolatedBodyRot(1.f);
    return {player.getRotation().x, std::remainder(relativeYaw, 360.f)};
}

bool isArm(std::string_view name, bool right) {
    return right ? name == "rightArm" || name == "rightarm" : name == "leftArm" || name == "leftarm";
}

LL_TYPE_INSTANCE_HOOK(
    ThirdPersonPoseHook,
    ll::memory::HookPriority::Normal,
    ActorSkeletalAnimationPlayer,
    &ActorSkeletalAnimationPlayer::$applyToPose,
    void,
    ApplyAnimationContext const& applyContext,
    RenderParams& renderParams,
    BoneOrientationMap& destBoneOrientationMap,
    float blendWeight
) {
    origin(applyContext, renderParams, destBoneOrientationMap, blendWeight);

    auto world = shooter::worldToken();
    auto* actor = renderParams.mActor;
    if (!world || !actor || !actor->isPlayer()) return;
    auto const& player = static_cast<Player const&>(*actor);
    auto gun = nbt::readGun(player.getSelectedItem());
    if (!gun) return;

    auto client = ll::service::getClientInstance();
    if (!client || !shooter::ownsClient(&*client)) return;
    bool local = client->getLocalPlayer() == &player;

    auto const& packs = TaczMod::getInstance().gunPacks();
    auto const* entry = packs.gun(gun->gunId);
    if (!entry) return;
    auto const* display = gun->displayId && *gun->displayId != pack::ResourceId{"tacz", "default"}
        ? packs.gunDisplay(*gun->displayId) : nullptr;
    if (!display && entry->index.display) display = packs.gunDisplay(*entry->index.display);
    if (!display) return;
    auto const& animation = display->thirdPersonAnimation;
    if (animation.empty() || animation == "empty") return;

    float aimProgress = 0.f;
    if (local) {
        auto aimState = aim::snapshot();
        if (aimState.world == world && aimState.player == reinterpret_cast<std::uintptr_t>(&player)
            && aimState.gun == gun->gunId) {
            aimProgress = aimState.progress;
        }
    } else {
        aimProgress = shooter::syncedAimingProgress(player.getRuntimeID().rawID);
    }

    model::ArmPoseDeg appliedPose;
    std::size_t bonesUpdated = 0;
    for (auto& [hierarchy, bones] : destBoneOrientationMap) {
        auto head = headAngles(player, bones);
        auto pose = model::computeThirdPersonArmPose(animation, head.x, head.y, aimProgress);
        if (!pose.valid) continue;

        for (auto& bone : bones) {
            auto const& name = bone.mName->getString();
            glm::vec3 const* rotation = nullptr;
            if (isArm(name, true)) {
                rotation = &pose.rightArm;
            } else if (isArm(name, false)) {
                rotation = &pose.leftArm;
            }
            if (!rotation) continue;
            bone.mTransform->mData[Rotation] = Vec3{rotation->x, rotation->y, rotation->z};
            if (bonesUpdated++ == 0) appliedPose = pose;
        }
    }

    if (!bonesUpdated) return;
    auto previousWorld = lastLoggedWorld.load(std::memory_order_relaxed);
    if (previousWorld < world && lastLoggedWorld.compare_exchange_strong(previousWorld, world, std::memory_order_relaxed)) {
        auto const& right = appliedPose.rightArm;
        auto const& left = appliedPose.leftArm;
        logger().info(
            "[3p-pose] applied anim={} gun={} local={} right=({:.1f},{:.1f},{:.1f}) left=({:.1f},{:.1f},{:.1f}) bones={}",
            animation, gun->gunId.toString(), local, right.x, right.y, right.z, left.x, left.y, left.z, bonesUpdated
        );
    }
}

} // namespace

void enableThirdPersonPose() {
    if (!hooked) hooked = ThirdPersonPoseHook::hook() == 0;
    logger().info("[3p-pose] ActorSkeletalAnimationPlayer::$applyToPose hook={}", hooked);
}

void disableThirdPersonPose() {
    if (hooked) hooked = !ThirdPersonPoseHook::unhook();
    logger().info("[3p-pose] ActorSkeletalAnimationPlayer::$applyToPose hook={}", hooked);
}

} // namespace tacz::client::render
