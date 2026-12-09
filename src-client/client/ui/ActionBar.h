#pragma once

#include <string>

class LocalPlayer;

namespace tacz::client::ui {

enum class MessageChannel { ActionBar, Chat };

constexpr MessageChannel actionBarChannel(bool hasClient, bool currentPlayer, bool hasGuiData) {
    return hasClient && currentPlayer && hasGuiData ? MessageChannel::ActionBar : MessageChannel::Chat;
}

// Call on the client frame thread with a current player; keep chat as a fallback.
void showActionBar(LocalPlayer& player, std::string const& text);

} // namespace tacz::client::ui
