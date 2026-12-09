#include "server/CollabPainting.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <type_traits>
#include <vector>

#include "ll/api/memory/Hook.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/CompoundTagVariant.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/deps/nbt/Tag.h"
#include "mc/util/BaseGameVersion.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/actor/Motif.h"
#include "mc/world/actor/Painting.h"
#include "mc/world/item/HandSlot.h"
#include "mc/world/gamemode/InteractionResult.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/item/ItemUsedOnEventContext.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/storage/GameRuleId.h"
#include "mc/world/level/storage/GameRules.h"
#include "mod/TaczMod.h"
#include "model/CollabPainting.h"

namespace tacz::server::collabpainting {
namespace {

auto& logger() { return TaczMod::getInstance().getSelf().getLogger(); }

std::mutex           motifMutex;
Motif const*         permanentMotif       = nullptr;
Motif const*         publicPlacementMotif = nullptr;
std::atomic<bool>    loggedRegister{false};
thread_local bool    placingBloodStrike = false;

bool containsMotifName(std::vector<Motif const*> const& vec, std::string_view name) {
    return std::any_of(vec.begin(), vec.end(), [&](Motif const* m) { return m && m->mName.get() == name; });
}

void ensureRegisteredLocked() {
    auto& reg       = Motif::Registry::get();
    auto& motifs    = reg.mMotifs.get();
    auto& splitMesh = reg.mSplitMeshMotifs.get();
    if (motifs.empty()) return;

    int       unit = 16;
    glm::vec4 uvs{0.f, 0.f, 1.f, 1.f};
    std::string sampleName;
    int         sampleW = 0, sampleH = 0;
    glm::vec4   sampleUvs{0.f};
    bool        samplePublic = false, sampleSplit = false;

    for (Motif const* m : splitMesh) {
        if (!m) continue;
        sampleName   = m->mName.get();
        sampleW      = m->mWidth;
        sampleH      = m->mHeight;
        sampleUvs    = m->mUVs.get();
        samplePublic = m->mIsPublic;
        sampleSplit  = m->mIsSplitMeshPainting;
        unit         = (sampleW >= 16) ? 16 : 1;
        uvs          = sampleUvs;
        break;
    }
    if (sampleName.empty()) {
        for (Motif const* m : motifs) {
            if (!m) continue;
            sampleName   = m->mName.get();
            sampleW      = m->mWidth;
            sampleH      = m->mHeight;
            sampleUvs    = m->mUVs.get();
            samplePublic = m->mIsPublic;
            sampleSplit  = m->mIsSplitMeshPainting;
            unit         = (sampleW >= 16) ? 16 : 1;
            break;
        }
    }

    int const w = model::painting::BloodStrikeBlocksW * unit;
    int const h = model::painting::BloodStrikeBlocksH * unit;

    if (!permanentMotif) {
        permanentMotif = new Motif(
            std::string(model::painting::BloodStrikeMotifName),
            w,
            h,
            uvs,
            /*isPublic=*/false,
            /*isSplitMeshPainting=*/true
        );
    }
    if (!publicPlacementMotif) {
        publicPlacementMotif = new Motif(
            std::string(model::painting::BloodStrikeMotifName),
            w,
            h,
            uvs,
            /*isPublic=*/true,
            /*isSplitMeshPainting=*/true
        );
    }
    if (!containsMotifName(motifs, model::painting::BloodStrikeMotifName)) {
        motifs.push_back(permanentMotif);
    }
    if (!containsMotifName(splitMesh, model::painting::BloodStrikeMotifName)) {
        splitMesh.push_back(permanentMotif);
    }
    if (!loggedRegister.exchange(true)) {
        logger().info(
            "[collab-painting] registered motif='{}' size={}x{} uvs=({},{},{},{}) motifs={} splitMesh={} (sample='{}' {}x{} split={} public={})",
            model::painting::BloodStrikeMotifName,
            w,
            h,
            uvs.x,
            uvs.y,
            uvs.z,
            uvs.w,
            motifs.size(),
            splitMesh.size(),
            sampleName,
            sampleW,
            sampleH,
            sampleSplit,
            samplePublic
        );
    }
}

bool isBloodStrikePaintingItem(ItemStackBase const& stack) {
    if (stack.isNull() || stack.getTypeName() != "minecraft:painting") return false;
    if (!stack.mUserData || !stack.mUserData->contains("EntityTag", Tag::Compound)) return false;
    auto const& entityTag = (*stack.mUserData)["EntityTag"].get<CompoundTag>();
    if (!entityTag.contains("variant", Tag::String)) return false;
    std::string const& variant = static_cast<std::string const&>(entityTag["variant"]);
    return model::painting::isBloodStrikeVariant(variant);
}

using MotifInitFn = void (Motif::Registry::*)(BaseGameVersion const&);
static_assert(std::is_same_v<decltype(&Motif::Registry::init), MotifInitFn>);

using UseOnFn = InteractionResult (ItemStack::*)(Actor&, BlockPos const&, uchar, HandSlot, Vec3 const&, ItemUsedOnEventContext);
static_assert(std::is_same_v<decltype(&ItemStack::useOn), UseOnFn>);

using PlaceHangingFn = bool (Painting::*)(BlockSource&, int);
static_assert(std::is_same_v<decltype(&Painting::$placeHangingEntity), PlaceHangingFn>);

using DropItemFn = void (Painting::*)();
static_assert(std::is_same_v<decltype(&Painting::$dropItem), DropItemFn>);

LL_TYPE_INSTANCE_HOOK(
    MotifRegistryInitHook,
    ll::memory::HookPriority::Normal,
    Motif::Registry,
    &Motif::Registry::init,
    void,
    BaseGameVersion const& baseGameVersion
) {
    origin(baseGameVersion);
    std::lock_guard lock(motifMutex);
    ensureRegisteredLocked();
}

LL_TYPE_INSTANCE_HOOK(
    PaintingUseOnHook,
    ll::memory::HookPriority::Normal,
    ItemStack,
    &ItemStack::useOn,
    InteractionResult,
    Actor&                 entity,
    BlockPos const&        pos,
    uchar                  face,
    HandSlot               handSlot,
    Vec3 const&            clickPos,
    ItemUsedOnEventContext itemUsedOnEventContext
) {
    struct Guard {
        bool& flag;
        bool  prev;
        Guard(bool& f, bool v) : flag(f), prev(f) { flag = v; }
        ~Guard() { flag = prev; }
    };
    bool const match = !entity.getLevel().isClientSide() && isBloodStrikePaintingItem(*this);
    Guard const guard(placingBloodStrike, match);
    return origin(entity, pos, face, handSlot, clickPos, itemUsedOnEventContext);
}

LL_TYPE_INSTANCE_HOOK(
    PaintingPlaceHook,
    ll::memory::HookPriority::Normal,
    Painting,
    &Painting::$placeHangingEntity,
    bool,
    BlockSource& region,
    int          direction
) {
    if (!placingBloodStrike) {
        return origin(region, direction);
    }
    std::lock_guard lock(motifMutex);
    ensureRegisteredLocked();
    if (!permanentMotif || !publicPlacementMotif) {
        return origin(region, direction);
    }
    auto& motifs = Motif::Registry::get().mMotifs.get();
    struct RestoreMotifs {
        std::vector<Motif const*>& target;
        std::vector<Motif const*>  saved;
        explicit RestoreMotifs(std::vector<Motif const*>& t) : target(t), saved(t) {
            target.clear();
            target.push_back(publicPlacementMotif);
        }
        ~RestoreMotifs() { target = std::move(saved); }
    } restore(motifs);

    bool const ok = origin(region, direction);
    if (ok) {
        this->mMotif = permanentMotif;
    }
    return ok;
}

LL_TYPE_INSTANCE_HOOK(
    PaintingDropHook,
    ll::memory::HookPriority::Normal,
    Painting,
    &Painting::$dropItem,
    void
) {
    Motif const* motif = this->mMotif;
    if (motif && model::painting::isBloodStrikeMotif(motif->mName.get())) {
        auto const& level = this->getLevel();
        if (level.getGameRules().getBool(GameRuleId{static_cast<int>(GameRules::GameRulesIndex::DoEntityDrops)}, true)) {
            ItemStack stack;
            stack.reinit("minecraft:painting", 1, 0);
            if (!stack.isNull()) {
                auto tag = std::make_unique<CompoundTag>();
                CompoundTag entityTag;
                entityTag["variant"] = StringTag{std::string(model::painting::BloodStrikeVariantId)};
                (*tag)["EntityTag"]  = std::move(entityTag);

                auto const packs = TaczMod::getInstance().gunPacksSnapshot();
                if (packs) {
                    std::string const title =
                        packs->localize(std::string(model::painting::BloodStrikeItemNameKey), "zh_cn");
                    if (!title.empty()) {
                        CompoundTag disp;
                        disp["Name"]      = StringTag{title};
                        (*tag)["display"] = std::move(disp);
                    }
                }
                stack.setUserData(std::move(tag));
                this->spawnAtLocation(stack, 0.f);
            }
        }
        return;
    }
    origin();
}

bool initHooked  = false;
bool useOnHooked = false;
bool placeHooked = false;
bool dropHooked  = false;

} // namespace

void ensureBloodStrikeMotifRegistered() {
    std::lock_guard lock(motifMutex);
    ensureRegisteredLocked();
}

void enable() {
    ensureBloodStrikeMotifRegistered();
    initHooked  = MotifRegistryInitHook::hook() == 0;
    useOnHooked = PaintingUseOnHook::hook() == 0;
    placeHooked = PaintingPlaceHook::hook() == 0;
    dropHooked  = PaintingDropHook::hook() == 0;
    logger().info(
        "[collab-painting] server hooks motifInit={} useOn={} place={} drop={}",
        initHooked,
        useOnHooked,
        placeHooked,
        dropHooked
    );
}

void disable() {
    if (dropHooked) PaintingDropHook::unhook(), dropHooked = false;
    if (placeHooked) PaintingPlaceHook::unhook(), placeHooked = false;
    if (useOnHooked) PaintingUseOnHook::unhook(), useOnHooked = false;
    if (initHooked) MotifRegistryInitHook::unhook(), initHooked = false;
}

} // namespace tacz::server::collabpainting
