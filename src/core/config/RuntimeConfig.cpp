#include "config/RuntimeConfig.h"

#include <atomic>
#include <fstream>
#include <map>
#include <mutex>
#include <vector>

#include <nlohmann/json.hpp>

namespace tacz::config {
namespace {

std::mutex mutex;

std::filesystem::path               clientConfigPath;
model::config::ClientConfig         clientCfg;
bool                                clientInitialized = false;

std::filesystem::path               serverConfigPath;
model::config::ServerGameplayConfig serverCfg;
bool                                serverInitialized = false;

model::config::ServerGameplayConfig syncedCfg;
bool                                hasSyncedServerCfg = false;
bool                                canEditServer      = false;
uint64_t                            syncedWorldToken   = 0;

size_t nextListenerId = 1;
std::map<size_t, std::function<void(model::config::ClientConfig const&)>>         clientListeners;
std::map<size_t, std::function<void(model::config::ServerGameplayConfig const&)>> serverListeners;

std::optional<nlohmann::json> readJsonObject(std::filesystem::path const& path) {
    std::ifstream in(path);
    if (!in) return std::nullopt;
    auto parsed = nlohmann::json::parse(in, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return std::nullopt;
    return parsed;
}

void writeJsonFile(std::filesystem::path const& path, nlohmann::json const& obj) {
    if (path.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path);
    if (out) out << obj.dump(2) << '\n';
}

void migrateLegacyInteractLists(model::config::ServerGameplayConfig& dst, std::filesystem::path const& configDir) {
    if (auto jAim = readJsonObject(configDir / "aim.json")) {
        model::config::mergeLegacyClientInteractLists(dst, *jAim);
    }
    if (auto jCli = readJsonObject(configDir / "client_config.json")) {
        model::config::mergeLegacyClientInteractLists(dst, *jCli);
    }
}

void notifyClient(model::config::ClientConfig const& snapshot) {
    std::vector<std::function<void(model::config::ClientConfig const&)>> callbacks;
    {
        std::lock_guard lock(mutex);
        callbacks.reserve(clientListeners.size());
        for (auto const& [id, cb] : clientListeners) {
            (void)id;
            if (cb) callbacks.push_back(cb);
        }
    }
    for (auto const& cb : callbacks) {
        cb(snapshot);
    }
}

void notifyServer(model::config::ServerGameplayConfig const& snapshot) {
    std::vector<std::function<void(model::config::ServerGameplayConfig const&)>> callbacks;
    {
        std::lock_guard lock(mutex);
        callbacks.reserve(serverListeners.size());
        for (auto const& [id, cb] : serverListeners) {
            (void)id;
            if (cb) callbacks.push_back(cb);
        }
    }
    for (auto const& cb : callbacks) {
        cb(snapshot);
    }
}

} // namespace

void initializeServer(std::filesystem::path const& configDir) {
    model::config::ServerGameplayConfig loaded;
    std::filesystem::path const         target = configDir / "server_gameplay.json";
    if (auto j = readJsonObject(target)) {
        loaded = model::config::serverConfigFromJson(*j);
        bool const hasInteractLists = j->contains("interact_key_whitelist_blocks")
            || j->contains("interact_key_blacklist_blocks")
            || j->contains("interact_key_whitelist_entities")
            || j->contains("interact_key_blacklist_entities");
        if (!hasInteractLists) {
            migrateLegacyInteractLists(loaded, configDir);
            writeJsonFile(target, model::config::toJson(loaded));
        }
    } else {
        if (auto jCrawl = readJsonObject(configDir / "crawl.json")) {
            model::config::mergeLegacyCrawlServerJson(loaded, *jCrawl);
        }
        if (auto jWb = readJsonObject(configDir / "workbench.json")) {
            model::config::mergeLegacyWorkbenchJson(loaded, *jWb);
        }
        if (auto jSrv = readJsonObject(configDir / "server_config.json")) {
            model::config::mergeLegacyServerConfigJson(loaded, *jSrv);
        }
        if (auto jPre = readJsonObject(configDir / "preload.json")) {
            model::config::mergeLegacyPreloadJson(loaded, *jPre);
        }
        migrateLegacyInteractLists(loaded, configDir);
        writeJsonFile(target, model::config::toJson(loaded));
    }
    loaded.clamp();
    {
        std::lock_guard lock(mutex);
        serverConfigPath  = target;
        serverCfg         = loaded;
        serverInitialized = true;
    }
    notifyServer(loaded);
}

void initializeClient(std::filesystem::path const& configDir) {
    model::config::ClientConfig loaded;
    std::filesystem::path const target = configDir / "client_config.json";
    if (auto j = readJsonObject(target)) {
        loaded = model::config::clientConfigFromJson(*j);
    } else {
        if (auto jAim = readJsonObject(configDir / "aim.json")) {
            model::config::mergeLegacyAimJson(loaded, *jAim);
        }
        if (auto jRender = readJsonObject(configDir / "render.json")) {
            model::config::mergeLegacyRenderJson(loaded, *jRender);
        }
        if (auto jHud = readJsonObject(configDir / "hud.json")) {
            model::config::mergeLegacyHudJson(loaded, *jHud);
        }
        if (auto jCrawl = readJsonObject(configDir / "crawl.json")) {
            model::config::mergeLegacyCrawlClientJson(loaded, *jCrawl);
        }
        writeJsonFile(target, model::config::toJson(loaded));
    }
    loaded.clamp();
    {
        std::lock_guard lock(mutex);
        clientConfigPath  = target;
        clientCfg         = loaded;
        clientInitialized = true;
    }
    notifyClient(loaded);
}

model::config::ClientConfig clientConfig() {
    std::lock_guard lock(mutex);
    return clientCfg;
}

void setClientConfig(model::config::ClientConfig cfg, bool persist) {
    cfg.clamp();
    std::filesystem::path pathCopy;
    {
        std::lock_guard lock(mutex);
        clientCfg = cfg;
        pathCopy  = clientConfigPath;
    }
    if (persist && !pathCopy.empty()) {
        writeJsonFile(pathCopy, model::config::toJson(cfg));
    }
    notifyClient(cfg);
}

void resetClientConfig() {
    setClientConfig(model::config::ClientConfig{}, true);
}

model::config::ServerGameplayConfig serverConfig() {
    std::lock_guard lock(mutex);
    return serverCfg;
}

void setServerConfig(model::config::ServerGameplayConfig cfg, bool persist) {
    cfg.clamp();
    std::filesystem::path pathCopy;
    {
        std::lock_guard lock(mutex);
        serverCfg = cfg;
        pathCopy  = serverConfigPath;
    }
    if (persist && !pathCopy.empty()) {
        writeJsonFile(pathCopy, model::config::toJson(cfg));
    }
    notifyServer(cfg);
}

model::config::ServerGameplayConfig activeServerConfig() {
    std::lock_guard lock(mutex);
    if (hasSyncedServerCfg) return syncedCfg;
    if (serverInitialized) return serverCfg;
    return model::config::ServerGameplayConfig{};
}

bool clientCanEditServerConfig() {
    std::lock_guard lock(mutex);
    return canEditServer;
}

void applySyncedServerConfig(model::config::ServerGameplayConfig cfg, bool canEdit, uint64_t worldToken) {
    cfg.clamp();
    {
        std::lock_guard lock(mutex);
        syncedCfg          = cfg;
        hasSyncedServerCfg = true;
        canEditServer      = canEdit;
        syncedWorldToken   = worldToken;
    }
    notifyServer(cfg);
}

void clearSyncedServerConfig() {
    model::config::ServerGameplayConfig active;
    {
        std::lock_guard lock(mutex);
        hasSyncedServerCfg = false;
        canEditServer      = false;
        syncedWorldToken   = 0;
        syncedCfg          = model::config::ServerGameplayConfig{};
        active             = serverInitialized ? serverCfg : model::config::ServerGameplayConfig{};
    }
    notifyServer(active);
}

size_t addClientListener(std::function<void(model::config::ClientConfig const&)> cb) {
    std::lock_guard lock(mutex);
    size_t const    id = nextListenerId++;
    clientListeners.emplace(id, std::move(cb));
    return id;
}

void removeClientListener(size_t id) {
    std::lock_guard lock(mutex);
    clientListeners.erase(id);
}

size_t addServerListener(std::function<void(model::config::ServerGameplayConfig const&)> cb) {
    std::lock_guard lock(mutex);
    size_t const    id = nextListenerId++;
    serverListeners.emplace(id, std::move(cb));
    return id;
}

void removeServerListener(size_t id) {
    std::lock_guard lock(mutex);
    serverListeners.erase(id);
}

} // namespace tacz::config
