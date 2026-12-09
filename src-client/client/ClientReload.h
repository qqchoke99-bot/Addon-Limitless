#pragma once

#include <cstdint>

namespace tacz::client::reload {

// Dispatches full client cache invalidation onto the client thread after a gun pack reload.
void onPackReload();

// Deduplicates in-process single-player/LAN-host reload so the host's own broadcast packet
// does not reload gunpacks/ a second time while LAN guests still reload on receipt.
void markLocalSequence(uint64_t sequence);
void resetLocalSequence();

} // namespace tacz::client::reload
