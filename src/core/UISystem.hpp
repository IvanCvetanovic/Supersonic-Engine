#pragma once

#include <entt/entt.hpp>

#include "core/UICanvas.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <string>

struct ImFont;

namespace Supersonic {

// What the last Render examined, in the registry context (HK15): the elements its draw loops went over. Each element is examined once a frame however many layers the
// HUD uses (Render gathers them by layer first), so this is the number of UI components the frame had. [Counts] prints it as "UI element visits".
struct UIDrawCounts {
    uint32_t elementVisits{0};
};

// Draws the scene's UI components over the game.
//
// The drawing itself goes through ImGui's draw list rather than a bespoke
// pipeline, for one reason: ImGui already owns a rasterised font atlas, and it
// is the only text in the binary. Writing a second glyph rasteriser to draw the
// same fonts into the same window would be a lot of code to arrive back where
// this starts. The game-facing surface is the components and UICanvas, so the
// renderer underneath can be replaced without a scene noticing.
//
// Called with the rectangle the game occupies on screen - the whole window for
// a packaged game, the viewport panel inside the editor - so a HUD authored in
// the editor sits where it will sit when the game ships.
namespace UISystem {

// Updates every interactive element against the pointer, then draws
// everything. One call rather than an update pass and a draw pass, because the
// two must agree on the rectangle each element occupies - and the surest way
// to have a click target that does not match what is on screen is to compute
// it twice.
// `viewProj` is the camera the viewport is SHOWING, so a world-space label
// lands on the object it names. It must be the same camera the scene was drawn
// with; passing a different one puts every name plate somewhere plausible and
// wrong, which is the hardest kind of wrong to notice.
void Render(entt::registry& registry, const UIRect& gameRect,
            const UICanvas::UIPointer& pointer,
            const UICanvas::UIKeyboard& keyboard,
            const glm::mat4& viewProj);

// Where every stacked element ended up, without drawing anything.
//
// Render computes this and uses it for both the input pass and the draw pass;
// it is public because two other callers have a real claim on the answer. A
// game may want to know where its own HUD landed - to put a tooltip beside a
// button, or to place a world-space marker against a panel edge - and a test
// wants the arithmetic without an ImGui context.
//
// STACKS NEST. A stack that is a child of another stack is measured by its own
// contents and placed inside its parent's slot; only a stack whose parent is
// not a stack is placed against `gameRect`. Depth is capped, so a hierarchy
// with a cycle in it stops rather than hanging the frame.
//
// `font` may be null when nothing in the tree carries text - a dock of panels
// and buttons never measures a glyph. It is dereferenced only for
// UITextComponent, and a null font with text in the tree is a crash rather
// than a guess, because a UI measured with no font is not a UI.
//
// `scale` sizes and `gameRect` places, and they stay separate all the way
// down: an authored unit is the same size at every depth.
//
// `scale` is UICanvas::ScaleOf(registry, gameRect) and nothing else (S13): the registry's UIScaleSettings decide it, and the input pass reads it from the same
// call. A caller that hands in another number lays out a HUD that the input pass cannot hit.
//
// **THE ANSWER IS A VIEW AND NEVER ENTERS THE TICK (S13, ARCHITECTURE.md 10d).** Every number this returns is a float made from a font atlas, the window's size, the display's
// scaling and the C library, and none of them is the same on two machines. A game's C++ (a layer's OnUpdate, a script) must not read a rectangle from here, nor a measured
// width from UIText, to decide anything the simulation does: the tick, the state hash and the replay checkpoints rest on the tick being the same on every machine and every
// window shape. Place a marker or a tooltip in the DRAW pass from this answer; make a decision in the tick from the world's own state, which is the same everywhere.
UICanvas::StackedLayout LayoutStacks(entt::registry& registry, const UIRect& gameRect,
                                     ImFont* font, float scale);

// Is a HUD element that takes the game's tap drawn above (layer, z) at this point of the view ViewportInfo publishes (UIInput::BlockingElementAbove, the stacks laid
// out)? What the app asks for the on-screen controls (HU14).
bool BlockingAbove(entt::registry& registry, ImFont* font, const glm::vec2& point, int32_t layer, int32_t z);

// THE PRE-TICK OWNERSHIP PASS (S14, UIInput.hpp "Who owns the pointer"): once per frame, after the devices are polled and BEFORE the ticks run, decides whether the
// UI owns the pointer and folds the answer into the ViewportInfo the ticks are about to read. UIInput itself needs a layout it cannot make (no ImGui there), so this is
// the half that does: it lays the stacks out afresh, against the rectangle the ViewportInfo in the context names (the one the previous frame's BuildUI published, which
// is right unless the window was resized this very frame) and at UICanvas::ScaleOf, the number Render's two passes use, so a hit target is where it was drawn.
//
// `pointerPosition` and `pointerDown` are the ENGINE's snapshot (Input::MousePosition, Input::IsMouseButtonDown), not ImGui's, and `cursorFree` is false for a
// locked pointer; the pointer is active only while the ViewportInfo says it is over the game and the cursor is free. With no ViewportInfo published nothing is under
// the pointer. Nothing is laid out unless UIInput::PointerOwnerNeeded: a scene of labels pays no more than the call.
//
// Returns whether it computed a layout, which is what the early out is tested by. `font` is ImGui::GetFont(); it is read only for text inside a stack.
bool ResolvePointerOwner(entt::registry& registry, ImFont* font, const glm::vec2& pointerPosition,
                         bool pointerDown, bool cursorFree);

// Asks the registry context's UIImageResolver (core/UIImageFiles.hpp) for every image that names a path, so the files are read and uploaded now and not on the
// first frame that draws them (a new path costs one synchronous read and upload, which is a hitch where a player can see it). Called by the app after a
// scene load. Does nothing with no resolver published, and an image with no path is not asked about.
void PrefetchImages(entt::registry& registry);

// THE SIZE A STRING WILL TAKE (HK15), in PIXELS (not authored units), from the same face lookup and the same ImGui call the drawing code uses: what a game lays a panel
// or a caret against instead of counting letters. `faceName` is a name of core/UIFonts.hpp, the empty one (and a name the table never defined) the default font, as it
// is drawn; `pixelSize` is the drawn size (a component's fontSize * UICanvas::ScaleOf); `wrapWidthPixels` above 0 wraps as UITextComponent::wrapWidth does.
//
// It answers NOTHING (one log line, once per reason) where a number would be a guess: no ImGui context or no frame yet, a face that is defined and not built
// (FlushPending has not run or no file of it could be read), a pixel size that is below 1 or not a number (nothing is drawn), and INSIDE A TICK. That last one is the
// point: a font is the window's and not the same on two machines, so a tick that measured one would not replay (ARCHITECTURE.md 10d). Call it from a layer's OnUpdate.
std::optional<glm::vec2> MeasureText(const entt::registry& registry, const std::string& text, const std::string& faceName, float pixelSize,
                                     float wrapWidthPixels = 0.0f);

} // namespace UISystem

} // namespace Supersonic
