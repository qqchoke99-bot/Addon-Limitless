#pragma once
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <glm/vec2.hpp>
#include "model/RefitScreenModel.h"
#include "nbt/GunItem.h"
#include "pack/GunPackLoader.h"

class Font;
class ItemStack;
class MinecraftUIRenderContext;

// The refit screen's attachment variant and slot adapter button columns and laser colour sliders (Java
// GunRefitScreen.addVariantButtons / addSlotAdapterButtons and HSVSliderGroup). Geometry, labels, drag and
// the pending colour edits are in model/RefitButtons.h; the lists come from gun/AttachmentVariants.h.
// This file reads the held gun, draws, and turns presses into actions for RefitScreen.cpp to send.
namespace tacz::client::refit::buttons {

struct Held {
    nbt::GunItemState const& state;
    pack::GunEntry const& entry;
    ItemStack const& stack;
    std::array<std::string, tacz::model::refit::SlotCount> const& installedId; // "" when the slot is empty
    int selected = -1;     // slot whose list is shown
    bool overview = false; // the whole gun is in view (no slot chosen): only the gun's own laser colour is edited
};

// Rebuilds the columns and slider state for this frame. Call before press/drag and again after the selection changes.
void update(tacz::model::refit::Layout const& layout, glm::vec2 size, Held const& held, std::string const& locale);

struct Action {
    enum class Kind { None, SetVariant, SetAdapter };
    bool consumed = false; // the press landed on a button or slider: do not treat it as a slot or entry click
    Kind kind = Kind::None;
    std::string type, id;  // slot type constant and variant / adapter id (empty = Standard / None)
    bool clicked = false;  // an active (not greyed out) button took the press: it plays the UI click, whether or not it can act now
};
// True while the point is on a drawn button or slider (those take the pointer before slots and entries).
bool covers(float x, float y);
// True while the point is on one of the two sliders (Java plays the slider's click when the button goes up there).
bool overSlider(float x, float y);
// Left press. Buttons only act while `enabled`; a slider press starts a drag and sets the value at once.
Action press(float x, float y, bool enabled);
// While a slider is dragged, the value follows pointer x. release() ends the drag.
void drag(float pointerX);
void release();

struct Upload {
    std::string type; // slot type constant, empty = the gun's own colour
    double hue = 0, saturation = 0;
};
// Edited colours not uploaded yet, each returned once. all = false leaves out the target whose sliders are on
// screen (it may still be edited); true is for closing.
std::vector<Upload> takeUploads(bool all);

// The edited colour for a render target. Call under the RefitScreen mutex.
std::optional<int> previewLaserColor(std::string_view slotType);

// Draws the columns and sliders. Returns the tooltip text while the pointer is over a button that has one.
std::optional<std::string> draw(MinecraftUIRenderContext& context, Font& font, glm::vec2 pointer, bool enabled, std::string const& locale);

void reset();

} // namespace tacz::client::refit::buttons
