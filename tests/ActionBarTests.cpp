#include <doctest/doctest.h>

#include "client/ui/ActionBar.h"

TEST_CASE("Action bar messages fall back to chat without a current client player and GUI") {
    using namespace tacz::client::ui;
    for (bool hasClient : {false, true}) {
        for (bool currentPlayer : {false, true}) {
            for (bool hasGuiData : {false, true}) {
                auto channel = actionBarChannel(hasClient, currentPlayer, hasGuiData);
                if (hasClient && currentPlayer && hasGuiData) CHECK(channel == MessageChannel::ActionBar);
                else CHECK(channel == MessageChannel::Chat);
            }
        }
    }
}
