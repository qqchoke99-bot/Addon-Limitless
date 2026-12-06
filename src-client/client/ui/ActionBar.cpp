#include "client/ui/ActionBar.h"

#include <optional>

#include "ll/api/service/TargetedBedrock.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/gui/GuiData.h"
#include "mc/client/player/LocalPlayer.h"

namespace tacz::client::ui {

void showActionBar(LocalPlayer& player, std::string const& text) {
    auto client = ll::service::getClientInstance();
    // Avoid accessing GUI data after leaving/replacing the caller's world/player.
    bool currentPlayer = client && client->getLocalPlayer() == &player;
    auto* gui = currentPlayer ? client->getGuiData().get().get() : nullptr;
    if (actionBarChannel(static_cast<bool>(client), currentPlayer, gui != nullptr) == MessageChannel::ActionBar) {
        gui->setActionBarMessage(text, std::nullopt);
        return;
    }
    player.displayClientMessage(text, std::nullopt);
}

} // namespace tacz::client::ui
