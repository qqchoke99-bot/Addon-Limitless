#include "client/ui/RefitSounds.h"

#include <random>
#include "ll/api/service/TargetedBedrock.h"
#include "mc/client/game/ClientInstance.h"
#include "client/gameplay/ClientShooter.h"
#include "client/sound/GunSound.h"
#include "mod/TaczMod.h"

namespace tacz::client::refit::sounds {
namespace rs = tacz::model::refitsounds;

void click() {
    auto client = ll::service::getClientInstance();
    if (!client || !shooter::ownsClient(&*client)) return;
    client->playUI(std::string(rs::ClickSound), 1.0f, 1.0f);
}

void pressed(tacz::model::refit::HitKind kind, bool overSlot) {
    if (auto widget = rs::widgetOf(kind, overSlot); widget && rs::playsClick(*widget, rs::Moment::Press)) click();
}

void attachment(std::string const& attachmentId, Refit kind) {
    auto id = pack::ResourceId::parse(attachmentId);
    if (!id) return;
    auto const& packs = TaczMod::getInstance().gunPacks();
    auto const* entry = packs.attachment(*id);
    auto const* display = entry && entry->index.display ? packs.attachmentDisplay(*entry->index.display) : nullptr;
    auto cue = rs::cue(display, kind);
    if (!cue) return;
    thread_local std::mt19937 random{std::random_device{}()};
    std::uniform_real_distribution<float> unit(0.f, 1.f);
    auto playback = rs::resolve(*cue, unit(random), unit(random));
    sound::play(cue->sound, playback.volume, playback.pitch);
}

} // namespace tacz::client::refit::sounds
