#pragma once

// Platform-independent identification for a future *verified* ItemStack bridge.
// The creative generator uses tacz:gun_<pack path>, dropping the pack namespace.
// Therefore different namespaces can collide; never guess in that case. Only feed
// this index identities whose corresponding generated item definitions were shipped;
// a loaded gunpack alone does not prove an item is registered in the behavior pack.
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <nlohmann/json.hpp>
#include "pack/ResourceId.h"

namespace tacz::android {
class HeldGunIdentityIndex {
public:
    explicit HeldGunIdentityIndex(std::vector<pack::ResourceId> const& guns) {
        for (auto const& id : guns) {
            auto const item = std::string("tacz:gun_") + id.path;
            auto [it, inserted] = generated_.try_emplace(item, id);
            if (!inserted && it->second && *it->second != id) it->second.reset();
            known_.emplace(id, true);
        }
    }

    // A decoded user-data view is used only for GunId; it is not a native NBT
    // implementation. Unknown carriers and conflicting identifiers fail closed.
    std::optional<pack::ResourceId> resolve(std::string_view item, nlohmann::json const& tag) const {
        if (!tag.is_object()) return std::nullopt;
        std::optional<pack::ResourceId> tagId;
        if (auto it = tag.find("GunId"); it != tag.end()) {
            if (!it->is_string()) return std::nullopt;
            tagId = pack::ResourceId::parse(it->get<std::string>());
            if (!tagId || !known_.contains(*tagId)) return std::nullopt;
        }
        if (item == "tacz:modern_kinetic_gun") return tagId;
        auto it = generated_.find(std::string(item));
        if (it == generated_.end() || !it->second) return std::nullopt;
        if (tagId && *tagId != *it->second) return std::nullopt;
        return it->second;
    }
private:
    std::map<std::string, std::optional<pack::ResourceId>> generated_;
    std::map<pack::ResourceId, bool> known_;
};
// A raw-name probe may omit the namespace. Even with a matching diagnostic
// GunId snapshot, it is unvalidated and cannot authorize gameplay or writes.
struct ProbeGunCandidate {
    pack::ResourceId id;
    bool assumedNamespace = false;
};
inline std::optional<ProbeGunCandidate> identifyProbedGun(HeldGunIdentityIndex const& index,
                                                           std::string_view rawName,
                                                           nlohmann::json const& tag = nlohmann::json::object()) {
    bool const assumed = rawName.starts_with("gun_") || rawName == "modern_kinetic_gun";
    std::string name = assumed ? std::string("tacz:") + std::string(rawName) : std::string(rawName);
    auto id = index.resolve(name, tag);
    if (!id) return std::nullopt;
    return ProbeGunCandidate{*id, assumed};
}
} // namespace tacz::android
