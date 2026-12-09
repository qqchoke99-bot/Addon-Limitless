#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>

#include "model/TaczConfig.h"

namespace tacz::config {

void initializeServer(std::filesystem::path const& configDir);
void initializeClient(std::filesystem::path const& configDir);

model::config::ClientConfig clientConfig();
void                        setClientConfig(model::config::ClientConfig cfg, bool persist = true);
void                        resetClientConfig();

model::config::ServerGameplayConfig serverConfig();
void                                setServerConfig(model::config::ServerGameplayConfig cfg, bool persist = true);

/// Active server config on client: equals synced server config when connected, else defaults.
model::config::ServerGameplayConfig activeServerConfig();
bool                                clientCanEditServerConfig();
void                                applySyncedServerConfig(
    model::config::ServerGameplayConfig cfg,
    bool                                canEdit,
    uint64_t                            worldToken
);
void clearSyncedServerConfig();

size_t addClientListener(std::function<void(model::config::ClientConfig const&)> cb);
void   removeClientListener(size_t id);
size_t addServerListener(std::function<void(model::config::ServerGameplayConfig const&)> cb);
void   removeServerListener(size_t id);

} // namespace tacz::config
