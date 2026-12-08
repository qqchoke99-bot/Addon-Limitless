#pragma once
#include <optional>
#include <string>
#include <string_view>

class IClientInstance;
namespace tacz::pack { struct ResourceId; }

namespace tacz::client::refit {
void enable();
void disable();
void onPackReload();
void open(IClientInstance& client);
std::string status();
// Empty slotType identifies the gun. Attachment slots use their NBT type constants.
std::optional<int> previewLaserColor(pack::ResourceId const& gunId, std::string_view slotType);
} // namespace tacz::client::refit
