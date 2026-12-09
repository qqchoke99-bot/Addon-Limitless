#include "client/ClientProbe.h"

#include <string>

#include <fmt/format.h>

#include "ll/api/event/EventBus.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/event/command/ClientCommandRegisterEvent.h"
#include "ll/api/io/Logger.h"

#include "mc/server/commands/CommandFlag.h"
#include "mc/server/commands/CommandRegistry.h"

#include "client/sound/GunSound.h"
#include "mod/TaczMod.h"

namespace tacz::client::probe {
namespace {

std::string signatureSummary(CommandRegistry const& registry, std::string const& name) {
    auto it = registry.mSignatures.find(name);
    if (it == registry.mSignatures.end()) return "missing";
    bool syncLocal = (it->second.flags.value & CommandFlagValue::SyncLocal) != CommandFlagValue::None;
    return fmt::format("overloads={}:syncLocal={}", it->second.overloads.size(), syncLocal ? 1 : 0);
}

ll::event::ListenerPtr commandAuditListener;

} // namespace

void enable() {
    auto& bus = ll::event::EventBus::getInstance();
    commandAuditListener = bus.emplaceListener<ll::event::ClientCommandRegisterEvent>(
        [](ll::event::ClientCommandRegisterEvent& event) {
            auto const& registry = event.commandRegistry();
            TaczMod::getInstance().getSelf().getLogger().info(
                "[cmd-audit] sigs={} rules={} tables={} cliversion={} time={} tacz={} taczprobe={}",
                registry.mSignatures.size(),
                registry.mRules.size(),
                registry.mParseTables.size(),
                signatureSummary(registry, "cliversion"),
                signatureSummary(registry, "time"),
                signatureSummary(registry, "tacz"),
                signatureSummary(registry, "taczprobe")
            );
        },
        ll::event::EventPriority::Lowest
    );
}

void disable() {
    if (commandAuditListener) {
        ll::event::EventBus::getInstance().removeListener(commandAuditListener);
        commandAuditListener = nullptr;
    }
    sound::clear();
}

} // namespace tacz::client::probe
