#pragma once

#include <atomic>
#include <cstdint>

// Render diagnostics shared by the /tacz command (server side, also in the client DLL for
// single-player) and the client renderer. Only meaningful in single-player.
namespace tacz::debug {

// First-person gun material; see GunRenderer.cpp materialName() for the list.
// 6 (moving-block alphatest) is the one confirmed to show the textured gun.
inline std::atomic<int> gunMaterial{6};

// Draw every quad with both windings, to rule out back-face culling. Off by default: the
// 0.2.3 test showed no missing faces with single-sided quads.
inline std::atomic<bool> gunTwoSided{false};
inline std::atomic<bool> freezePose{false};
inline std::atomic<bool> meshDiagnostics{false}; // expensive read-only comparisons, opt in
inline std::atomic<int> gunRenderPath{1}; // 0 animated CPU bake; 1 immutable rigid meshes + bone matrices
inline std::atomic<bool> gunBlend{true}; // TACZ display transparency + cutout mask compatibility; 0 legacy A/B
inline std::atomic<uint64_t> hudRevision{0}; // one-shot /tacz rdebug hud snapshot, no overlay pollution
inline std::atomic<int> gunSampler{0}; // 0 established upload (default); 1 experimental one-mip/no-drop container
// 0 native depth; 1 isolated GL-style .05..16; 2 isolated .10..16. Diagnostic only.
inline std::atomic<int> gunDepthMode{0};

// Bumped whenever a setting changes so the renderer logs its state once more.
inline std::atomic<int> renderRevision{0};

// Bullet entity sync (/tacz bdebug): 0 Actor::moveTo, 1 Actor::teleport.
inline std::atomic<int> bulletMoveMode{0};

// Multiplies bullet speed, gravity and life stay as in the pack; < 1 gives slow motion.
inline std::atomic<float> bulletSpeedScale{1.0f};

// Global /tacz debug mode toggle (melee range particles, synced from server).
inline std::atomic<bool> debugMode{false};

} // namespace tacz::debug
