#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "model/ArmSkinRules.h"
#include "model/SkinMetadataRules.h"
#include "model/SkinPixelRules.h"
#include "model/SkinEvaluationCache.h"

class IClientInstance;
class LocalPlayer;

namespace tacz::client::render {

void enableSkinTextureSource();
void disableSkinTextureSource();
void clearSkinTextureSource(); // revoke selected candidate; callback catalog stays dtor-tracked
void armSkinDiagnostics(int count); // 0 stops; at most 64 decision changes, 30 seconds
void setSkinMetadataStrict(bool strict); // client-only, process-local; default relaxed
bool diagnoseSkinThreads(); // explicit command only; one read-only snapshot, false without a local world

struct RenderSkinTexture {
    std::vector<uint8_t> rgba; // owned CPU bytes; never an engine image pointer
    model::SkinOwnerIdentity pixelOwner;
    model::SkinPixelHeader pixels;
    uint64_t pixelHash = 0;
    bool pixelHeaderRead = false, pixelCopyOk = false;
    std::string fullId, geometry;
    uint64_t revision = 0;
    uint64_t ownerThreadHash = 0;
    uint32_t width = 0, height = 0;
    uint8_t armRaw = 3;
    bool slim = false;
    bool strict = false, metadataRead = false, storedMetadataRead = false;
    model::SkinMetadataFields metadata, storedMetadata;
    model::SkinMetadataDecision metadataDecision, storedMetadataDecision;
    char const* widthSource = "default-steve-unknown-geometry";
    char const* reason = "skin-ref-missing";
    char const* ownerState = "not-checked";
    char const* ownerScope = "none";
    // Only filled when no observation binds to the local skin. Identity scalars, no engine pointers kept.
    std::string associationDiagnostic;
    // Image header of the observed info's own SerializedSkinImpl. Evidence only: pixels come from the local skin.
    model::SkinPixelHeader storedPixels;
};

struct SkinEvaluationMetrics {
    double totalMs = 0, callSiteMs = 0, metadataMs = 0, protectedReadMs = 0, diagnosticMs = 0, formatMs = 0, lockMs = 0;
    uint64_t calls = 0, fullEvaluations = 0, cacheHits = 0, nativeChecks = 0;
    uint64_t formats = 0, readCalls = 0, queryCalls = 0, lockAttempts = 0, lockBusy = 0;
    uint64_t pixelCopies = 0, pixelBytes = 0;
};
SkinEvaluationMetrics skinEvaluationMetrics(); // render-thread cumulative POD counters
void recordSkinEvaluationCallSite(double milliseconds);
uint64_t skinTextureRevision(); // atomic invalidation ticket, no engine access
void recordSkinPixelTextureEvent(bool upload, bool unloaded = true);
void setSkinPixelUploadReason(char const* reason);
void discardRenderSkinPixels(); // current render thread's owned CPU storage only

// Only called from the authorized owning renderFirstPerson/world pass. No global/menu queries.
RenderSkinTexture const& findRenderSkinTexture(IClientInstance& client, LocalPlayer& player);
void diagnoseArmSkin(RenderSkinTexture const& skin, uint64_t world);

} // namespace tacz::client::render
