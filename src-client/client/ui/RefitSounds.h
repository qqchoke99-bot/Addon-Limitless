#pragma once
#include <string>
#include "model/RefitScreenModel.h"
#include "model/RefitSounds.h"

// Sounds of the refit screen (decisions in model/RefitSounds.h). Call on the client thread.
namespace tacz::client::refit::sounds {

using Refit = tacz::model::refitsounds::Refit;

// The vanilla UI button click ("random.click", what a Bedrock ui button plays) through IClientInstance::playUI.
void click();
// A left press landed on the slot / entry / unload / page controls: clicks like the Java button would.
// overSlot: the point is on a slot button even if the gun does not allow that slot.
void pressed(tacz::model::refit::HitKind kind, bool overSlot);
// Install / uninstall sound of the attachment's display, played at volume 1 and pitch 1 unless the entry says otherwise.
void attachment(std::string const& attachmentId, Refit kind);

} // namespace tacz::client::refit::sounds
