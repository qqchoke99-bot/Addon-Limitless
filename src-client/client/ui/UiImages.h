#pragma once
#include <string>
#include <glm/vec2.hpp>
#include "mc/deps/core/math/Color.h"

class MinecraftUIRenderContext;

namespace tacz::client::hud {
// Draws a PNG (a gun pack or builtin asset path) through the HUD texture cache, so every screen shares one
// upload per world. uv/span are normalised 0..1. Returns false when the cache is not bound to a live world,
// the file is missing or invalid, or the draw failed; callers draw a fallback.
bool drawUiImage(MinecraftUIRenderContext& context, std::string const& path, glm::vec2 pos, glm::vec2 size,
    mce::Color color, float alpha, glm::vec2 uv = {0, 0}, glm::vec2 span = {1, 1});
} // namespace tacz::client::hud
