#include "core/Activation.hpp"
#include "core/UISystem.hpp"

#include "core/Accessibility.hpp"
#include "core/Captions.hpp"
#include "core/UIFieldText.hpp"
#include "core/UIFonts.hpp"

#include "core/Components.hpp"
#include "core/EventQueue.hpp"
#include "core/Localisation.hpp"
#include "core/Log.hpp"
#include "core/UIImageFiles.hpp"
#include "core/TouchControls.hpp"
#include "core/UIInput.hpp"
#include "core/ViewportInfo.hpp"
#include "core/VisionPresentation.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <unordered_map>
#include <vector>

namespace Supersonic {

namespace UISystem {

namespace {

ImU32 toColor(const glm::vec4& color) {
    return ImGui::GetColorU32(ImVec4(color.r, color.g, color.b, color.a));
}

ImVec2 toVec(const glm::vec2& v) { return ImVec2(v.x, v.y); }

// Which layer an element draws on. Absent means zero.
//
// NOT the same field a stack uses to order its children, though it was: see
// UIOrderComponent, where a menu with ranked buttons on a raised layer is the
// case that forced them apart. Within one layer the type order below still
// holds - shapes, panels, buttons, fields, text - so a label still reads on top
// of its own backdrop.
int32_t layerOf(const entt::registry& registry, entt::entity entity) {
    if (const auto* ordering = registry.try_get<UIOrderComponent>(entity)) return ordering->layer;
    return 0;
}

// Every UI element, gathered once a frame by where it draws (HK15): its layer and its z within that layer (UIOrderComponent, absent is zero and zero), and within one
// of those one list per kind, each in the view's own order. The draw loops walk those lists rather than passing over the whole view once per layer, which examined 2,000 elements 80,000 times on a HUD of
// 40 layers and cost about 0.8 ms a frame on the cloud box (tools/bench/ui_bench); the picture is the same, vertex for vertex.
//
// Godot spells the layer CanvasLayer.layer, and Wolf Brigade uses exactly three values: the HUD at the default, the pause menu at 9 and the game-over overlay at 10.
// Without layers a pause menu draws underneath the HUD it is meant to cover, which reads as the menu being broken rather than as a z-order question.
struct LayerElements {
    std::vector<entt::entity> shapes, images, panels, buttons, toggles, sliders, fields, texts;
    std::vector<TouchControls::Placed> widgets;   // the on-screen controls (HU14), drawn after the fields and under the loose text
};

// Keyed by (layer, z), which std::map walks low to high: the layer first, then z inside it.
using DrawRank = std::pair<int32_t, int32_t>;

DrawRank rankOf(const entt::registry& registry, entt::entity entity) {
    const auto* ordering = registry.try_get<UIOrderComponent>(entity);
    return ordering != nullptr ? DrawRank{ordering->layer, ordering->z} : DrawRank{0, 0};
}

std::map<DrawRank, LayerElements> elementsByRank(entt::registry& registry) {
    std::map<DrawRank, LayerElements> ranks;
    for (const entt::entity e : registry.view<UIShapeComponent>()) ranks[rankOf(registry, e)].shapes.push_back(e);
    for (const entt::entity e : registry.view<UIImageComponent>()) ranks[rankOf(registry, e)].images.push_back(e);
    for (const entt::entity e : registry.view<UIPanelComponent>()) ranks[rankOf(registry, e)].panels.push_back(e);
    for (const entt::entity e : registry.view<UIButtonComponent>()) ranks[rankOf(registry, e)].buttons.push_back(e);
    for (const entt::entity e : registry.view<UIToggleComponent>()) ranks[rankOf(registry, e)].toggles.push_back(e);
    for (const entt::entity e : registry.view<UISliderComponent>()) ranks[rankOf(registry, e)].sliders.push_back(e);
    for (const entt::entity e : registry.view<UITextFieldComponent>()) ranks[rankOf(registry, e)].fields.push_back(e);
    for (const entt::entity e : registry.view<UITextComponent>()) ranks[rankOf(registry, e)].texts.push_back(e);
    return ranks;
}

// THE ONE CALL every string of the HUD is measured with, in pixels: the layout pass, the draw loops and MeasureText (HK15), so what a game is told and what is drawn
// cannot drift apart. `wrapPixels` of 0 or less wraps nothing.
ImVec2 textExtent(ImFont* face, float sizePixels, float wrapPixels, const char* text) {
    return face->CalcTextSizeA(sizePixels, FLT_MAX, wrapPixels, text);
}

// --- the labels core/UIText.hpp lays out (HU5) -------------------------------------------------------------------------------------------------------------------
//
// Most labels need none of it (UIText::NeedsLayout) and are measured and drawn by the two ImGui calls above and AddText, exactly as before. The rest are laid out from the
// face's own advances and drawn line by line, and the size the layout reports is what is measured, so the stack, MeasureText and the draw agree for those too.

UIText::Metrics metricsOf(ImFont* face) {
    UIText::Metrics metrics;
    metrics.advance = [face](char32_t code, float size) {
        ImFontBaked* baked = face->GetFontBaked(size);
        // ImWchar is 16 bits: a code point past it has no glyph, and is measured as the replacement it is drawn as.
        const ImWchar glyph = code > 0xFFFF ? static_cast<ImWchar>(0xFFFD) : static_cast<ImWchar>(code);
        return baked->GetCharAdvance(glyph) * (size / baked->Size);   // the scale CalcTextSizeA applies
    };
    metrics.hasGlyph = [face](char32_t code) { return code <= 0xFFFF && face->IsGlyphInFont(static_cast<ImWchar>(code)); };
    return metrics;
}

struct FittedText {
    std::optional<UIText::Result> laid;   // empty: ImGui's own measure and draw
    glm::vec2 size{0.0f};
    float fontSize{0.0f};
    float wrap{0.0f};
};

// `centreLines` centres the lines of a laid-out block (a button's caption); it changes nothing about which labels are laid out.
FittedText fitText(ImFont* face, const std::string& text, UIText::Style style, bool centreLines = false) {
    FittedText out;
    out.fontSize = style.size;
    out.wrap = style.wrapWidth;
    if (style.size >= 1.0f && UIText::NeedsLayout(text, style)) {
        if (centreLines) style.align = UIText::Align::Center;
        out.laid = UIText::Layout(text, style, metricsOf(face));
        out.size = glm::vec2(out.laid->width, out.laid->height());
        out.fontSize = out.laid->size;
    } else {
        const ImVec2 measured = textExtent(face, style.size, style.wrapWidth, text.c_str());
        out.size = glm::vec2(measured.x, measured.y);
    }
    return out;
}

// Draws what fitText measured, with its top left corner at `at`; `drop` above 0 draws a shadow of `shadowColor` that far down and right first.
void drawFitted(ImDrawList* draw, ImFont* face, const FittedText& fitted, const std::string& text, const glm::vec2& at, ImU32 color, float drop = 0.0f,
                ImU32 shadowColor = 0) {
    const auto pass = [&](const glm::vec2& corner, ImU32 ink) {
        if (!fitted.laid) {
            // THE SAME WRAP THE MEASUREMENT USED, and the shadow's too. Three places have to agree about where the lines break: a draw that wrapped where the
            // measurement did not would overflow the box the stack reserved for it, and a shadow that wrapped differently from its own glyphs would read as two
            // overlapping paragraphs.
            draw->AddText(face, fitted.fontSize, toVec(corner), ink, text.c_str(), nullptr, fitted.wrap);
            return;
        }
        const UIText::Result& result = *fitted.laid;
        for (size_t i = 0; i < result.lines.size(); ++i) {
            const UIText::Line& line = result.lines[i];
            draw->AddText(face, result.size, ImVec2(corner.x + line.x, corner.y + result.size * static_cast<float>(i)), ink, line.text.c_str());
        }
    };
    const bool clipped = fitted.laid && fitted.laid->clipWidth > 0.0f;
    if (clipped) {
        // Only the width is being cut: the room above and below is for the glyphs that reach past a line's height.
        const float spare = fitted.laid->size * 0.25f;
        draw->PushClipRect(ImVec2(at.x, at.y - spare), ImVec2(at.x + fitted.laid->clipWidth + drop, at.y + fitted.laid->height() + spare + drop), true);
    }
    if (drop > 0.0f) pass(at + glm::vec2(drop), shadowColor);
    pass(at, color);
    if (clipped) draw->PopClipRect();
}

// `textScale` is the player's (HU10, core/Accessibility.hpp): it grows the letters and nothing else, so a box, a wrap width and a maximum width keep their authored size.
UIText::Style labelStyle(const UITextComponent& text, float scale, float textScale, const UICanvas::UIFlow& flow) {
    UIText::Style style;
    style.size = text.fontSize * scale * textScale;
    // Scaled, because a width is authored at the reference height like every other size here. A wrap width in raw pixels would break at a different word on every
    // display, which is the bug the whole authored-units convention exists to prevent.
    style.wrapWidth = text.wrapWidth * scale;
    style.maxWidth = text.maxWidth * scale;
    style.maxLines = text.maxLines;
    style.overflow = text.overflow;
    style.minScale = text.minFontScale;
    style.align = text.paragraphAlign;
    style.direction = text.direction;
    style.canvasRightToLeft = flow.rightToLeft;
    style.hyphenJoinsNumbers = flow.hyphenJoinsNumbers;
    return style;
}

// A caption, a toggle's caption or a placeholder: one string at a size, read from its first strong letter.
UIText::Style captionStyle(float size, const UICanvas::UIFlow& flow) {
    UIText::Style style;
    style.size = size;
    style.canvasRightToLeft = flow.rightToLeft;
    style.hyphenJoinsNumbers = flow.hyphenJoinsNumbers;
    return style;
}

// A field's text and placeholder: a caption's, read in the field's direction.
UIText::Style fieldStyle(const UITextFieldComponent& field, float size, const UICanvas::UIFlow& flow) {
    UIText::Style style = captionStyle(size, flow);
    style.direction = field.direction;
    return style;
}

// A refused MeasureText says why once per reason and then keeps quiet: a layer that asks every frame must not fill the log.
void refuseMeasure(const std::string& why) {
    static std::set<std::string> said;
    if (said.insert(why).second) SUPERSONIC_LOG_WARN("UISystem") << "MeasureText gives no size: " << why << std::endl;
}

// The face a component names (core/UIFonts.hpp), or `fallback` (the ImGui default font) when it names none, or names one that is not built. The empty name
// answers at once without looking anything up, so a scene that names no font draws and measures with exactly the font it always did.
ImFont* faceOr(const std::string& name, ImFont* fallback) {
    ImFont* named = UIFonts::Resolve(name);
    return named != nullptr ? named : fallback;
}

// The rectangle the layout pass assigned, or the one the element places for
// itself. Mirrors UIInput's helper of the same shape, and exists for the same
// reason: an element inside a stack is no longer using its own anchor, and
// drawing it where the anchor says while hit-testing it where the stack says is
// a click target that does not match the picture.
UIRect placedRect(const UICanvas::StackedLayout& stacked, entt::entity entity, UIAnchor anchor,
                  const glm::vec2& offset, const glm::vec2& size, const UIRect& gameRect,
                  float scale) {
    if (const auto it = stacked.rects.find(entity); it != stacked.rects.end()) return it->second;
    const UIRect own = UICanvas::Place(anchor, offset * scale, size * scale, gameRect);
    return stacked.mirrored ? UICanvas::Mirrored(own, gameRect) : own;   // HU5: a stack's rectangles were reflected already
}

// Confines a draw to an element's inherited clip for as long as it is drawing.
//
// A guard rather than a bare push and pop, because every one of the six draw
// loops below can leave its body early - a zero font size, a projection that
// failed, an empty index range - and a clip pushed without its pop corrupts
// every element drawn after it, including the ones on other layers.
struct ClipScope {
    ImDrawList* list{nullptr};

    ClipScope(ImDrawList* draw, const UICanvas::StackedLayout& stacked, entt::entity entity) {
        const auto it = stacked.clips.find(entity);
        if (it == stacked.clips.end()) return;   // nothing confines this one
        list = draw;

        // Intersected with what is already pushed, which is the game rect and
        // possibly a field's interior. `true` is that intersection.
        list->PushClipRect(toVec(it->second.min), toVec(it->second.max), true);
    }
    ~ClipScope() { if (list != nullptr) list->PopClipRect(); }

    ClipScope(const ClipScope&) = delete;
    ClipScope& operator=(const ClipScope&) = delete;
};

// The element the focus ring is on this frame, or none: navigation on, the ring showing, and the focus naming a live element. UIInput::Update has already validated it
// (an element that hid, was disabled or was clipped away this frame is no longer focused), so this is a read of the answer and not a second opinion.
entt::entity ringedEntity(const entt::registry& registry) {
    const auto* settings = registry.ctx().find<UICanvas::UINavigationSettings>();
    const auto* state = registry.ctx().find<UICanvas::UINavigationState>();
    if (settings == nullptr || state == nullptr || !settings->enabled || !state->ringVisible) return entt::null;
    if (state->focused == entt::null || !registry.valid(state->focused)) return entt::null;
    return state->focused;
}

// Where the ring goes: the focused element's rectangle as it is drawn, and the corner radius to follow (a button's own; the box of a toggle and the bar of a slider are
// square; a field's own). False when the entity is not a button, toggle, slider or text field, or is not drawn.
bool ringTargetOf(const entt::registry& registry, const UICanvas::StackedLayout& stacked, entt::entity entity, const UIRect& gameRect, float scale, UIRect& rect,
                  float& rounding) {
    if (stacked.Hidden(entity) || stacked.Clipped(entity)) return false;
    if (const auto* button = registry.try_get<UIButtonComponent>(entity)) {
        if (!button->visible) return false;
        rect = placedRect(stacked, entity, button->anchor, button->offset, button->size, gameRect, scale);
        rounding = button->cornerRadius * scale;
        return true;
    }
    if (const auto* toggle = registry.try_get<UIToggleComponent>(entity)) {
        if (!toggle->visible) return false;
        rect = placedRect(stacked, entity, toggle->anchor, toggle->offset, toggle->size, gameRect, scale);
        rounding = 0.0f;
        return true;
    }
    if (const auto* slider = registry.try_get<UISliderComponent>(entity)) {
        if (!slider->visible) return false;
        rect = placedRect(stacked, entity, slider->anchor, slider->offset, slider->size, gameRect, scale);
        rounding = 0.0f;
        return true;
    }
    if (const auto* field = registry.try_get<UITextFieldComponent>(entity)) {   // only ever focused where UINavigationSettings::textFields says so
        if (!field->visible) return false;
        rect = placedRect(stacked, entity, field->anchor, field->offset, field->size, gameRect, scale);
        rounding = field->cornerRadius * scale;
        return true;
    }
    return false;
}

// A picture by asset path, drawn into `rect` through the resolver in the registry context (the store's, in a running app): the one routine a button's skin, a toggle's
// two pictures and a slider's three go through (S14). The same rules as a UIImageComponent's, and none of its code: the image block below is left as S13 wrote it.
//   - nothing is drawn, and false is returned, when the path is empty, no resolver is published, or the file cannot be read (or has not been read yet): the caller then
//     draws what it drew before there were pictures, so a widget is never invisible while its art loads;
//   - `border` (texture pixels) cuts the picture nine ways against `textureSize`, or the file's own size when that is zero on either axis, and falls through to one quad
//     when the cut is declined (a zero border, an unknown size, a box too small for its corners);
//   - a file whose .meta asks for Nearest is drawn between the backend's two sampler switches, where it published them;
//   - `uvMin` and `uvMax` crop one quad (a slider's fill shows the filled part of its picture), and are what a tiled picture with no border repeats.
// The quads a framed or tiled picture is cut into: nine at most when stretched, one per tile when the border says tiled. Empty: draw one quad.
std::span<const UICanvas::UIPatch> framePatches(const UIRect& rect, const glm::vec2& textureSize, const UIImageComponent::Border& border, float scale,
                                                const glm::vec2& uvMin, const glm::vec2& uvMax, UICanvas::UIPatch (&nine)[9], std::vector<UICanvas::UIPatch>& tiles) {
    if (border.tiled) {
        UICanvas::TileNine(rect, textureSize, border.left, border.top, border.right, border.bottom, scale, tiles, uvMin, uvMax);
        return tiles;
    }
    if (!border.any()) return {};
    const int count = UICanvas::SliceNine(rect, textureSize, border.left, border.top, border.right, border.bottom, scale, nine);
    return std::span<const UICanvas::UIPatch>(nine, static_cast<std::size_t>(count));
}

bool drawPicture(entt::registry& registry, ImDrawList* draw, const std::string& path, const UIRect& rect, const UIImageComponent::Border& border,
                 const glm::vec2& textureSize, float scale, const glm::vec4& tint, const glm::vec2& uvMin = glm::vec2(0.0f), const glm::vec2& uvMax = glm::vec2(1.0f)) {
    if (path.empty()) return false;
    const UIImageResolver* resolver = registry.ctx().find<UIImageResolver>();
    if (resolver == nullptr || !*resolver) return false;
    const UIImageInfo info = (*resolver)(path);
    if (info.texture == 0) return false;

    glm::vec2 size = textureSize;
    if (!(size.x > 0.0f && size.y > 0.0f)) size = info.size;

    const ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
    const bool crisp = info.nearest && platform.DrawCallback_SetSamplerNearest != nullptr && platform.DrawCallback_SetSamplerLinear != nullptr;
    if (crisp) draw->AddCallback(platform.DrawCallback_SetSamplerNearest, nullptr);

    UICanvas::UIPatch nine[9];
    std::vector<UICanvas::UIPatch> tiles;
    const auto patches = framePatches(rect, size, border, scale, uvMin, uvMax, nine, tiles);
    if (!patches.empty()) {
        for (const UICanvas::UIPatch& patch : patches) {
            draw->AddImage(static_cast<ImTextureID>(info.texture), toVec(patch.rect.min), toVec(patch.rect.max), toVec(patch.uvMin), toVec(patch.uvMax), toColor(tint));
        }
    } else {
        draw->AddImage(static_cast<ImTextureID>(info.texture), toVec(rect.min), toVec(rect.max), toVec(uvMin), toVec(uvMax), toColor(tint));
    }
    if (crisp) draw->AddCallback(platform.DrawCallback_SetSamplerLinear, nullptr);
    return true;
}

// The picture a skin shows for a state: its own, or the normal one when that state has none.
const std::string& skinPathFor(const UIStateSkin& skin, UICanvas::SkinState state) {
    const std::string* own = &skin.normal;
    switch (state) {
    case UICanvas::SkinState::Hover:    own = &skin.hover; break;
    case UICanvas::SkinState::Pressed:  own = &skin.pressed; break;
    case UICanvas::SkinState::Disabled: own = &skin.disabled; break;
    case UICanvas::SkinState::Focused:  own = &skin.focused; break;
    case UICanvas::SkinState::Normal:   break;
    }
    return own->empty() ? skin.normal : *own;
}

// A colour with its alpha scaled, which is how a disabled part is dimmed.
glm::vec4 withAlpha(const glm::vec4& color, float factor) {
    glm::vec4 out = color;
    out.a *= factor;
    return out;
}

// A field that is edited on the screen (UITextFieldComponent::bidiEditing): the line shaped and in the order it is read, the selection behind it and the caret on
// the side of its letter. `shown` is the value, or the placeholder while there is none. It keeps the field's scroll, which UIInput reads for the next click.
void drawEditedField(ImDrawList* draw, ImFont* face, UITextFieldComponent& field, const std::string& shown, const UIRect& rect, float size, float scale,
                     bool mirrored, const UICanvas::UIFlow& flow, bool live) {
    const UIText::Style style = fieldStyle(field, size, flow);
    const UIText::Metrics metrics = metricsOf(face);
    const bool empty = field.text.empty();
    const UIFieldText::Line line = UIFieldText::Layout(shown, style, metrics);
    const float padding = UIFieldText::kPadding * scale;
    const float inner = rect.size().x - 2.0f * padding;
    // With nothing typed the box reads as its placeholder does, so the caret waits at the side the placeholder stands on.
    const bool alignRight = line.rightToLeft || mirrored;
    const float resting = alignRight ? std::max(0.0f, line.width - inner) : 0.0f;
    const float caretInLine = empty ? 0.0f : UIFieldText::CaretX(line, {field.caret, field.caretAfter});
    field.textScroll = empty ? 0.0f : live ? UIFieldText::Scroll(field.textScroll, caretInLine, line.width, inner) : resting;
    const float left = rect.min.x + padding + UIFieldText::Origin(line, alignRight, inner, empty ? resting : field.textScroll);

    draw->PushClipRect(ImVec2(rect.min.x + padding * 0.5f, rect.min.y), ImVec2(rect.max.x - padding * 0.5f, rect.max.y), true);
    if (live && !empty && field.selectionAnchor >= 0 && field.selectionAnchor != field.caret) {
        const ImU32 picked = toColor(withAlpha(field.focusBorderColor, 0.4f));
        for (const auto& [from, to] :
             UIFieldText::Spans(line, std::min(field.selectionAnchor, field.caret), std::max(field.selectionAnchor, field.caret))) {
            draw->AddRectFilled(ImVec2(left + from, rect.min.y + padding * 0.5f), ImVec2(left + to, rect.max.y - padding * 0.5f), picked);
        }
    }
    if (!line.visual.empty()) {
        draw->AddText(face, size, ImVec2(left, (rect.min.y + rect.max.y) * 0.5f - size * 0.5f),
                      toColor(empty ? field.placeholderColor : field.textColor), line.visual.c_str());
    }
    // The same blink as the other fields.
    if (live && std::fmod(ImGui::GetTime(), 1.06) < 0.66) {
        const float caretX = empty ? rect.min.x + padding + (alignRight ? inner : 0.0f) : left + caretInLine;
        draw->AddLine(ImVec2(caretX, rect.min.y + padding), ImVec2(caretX, rect.max.y - padding), toColor(field.textColor), std::max(1.0f, scale));
    }
    draw->PopClipRect();
}

// Fills `stacked.clips` from every panel that confines its descendants.
//
// AFTER the stacks, because a clipping panel inside a stack is placed by the
// stack and its rectangle is not known until then. And OUTSIDE the early
// return above, because a scene can clip without stacking anything at all -
// which is what a plain scrolling list of absolutely-positioned rows is, and
// what the first version of this quietly did not support.
//
// Intersected down the chain, so nested clips compose: a panel inside a panel
// is confined by both, and an intersection that closes to nothing means the
// element is inside something scrolled entirely out of view.
// Whether any panel confines its children. One view iteration, which is what a
// scene that uses no clipping pays before anything is looked up or built.
bool anyPanelClips(entt::registry& registry) {
    for (auto [entity, panel] : registry.view<UIPanelComponent>().each()) {
        (void)entity;
        if (panel.clipsChildren) return true;
    }
    return false;
}

void resolveClips(entt::registry& registry, const UIRect& gameRect, float scale,
                  const std::unordered_map<entt::entity, std::vector<entt::entity>>& childrenOf,
                  UICanvas::StackedLayout& stacked) {
    auto panels = registry.view<UIPanelComponent>();

    // Nothing clips, so nothing is looked up.
    if (!anyPanelClips(registry)) return;

    // Depth-first from each clipping panel, carrying the intersection down.
    // Bounded the same way the measure is, and for the same reason: a cycle is
    // unreachable because an entity has one parent, so the cap is for
    // legitimate depth.
    std::function<void(entt::entity, const UIRect&, int)> confine =
        [&](entt::entity parent, const UIRect& area, int depth) {
        if (depth > 16) return;

        const auto it = childrenOf.find(parent);
        if (it == childrenOf.end()) return;

        for (const entt::entity child : it->second) {
            // Assigned rather than merged with whatever is already recorded,
            // because nothing can be: an entity has ONE parent, so it belongs
            // to one chain and this walk reaches it once. A merge here would
            // be a guard against a second visit that cannot happen, and a
            // mutation deleting it changed no answer - which is how a
            // condition that cannot be false announces itself.
            //
            // The composition that DOES happen is one level down, where a
            // child that clips narrows what its own children get.
            const UIRect inherited = area;
            stacked.clips[child] = inherited;

            // The child's own clip, if it has one, narrows what ITS children
            // get - but not what the child itself is confined to, because a
            // panel does not clip itself.
            UIRect passedDown = inherited;
            if (const auto* childPanel = registry.try_get<UIPanelComponent>(child);
                childPanel != nullptr && childPanel->clipsChildren) {
                const UIRect own = UICanvas::Stretch(
                    placedRect(stacked, child, childPanel->anchor, childPanel->offset,
                               childPanel->size, gameRect, scale),
                    gameRect, childPanel->fillWidth, childPanel->fillHeight);
                passedDown.min = glm::max(passedDown.min, own.min);
                passedDown.max = glm::min(passedDown.max, own.max);
            }

            confine(child, passedDown, depth + 1);
        }
    };

    for (auto [entity, panel] : panels.each()) {
        if (!panel.clipsChildren) continue;

        // A clipping panel underneath ANOTHER CLIPPING PANEL is reached by the
        // recursion above with its ancestor's area already applied; starting
        // it again from the screen here would widen it back out, which is the
        // same double-placement trap the stack loop guards against.
        //
        // The test is whether an ANCESTOR CLIPS, not whether there is a parent
        // at all. The first version asked the second question, so a clipping
        // panel whose parent was an ordinary container - a scroll view inside
        // a plain menu frame, which is the shape a real HUD has - was skipped
        // as a root, never reached by any recursion, and quietly clipped
        // nothing. A mutation found the dead code that was hiding it.
        bool clippedByAnAncestor = false;
        entt::entity walk = entity;
        for (int depth = 0; depth <= 16; ++depth) {
            const auto* hierarchy = registry.try_get<HierarchyComponent>(walk);
            if (hierarchy == nullptr || hierarchy->parent == entt::null ||
                !registry.valid(hierarchy->parent)) {
                break;
            }
            walk = hierarchy->parent;

            const auto* ancestor = registry.try_get<UIPanelComponent>(walk);
            if (ancestor != nullptr && ancestor->clipsChildren) {
                clippedByAnAncestor = true;
                break;
            }
        }
        if (clippedByAnAncestor) continue;

        const UIRect own = UICanvas::Stretch(
            placedRect(stacked, entity, panel.anchor, panel.offset, panel.size, gameRect, scale),
            gameRect, panel.fillWidth, panel.fillHeight);
        confine(entity, own, 0);
    }
}

// What an element shows (HU4): its literal, or the string of its key in the registry's Localisation (a game with no string tables has none). `scratch` holds a looked-up
// string; the literal path builds nothing. Layout, hit areas and drawing all come through here, so that what is drawn is what was measured.
const std::string& shownText(const Localisation* strings, const std::string& literal, const std::string& key, const std::vector<TextArg>& args, std::string& scratch) {
    if (strings == nullptr || key.empty()) return literal;
    scratch = strings->Text(key, args);
    return scratch;
}

// Runs every stack and records where each child ended up.
//
// Measuring is why this lives here rather than in UICanvas: a label's size is
// whatever the font says it is, and the font is an ImGui object. Panels,
// buttons and fields carry an authored size and need no measuring at all.
//
// The result is computed ONCE and used by both the input pass and the draw
// pass. Letting each derive it would be two places that have to agree about
// where a button is, which is the failure UISystem.hpp's header already warns
// about for anchors and would be worse here. The clips it now carries are the
// same argument one step further: a clip the two passes disagreed about is a
// row you cannot see and can still click.
UICanvas::StackedLayout layoutStacksImpl(entt::registry& registry, const UIRect& gameRect,
                                         ImFont* font, float scale) {
    UICanvas::StackedLayout stacked;

    auto stacks = registry.view<UIStackComponent>();
    const bool anyStacks = stacks.begin() != stacks.end();

    // SWITCHED-OFF ENTITIES (core/Activation.hpp) join the hidden set, themselves and everything under them, and that is
    // the whole of what the UI does with the flag: every draw and hit site already tests stacked.Hidden(entity), and both
    // passes share this one layout. It has to happen BEFORE the early return below, or a scene with an inactive panel and no
    // stack would draw it.
    const bool anyInactive = Activation::Any(registry);

    // HU5: what the direction settings and the language amount to. The stacks are laid out left to right and reflected once, at the end.
    const UICanvas::UIFlow flow = UICanvas::FlowOf(registry);

    // Nothing to lay out and nothing to clip is nothing to do, said here
    // before the hierarchy is walked. The child map below is of EVERY parented
    // entity in the scene, the 3D ones included - a map node and a vector per
    // parent, per frame - and a scene with no stack and no clipping panel
    // built it to hand to a pass that returned without reading it.
    if (!anyStacks && !anyPanelClips(registry) && !anyInactive) {
        stacked.mirrored = flow.rightToLeft;
        return stacked;
    }

    // Children by parent, gathered ONCE and needed by both halves below.
    std::unordered_map<entt::entity, std::vector<entt::entity>> childrenOf;
    for (auto [entity, hierarchy] : registry.view<HierarchyComponent>().each()) {
        if (hierarchy.parent == entt::null) continue;
        childrenOf[hierarchy.parent].push_back(entity);
    }

    if (anyInactive) {
        // Each switched-off entity and all its descendants. The insert doubles as the cycle guard, and the set is only
        // ever asked about, never walked, so the order the pool yields them in cannot reach anything.
        std::vector<entt::entity> pending;
        for (const entt::entity root : registry.view<const InactiveComponent>()) {
            if (!stacked.hidden.insert(root).second) continue;
            pending.push_back(root);
            while (!pending.empty()) {
                const entt::entity parent = pending.back();
                pending.pop_back();
                const auto it = childrenOf.find(parent);
                if (it == childrenOf.end()) continue;
                for (const entt::entity child : it->second) {
                    if (stacked.hidden.insert(child).second) pending.push_back(child);
                }
            }
        }
    }

    if (!anyStacks) {
        // NO STACKS IS NOT NO LAYOUT ANY MORE. Clipping is decided by the
        // hierarchy rather than by any stack, so a scene that confines a
        // column of absolutely-positioned rows - which is what a scrolling
        // list without a stack is - has to reach the pass below.
        stacked.mirrored = flow.rightToLeft;
        resolveClips(registry, gameRect, scale, childrenOf, stacked);
        return stacked;
    }

    const Localisation* const strings = registry.ctx().find<Localisation>();
    const float textScale = Accessibility::TextScale(registry);

    // What one element measures, in authored units.
    //
    // A NESTED STACK MEASURES ITS OWN CONTENTS, which is the whole of what was
    // missing: the chain below used to test text, panel, button and field and
    // stop, so a stack inside a stack failed every branch, was skipped, and
    // then laid itself out against the SCREEN - landing on top of whatever its
    // parent had put there. Nothing reported it, because both passes agreed.
    //
    // Recursive, and bounded by a depth limit. NOT for cycles - those are
    // unreachable, because an entity has one parent, so every member of a
    // cycle has a stack for a parent and is skipped by the root test below
    // before any of this runs. The cap is for legitimate DEPTH, and it is the
    // one thing here a malformed-but-acyclic tree could otherwise run away
    // with.
    std::function<bool(entt::entity, int, glm::vec2&)> measure =
        [&](entt::entity entity, int depth, glm::vec2& out) -> bool {
        if (depth > 16) return false;
        // A switched-off element takes no row: its siblings close up as if it were not there. Only when something IS switched off:
        // the hidden set also holds everything under a hidden stack, and a scene that switches nothing off lays out exactly the
        // entries it did before the flag existed (a stack under a panel under a hidden stack is a root, and its children are placed).
        if (anyInactive && stacked.Hidden(entity)) return false;

        if (const auto* text = registry.try_get<UITextComponent>(entity)) {
            if (!text->visible) return false;
            // Measured at the authored size and divided back out, because
            // LayoutStack works in authored units and applies scale itself.
            //
            // AND MEASURED WRAPPED, which is the half that makes a wrapped
            // label usable inside a stack: the height a paragraph needs is
            // the answer to the wrap rather than something the author knows
            // in advance, so a stack that measured it unwrapped would reserve
            // one line and let the rest print over whatever came next.
            std::string scratch;
            out = fitText(faceOr(text->font, font), shownText(strings, text->text, text->textKey, text->args, scratch), labelStyle(*text, scale, textScale, flow)).size / scale;
            return true;
        }
        if (const auto* panel = registry.try_get<UIPanelComponent>(entity)) {
            if (!panel->visible) return false;
            out = panel->size;
            return true;
        }
        if (const auto* image = registry.try_get<UIImageComponent>(entity)) {
            if (!image->visible) return false;
            out = image->size;
            return true;
        }
        if (const auto* button = registry.try_get<UIButtonComponent>(entity)) {
            // The `visible` check the four branches above have, which these two
            // did not. Without it a hidden button was measured in and given a
            // rectangle, then skipped by the draw pass - a hole exactly its own
            // size, with everything below pushed down by the hole plus a
            // separation. Wolf Brigade's main menu hides one 440x104 button
            // inside a twelve-child column whenever there is no run to
            // continue, so its boot screen sat off centre.
            if (!button->visible) return false;
            out = button->size;
            return true;
        }
        if (const auto* field = registry.try_get<UITextFieldComponent>(entity)) {
            if (!field->visible) return false;
            out = field->size;
            return true;
        }
        // A toggle and a slider are their authored size, and a hidden one takes no row (S14).
        if (const auto* toggle = registry.try_get<UIToggleComponent>(entity)) {
            if (!toggle->visible) return false;
            out = toggle->size;
            return true;
        }
        if (const auto* slider = registry.try_get<UISliderComponent>(entity)) {
            if (!slider->visible) return false;
            out = slider->size;
            return true;
        }
        if (const auto* nested = registry.try_get<UIStackComponent>(entity)) {
            if (!nested->visible) return false;

            const auto it = childrenOf.find(entity);
            if (it == childrenOf.end()) return false;

            std::vector<glm::vec2> sizes;
            for (entt::entity child : it->second) {
                glm::vec2 childSize(0.0f);
                if (measure(child, depth + 1, childSize)) sizes.push_back(childSize);
            }
            if (sizes.empty()) return false;

            out = UICanvas::MeasureStack(sizes, nested->horizontal, nested->spacing);
            return true;
        }
        return false;
    };

    // One stack, into the area it was given. Recurses so a nested stack is
    // placed inside its parent's slot rather than against the screen.
    std::function<void(entt::entity, const UIStackComponent&, const UIRect&, int)> place =
        [&](entt::entity stackEntity, const UIStackComponent& stack, const UIRect& area,
            int depth) {
        if (depth > 16) return;

        const auto it = childrenOf.find(stackEntity);
        if (it == childrenOf.end()) return;

        struct Child {
            entt::entity entity{entt::null};
            glm::vec2 size{0.0f};
            int32_t order{0};
        };
        std::vector<Child> children;

        for (entt::entity child : it->second) {
            glm::vec2 size(0.0f);
            if (!measure(child, depth + 1, size)) continue;
            const auto* ordering = registry.try_get<UIOrderComponent>(child);
            children.push_back(Child{child, size, ordering ? ordering->order : 0});
        }
        if (children.empty()) return;

        // Stable, so children nobody ranked keep the order the view produced -
        // the same rule the renderer's sort key follows.
        std::stable_sort(children.begin(), children.end(),
                         [](const Child& left, const Child& right) {
                             return left.order < right.order;
                         });

        std::vector<glm::vec2> sizes;
        sizes.reserve(children.size());
        for (const Child& child : children) sizes.push_back(child.size);

        // The AREA places and the game rect's SCALE sizes. Passing the area as
        // both would shrink a nested row's contents in proportion to the row.
        const std::vector<UIRect> rects =
            UICanvas::LayoutStack(sizes, stack.horizontal, stack.spacing, stack.anchor,
                                  stack.offset, area, scale);

        for (size_t i = 0; i < children.size() && i < rects.size(); ++i) {
            stacked.rects[children[i].entity] = rects[i];

            if (const auto* nested = registry.try_get<UIStackComponent>(children[i].entity)) {
                place(children[i].entity, *nested, rects[i], depth + 1);
            }
        }
    };

    // A HIDDEN STACK TAKES ITS WHOLE SUBTREE WITH IT.
    //
    // Skipping it below is not enough, and the difference is not subtle. Its
    // children never get a rectangle, and an element without one falls back to
    // placing itself from its own anchor - correct for an element that was
    // never in a container, wrong for one whose container is hidden.
    // UIButtonComponent::anchor defaults to Center with a zero offset, so
    // hiding a menu did not remove it: every button in it landed on the middle
    // of the screen, on top of one another, invisible and still clickable over
    // whatever was really there. That is how the game opens a modal - hide the
    // menu, show the box - in three separate screens.
    //
    // Every hidden stack, not only the roots: a hidden stack nested in a
    // visible one is skipped by `measure` and strands its children the same
    // way. The insert doubles as the cycle guard, so a malformed parent chain
    // stops rather than recurring.
    std::function<void(entt::entity, int)> suppress = [&](entt::entity entity, int depth) {
        if (depth > 16) return;
        const auto it = childrenOf.find(entity);
        if (it == childrenOf.end()) return;
        for (entt::entity child : it->second) {
            if (!stacked.hidden.insert(child).second) continue;
            suppress(child, depth + 1);
        }
    };

    for (auto [stackEntity, stack] : stacks.each()) {
        if (!stack.visible) suppress(stackEntity, 0);
    }

    // Only ROOTS start from the screen. A stack whose parent is itself a stack
    // is reached by recursion, with its parent's slot as its area - running it
    // here as well would place it twice and the second answer would win.
    //
    // WHICH answer wins depends on entt's view order, and this file already
    // says elsewhere that that order is not a contract. So removing this skip
    // is a bug whose symptom is non-deterministic, and a test cannot pin it -
    // the suite covers the containment invariant it protects instead. Said
    // here so the guard is not mistaken for something the tests are watching.
    for (auto [stackEntity, stack] : stacks.each()) {
        if (!stack.visible) continue;
        // A stack that is switched off, or hangs under something that is, is not laid out (see `measure`: only when something is).
        if (anyInactive && stacked.Hidden(stackEntity)) continue;

        const auto* hierarchy = registry.try_get<HierarchyComponent>(stackEntity);
        if (hierarchy != nullptr && hierarchy->parent != entt::null &&
            registry.valid(hierarchy->parent) &&
            registry.try_get<UIStackComponent>(hierarchy->parent) != nullptr) {
            continue;
        }

        place(stackEntity, stack, gameRect, 0);
    }

    // RIGHT TO LEFT (HU5): the finished layout is reflected as a whole, and before any clipping is decided from it.
    if (flow.rightToLeft) {
        for (auto& [entity, rect] : stacked.rects) rect = UICanvas::Mirrored(rect, gameRect);
        stacked.mirrored = true;
    }

    // LAST, because a clipping panel placed by a stack has no rectangle until
    // the stacks have run.
    resolveClips(registry, gameRect, scale, childrenOf, stacked);

    return stacked;
}

// Where a UI entity sits in the world.
//
// The resolved world transform when there is one, so a label parented to a unit
// follows it through the hierarchy rather than through anybody copying a
// position every frame. Falls back to the local transform for an entity the
// transform pass has not reached yet - a label created this frame, which is
// exactly what a floating damage number is.
glm::vec3 worldPositionOf(const entt::registry& registry, entt::entity entity) {
    if (const auto* world = registry.try_get<WorldTransformComponent>(entity)) {
        return glm::vec3(world->matrix[3]);
    }
    if (const auto* local = registry.try_get<TransformComponent>(entity)) {
        return local->position;
    }
    return glm::vec3(0.0f);
}

} // namespace

UICanvas::StackedLayout LayoutStacks(entt::registry& registry, const UIRect& gameRect,
                                     ImFont* font, float scale) {
    return layoutStacksImpl(registry, gameRect, font, scale);
}

bool BlockingAbove(entt::registry& registry, ImFont* font, const glm::vec2& point, int32_t layer, int32_t z) {
    const auto* viewport = registry.ctx().find<ViewportInfo>();
    if (viewport == nullptr || !(viewport->rect.size().x >= 1.0f && viewport->rect.size().y >= 1.0f) || !UICanvas::HudVisible(registry)) return false;
    const UIRect rect = viewport->rect;
    const float scale = UICanvas::ScaleOf(registry, rect);
    return UIInput::BlockingElementAbove(registry, rect, scale, layoutStacksImpl(registry, rect, font, scale), point, layer, z);
}

std::optional<glm::vec2> MeasureText(const entt::registry& registry, const std::string& text, const std::string& faceName, float pixelSize,
                                     float wrapWidthPixels) {
    if (EventQueue::InTick(registry)) {
        refuseMeasure("it was asked inside a tick, and a font's width is the window's and not the same on two machines");
        return std::nullopt;
    }
    if (ImGui::GetCurrentContext() == nullptr || ImGui::GetFont() == nullptr) {
        refuseMeasure("there is no ImGui context with a frame to measure in");
        return std::nullopt;
    }
    if (!(pixelSize >= 1.0f) || !std::isfinite(pixelSize)) {
        refuseMeasure("the pixel size is below 1 or not a number");
        return std::nullopt;
    }
    if (!faceName.empty() && UIFonts::Has(faceName) && UIFonts::Resolve(faceName) == nullptr) {
        refuseMeasure("the face '" + faceName + "' is defined and not built");
        return std::nullopt;
    }
    UIText::Style style = captionStyle(pixelSize * Accessibility::TextScale(registry), UICanvas::FlowOf(registry));
    style.wrapWidth = wrapWidthPixels;
    return fitText(faceOr(faceName, ImGui::GetFont()), text, style).size;
}

bool ResolvePointerOwner(entt::registry& registry, ImFont* font, const glm::vec2& pointerPosition,
                         bool pointerDown, bool cursorFree) {
    const auto* viewport = registry.ctx().find<ViewportInfo>();

    UICanvas::UIPointer pointer;
    pointer.position = pointerPosition;
    pointer.down = pointerDown;
    // Active only while the window says the pointer is over the game, and the cursor is a cursor at all. The rectangle is the one the frame before published.
    // A finger an on-screen control has claimed (HU14) is the control's: it takes nothing from the game, which does not see it anyway.
    pointer.active = viewport != nullptr && viewport->pointerOverGame && cursorFree && !Input::PointerClaimed();
    const UIRect rect = viewport != nullptr ? viewport->rect : UIRect{};

    // The layout, only when something can own the pointer and there is a rectangle to lay it out in. An empty one is not read by UIInput in the other case.
    UICanvas::StackedLayout stacked;
    bool laidOut = false;
    const glm::vec2 size = rect.size();
    if (viewport != nullptr && size.x >= 1.0f && size.y >= 1.0f && UIInput::PointerOwnerNeeded(registry)) {
        stacked = layoutStacksImpl(registry, rect, font, UICanvas::ScaleOf(registry, rect));
        laidOut = true;
    }

    UIInput::ResolvePointerOwner(registry, rect, pointer, stacked);

    // The other fingers (HU14), for a game that asked: followed, and claimed where they landed on the HUD, before the ticks read any input. The pointer's own finger
    // (the one where the mouse is while its button is down) stays the pointer's.
    if (registry.ctx().contains<UICanvas::UIMultiTouchSettings>()) {
        Input::ClaimContacts(UIInput::UpdateFingers(registry, laidOut ? rect : UIRect{}, stacked, Input::DeviceContacts(), [&](const Contact& contact) {
            return Input::ContactClaimed(contact.id) || (pointerDown && contact.position == pointerPosition);
        }));
    }
    return laidOut;
}

// HU10: the captions of the sounds that are being heard, at the bottom middle of the game rectangle (above its safe area), each on a box, over everything else of the
// HUD and whether or not the HUD is shown. What to say is AudioSystem's (ShownCaptions); the player's size and backing are AccessibilitySettings.
static void drawCaptions(entt::registry& registry, const UIRect& gameRect) {
    const ShownCaptions* shown = registry.ctx().find<ShownCaptions>();
    if (shown == nullptr || shown->keys.empty()) return;
    const AccessibilitySettings settings = Accessibility::Of(registry);
    ImDrawList* draw = settings.captions && gameRect.size().x >= 1.0f && gameRect.size().y >= 1.0f ? ImGui::GetWindowDrawList() : nullptr;
    if (draw == nullptr) return;
    const float scale = UICanvas::ScaleOf(registry, gameRect);
    const Localisation* const strings = registry.ctx().find<Localisation>();
    // In the face the captions file names (CaptionTracks::Font), as a label is in its own: the default font has no kana and no Arabic.
    const CaptionTracks* const tracks = registry.ctx().find<CaptionTracks>();
    ImFont* const face = faceOr(tracks != nullptr ? tracks->Font() : std::string(), ImGui::GetFont());
    UIText::Style style = captionStyle(settings.captionSize * scale * settings.textScale, UICanvas::FlowOf(registry));
    style.wrapWidth = std::min(1400.0f * scale, gameRect.size().x * 0.9f);
    const auto* touch = registry.ctx().find<TouchControls::TouchState>();
    const glm::vec2 pad = glm::vec2(12.0f, 6.0f) * scale;
    const ImU32 backing = IM_COL32(0, 0, 0, static_cast<int>(settings.captionBacking * 255.0f + 0.5f));
    const float centre = (gameRect.min.x + gameRect.max.x) * 0.5f;
    float bottom = gameRect.max.y - (touch != nullptr ? touch->safeInsets.w : 0.0f) - 60.0f * scale;

    draw->PushClipRect(toVec(gameRect.min), toVec(gameRect.max), true);
    for (auto key = shown->keys.rbegin(); key != shown->keys.rend(); ++key) {   // the newest line lowest
        const std::string text = strings != nullptr ? strings->Text(*key, {}) : *key;
        const FittedText fitted = fitText(face, text, style, true);
        const glm::vec2 size = fitted.size + pad * 2.0f;
        const glm::vec2 at(centre - size.x * 0.5f, bottom - size.y);
        if (backing >> IM_COL32_A_SHIFT) draw->AddRectFilled(toVec(at), toVec(at + size), backing, 6.0f * scale);
        drawFitted(draw, face, fitted, text, at + pad, IM_COL32_WHITE);
        bottom = at.y - 6.0f * scale;
    }
    draw->PopClipRect();
}

void Render(entt::registry& registry, const UIRect& gameRect,
            const UICanvas::UIPointer& given,
            const UICanvas::UIKeyboard& keyboard,
            const glm::mat4& viewProj) {
    // HK15: what [Counts] reads. Zeroed first, so every way out of this function (a hidden HUD, no window, no rectangle) says nothing was examined.
    registry.ctx().insert_or_assign(UIDrawCounts{});

    // A finger an on-screen control has claimed (HU14) is not the HUD's: the window's own pointer (ImGui's) still says it is down.
    UICanvas::UIPointer pointer = given;
    if (Input::PointerClaimed()) pointer.active = false;

    // A HIDDEN HUD (UICanvas::UIHudSettings) draws nothing and lays nothing out, and the input pass still runs: it is what lets go of every flag, focus and drag the
    // shown HUD left behind, so nothing stays held until the day it is shown again.
    if (!UICanvas::HudVisible(registry)) {
        UIInput::Update(registry, gameRect, pointer, keyboard, UICanvas::StackedLayout{});
        drawCaptions(registry, gameRect);   // captions are what a sound says, not part of the HUD: a hidden one keeps them
        return;
    }

    const glm::vec2 screenSize = gameRect.size();
    if (screenSize.x < 1.0f || screenSize.y < 1.0f) return;

    // The window's own draw list rather than the foreground one, so the HUD
    // obeys ImGui's stacking: over the game image, under anything the user has
    // floating above the viewport while authoring it.
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (!draw) return;

    // Clipped to the game rectangle. In the editor that is the viewport panel,
    // and without this a HUD anchored to the bottom of the screen would spill
    // across the inspector below it.
    draw->PushClipRect(toVec(gameRect.min), toVec(gameRect.max), true);

    const float scale = UICanvas::ScaleOf(registry, gameRect);

    ImFont* font = ImGui::GetFont();
    const Localisation* const strings = registry.ctx().find<Localisation>();
    const float textScale = Accessibility::TextScale(registry);   // HU10
    std::string scratch;

    // Layout BEFORE input, and input before drawing. A stacked button has to
    // be hit-tested against where the stack put it, and drawn there too - all
    // three from one answer.
    const UICanvas::StackedLayout stacked = layoutStacksImpl(registry, gameRect, font, scale);
    const UICanvas::UIFlow flow = UICanvas::FlowOf(registry);   // HU5: which way captions read, and whether widgets are mirrored (stacked.mirrored)

    // Before drawing, so a button drawn this frame reflects the pointer this
    // frame rather than lagging it by one. A field edited on the screen is laid out for it in its own face, as it is drawn below.
    UIInput::Update(registry, gameRect, pointer, keyboard, stacked, [&](const UITextFieldComponent& field, const std::string& value) {
        return UIFieldText::Layout(value, fieldStyle(field, field.fontSize * scale * textScale, flow), metricsOf(faceOr(field.font, font)));
    });

    // The focus navigation ended Update with (S14): which element, if any, wears the ring and the button's focused picture this frame.
    const entt::entity ringed = ringedEntity(registry);

    uint32_t visits = 0;   // elements the loops below examine

    // Once per layer and z, low to high, so a pause menu covers the HUD it is drawn
    // over. Within a layer and z: shapes, then panels, then text, so a label always
    // reads on top of its backdrop regardless of the order the entities happen
    // to be in, and a selection marker stays under the HUD it is not part of.
    std::map<DrawRank, LayerElements> ranks = elementsByRank(registry);
    {
        // Where the frame's work put the safe area (TouchControls::Update), so what is drawn is what a finger finds.
        const auto* touch = registry.ctx().find<TouchControls::TouchState>();
        const glm::vec4 insets = touch != nullptr ? touch->safeInsets : glm::vec4(0.0f);
        for (const TouchControls::Placed& widget : TouchControls::Layout(registry, gameRect, insets, scale)) {
            ranks[DrawRank{widget.layer, widget.z}].widgets.push_back(widget);
        }
    }
    for (auto rank = ranks.begin(); rank != ranks.end(); ++rank) {
        const int32_t layer = rank->first.first;
        const LayerElements& elements = rank->second;
    for (const entt::entity entity : elements.shapes) {
        auto& shape = registry.get<UIShapeComponent>(entity);
        ++visits;
        if (!shape.visible || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
        const ClipScope clip(draw, stacked, entity);

        // The anchor point, in pixels. Everything below is measured from here.
        glm::vec2 origin(0.0f);
        if (shape.worldSpace) {
            // A marker over a unit the fog of war hides, when the game asks (core/FogExtras.hpp).
            if (FogHidesPart(registry, entity, &FogExtras::worldUi)) continue;
            glm::vec3 projected(0.0f);
            if (!UICanvas::ProjectToScreen(viewProj, worldPositionOf(registry, entity), gameRect,
                                           projected)) {
                // Behind the camera or outside the depth range. Drawn anyway, a
                // marker behind the viewer lands mirrored in front of it and
                // reads as a selection nobody made.
                continue;
            }
            origin = glm::vec2(projected) + shape.offset * scale;
        } else {
            // Placed as a zero-sized rectangle: an anchor with no extent is a
            // point, which is what a circle centre and a line start are.
            origin = UICanvas::Place(shape.anchor, shape.offset * scale, glm::vec2(0.0f),
                                     gameRect).min;
            if (stacked.mirrored) origin.x = UICanvas::Mirrored(UIRect{origin, origin}, gameRect).min.x;
        }

        const ImU32 color = toColor(shape.color);

        // At least one pixel. A marker that rounds down to nothing on a small
        // window is indistinguishable from one that was never drawn at all.
        const float thickness = std::max(1.0f, shape.thickness * scale);

        // ImGui reads 0 as "pick a segment count for me", which for a marker
        // that is meant to look hand-drawn at 40 segments is not the same
        // picture. Clamped rather than passed through.
        const int segments = std::max(3, static_cast<int>(shape.segments));

        switch (shape.kind) {
        case UIShapeComponent::Kind::Ring:
            draw->AddCircle(toVec(origin), std::max(1.0f, shape.radius * scale), color,
                            segments, thickness);
            break;
        case UIShapeComponent::Kind::Disc:
            draw->AddCircleFilled(toVec(origin), std::max(1.0f, shape.radius * scale), color,
                                  segments);
            break;
        case UIShapeComponent::Kind::Line: {
            glm::vec2 tip(0.0f);  // not "far": windows.h has a macro for that
            if (shape.worldSpace) {
                glm::vec3 projected(0.0f);
                // Culled on the FAR end too, and separately: half a line, from
                // a real start to a point mirrored behind the viewer, is worse
                // than no line - it points somewhere nothing is.
                if (!UICanvas::ProjectToScreen(viewProj, shape.endpoint, gameRect, projected)) {
                    continue;
                }
                tip = glm::vec2(projected) + shape.offset * scale;
            } else {
                glm::vec2 along = glm::vec2(shape.endpoint) * scale;
                if (stacked.mirrored) along.x = -along.x;   // HU5: a screen line runs the other way; a world one ends where the world puts it
                tip = origin + along;
            }
            draw->AddLine(toVec(origin), toVec(tip), color, thickness);
            break;
        }
        }
    }

    // Images first within a layer, so a panel can frame one and a label can
    // read on top of it. The same reasoning the type order already follows.
    for (const entt::entity entity : elements.images) {
        auto& image = registry.get<UIImageComponent>(entity);
        ++visits;
        if (!image.visible || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
        if (image.path.empty() && image.texture == 0) continue;   // still uploading, or never set

        // WHICH PICTURE (S13). A path is asked of the resolver in the registry context (the store's, in a running app) and its answer replaces the generated
        // handle in `texture`, which is ignored while a path is set. The file's size stands in for an authored texture size of zero, for this draw only: it is
        // never written back into the component (the scene would keep a number that goes stale when the art is re-exported at another size). Asked AFTER the
        // cheap tests above, so an image that is hidden or clipped away is not asked about.
        uint64_t texture = image.texture;
        glm::vec2 textureSize = image.textureSize;
        bool nearest = false;
        if (!image.path.empty()) {
            UIImageInfo info;
            if (const UIImageResolver* resolver = registry.ctx().find<UIImageResolver>(); resolver != nullptr && *resolver) info = (*resolver)(image.path);
            texture = info.texture;
            nearest = info.nearest;
            if (!(textureSize.x > 0.0f && textureSize.y > 0.0f)) textureSize = info.size;
        }
        if (texture == 0) continue;   // unreadable, or no resolver, or still being read: nothing to draw

        const ClipScope clip(draw, stacked, entity);

        // HK15: filled before the UVs and the tint, exactly as a panel is. The rectangle is stretched and the picture's coordinates are not, so a nine-slice
        // keeps its corners and a plain image stretches with its box.
        const UIRect rect = UICanvas::Stretch(placedRect(stacked, entity, image.anchor, image.offset, image.size, gameRect, scale),
                                              gameRect, image.fillWidth, image.fillHeight);

        // Rounded needs the rounded overload, and ImGui only offers that one
        // without UVs - so a rounded image shows the whole texture. Said here
        // rather than discovered: an atlas icon asking for a corner radius
        // would otherwise silently show the entire sheet.
        // NINE-SLICE FIRST, because it is the case a rounded corner is a
        // worse answer to: a frame drawn into the art keeps its own corners
        // at any box size, where a corner radius rounds the box and shows the
        // whole texture inside it.
        //
        // Falls through to the ordinary paths when it declines - a zero
        // border, an unknown texture size, or a box too small to hold its own
        // corners - so an image that cannot be sliced is still drawn.
        //
        // NEAREST (S13). The vendored ImGui Vulkan backend ignores the sampler a texture was registered with (ImGui_ImplVulkan_AddTexture drops it since the
        // 1.92.8 backend) and samples every texture with one of its own two samplers, linear by default, switched by two draw callbacks it publishes in the
        // platform interface. So a picture whose .meta asks for Nearest is drawn between a switch to the nearest sampler and a switch back. Where no backend
        // published them (a headless suite) nothing is switched and nothing is asked of ImGui that it cannot answer.
        const ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
        const bool crisp = nearest && platform.DrawCallback_SetSamplerNearest != nullptr && platform.DrawCallback_SetSamplerLinear != nullptr;
        if (crisp) draw->AddCallback(platform.DrawCallback_SetSamplerNearest, nullptr);

        UICanvas::UIPatch nine[9];
        std::vector<UICanvas::UIPatch> tiles;
        const auto patches = framePatches(rect, textureSize, image.border, scale, image.uvMin, image.uvMax, nine, tiles);
        if (!patches.empty()) {
            for (const UICanvas::UIPatch& patch : patches) {
                draw->AddImage(static_cast<ImTextureID>(texture),
                               toVec(patch.rect.min), toVec(patch.rect.max),
                               toVec(patch.uvMin), toVec(patch.uvMax),
                               toColor(image.tint));
            }
        } else if (image.cornerRadius > 0.0f) {
            draw->AddImageRounded(static_cast<ImTextureID>(texture),
                                  toVec(rect.min), toVec(rect.max),
                                  ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
                                  toColor(image.tint), image.cornerRadius * scale);
        } else {
            draw->AddImage(static_cast<ImTextureID>(texture),
                           toVec(rect.min), toVec(rect.max),
                           toVec(image.uvMin), toVec(image.uvMax),
                           toColor(image.tint));
        }
        if (crisp) draw->AddCallback(platform.DrawCallback_SetSamplerLinear, nullptr);
    }

    for (const entt::entity entity : elements.panels) {
        auto& panel = registry.get<UIPanelComponent>(entity);
        ++visits;
        if (!panel.visible || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
        const ClipScope clip(draw, stacked, entity);

        const UIRect rect = UICanvas::Stretch(
            placedRect(stacked, entity, panel.anchor, panel.offset, panel.size, gameRect, scale),
            gameRect, panel.fillWidth, panel.fillHeight);
        const float rounding = panel.cornerRadius * scale;

        if (panel.drawTrack) {
            draw->AddRectFilled(toVec(rect.min), toVec(rect.max),
                                toColor(panel.trackColor), rounding);
        }

        UIRect filled = UICanvas::FillHorizontal(rect, panel.fill);
        if (stacked.mirrored) filled = UICanvas::Mirrored(filled, rect);   // HU5: a bar fills from its right
        if (filled.size().x >= 1.0f) {
            // The fill keeps the panel's rounding, but a bar at 20% would
            // otherwise round its right edge in mid-air. Rounding only the left
            // corners when it is short of full is what makes it read as a bar
            // rather than a floating pill.
            const bool full = filled.size().x >= rect.size().x - 0.5f;
            const ImDrawFlags corners = full ? ImDrawFlags_RoundCornersAll
                                             : stacked.mirrored ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersLeft;
            draw->AddRectFilled(toVec(filled.min), toVec(filled.max),
                                toColor(panel.color), rounding, corners);
        }
    }


    // Interaction ran above; this only draws what it decided.
    for (const entt::entity entity : elements.buttons) {
        auto& button = registry.get<UIButtonComponent>(entity);
        ++visits;
        if (!button.visible || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
        const ClipScope clip(draw, stacked, entity);

        // The same placement UIInput used, from the same component - not a
        // second calculation that could disagree with it.
        const UIRect rect = placedRect(stacked, entity, button.anchor, button.offset,
                                       button.size, gameRect, scale);

        // Pressed beats hovered: while held, the button reads as held even
        // though the pointer is still over it.
        glm::vec4 fill = button.color;
        if (!button.enabled)      fill = button.disabledColor;
        else if (button.pressed)  fill = button.pressColor;
        else if (button.hovered)  fill = button.hoverColor;

        // A SKIN (S14): the picture for the state replaces the colour fill, and the label is drawn over it either way. A picture that is not there to draw (empty, unread, an
        // unreadable file) leaves the colour fill, so a button is never invisible while its art loads. A disabled button whose skin has no disabled picture draws the
        // normal one dimmed. The focused picture is drawn while the navigation's ring is on this button (hover beats it, as ChooseSkinState says).
        bool pictured = false;
        if (button.skin.any()) {
            const UICanvas::SkinState state = UICanvas::ChooseSkinState(button.enabled, button.pressed, button.hovered, entity == ringed);
            const bool dimmedNormal = state == UICanvas::SkinState::Disabled && button.skin.disabled.empty();
            pictured = drawPicture(registry, draw, skinPathFor(button.skin, state), rect, button.skin.border, button.skin.textureSize, scale,
                                   glm::vec4(1.0f, 1.0f, 1.0f, dimmedNormal ? 0.55f : 1.0f));
        }
        if (!pictured) {
            draw->AddRectFilled(toVec(rect.min), toVec(rect.max), toColor(fill),
                                button.cornerRadius * scale);
        }

        if (const std::string& caption = shownText(strings, button.label, button.textKey, button.args, scratch); !caption.empty()) {
            const float size = button.fontSize * scale * textScale;
            if (size >= 1.0f) {
                ImFont* face = faceOr(button.font, font);
                UIText::Style style = captionStyle(size, flow);
                style.direction = button.direction;
                if (button.overflow != UIText::Overflow::Visible) {
                    style.overflow = button.overflow;
                    style.maxWidth = std::max(1.0f, rect.size().x - 20.0f * scale);   // a margin of ten units a side
                }
                const FittedText fitted = fitText(face, caption, style, true);
                // Centred on the button rather than placed by anchor: a label
                // is part of the button, not an element in its own right.
                const glm::vec2 centre = (rect.min + rect.max) * 0.5f;

                glm::vec4 textColor = button.textColor;
                if (!button.enabled) textColor.a *= 0.45f;

                drawFitted(draw, face, fitted, caption, centre - fitted.size * 0.5f, toColor(textColor));
            }
        }
    }

    // Toggles and sliders (S14), after the buttons and before the fields: the order UIInput ranks them in, so the one drawn on top is the one the pointer reaches.
    for (const entt::entity entity : elements.toggles) {
        auto& toggle = registry.get<UIToggleComponent>(entity);
        ++visits;
        if (!toggle.visible || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
        const ClipScope clip(draw, stacked, entity);

        const UIRect rect = placedRect(stacked, entity, toggle.anchor, toggle.offset, toggle.size, gameRect, scale);
        const float dim = toggle.enabled ? 1.0f : 0.45f;

        // The box is a square the rectangle's height (or its width, when that is less) at the left edge; the label sits to the right of it. Right to left, the box is at
        // the right edge and the label to its left (HU5).
        const float side = std::min(rect.size().x, rect.size().y);
        const UIRect leftBox{rect.min, rect.min + glm::vec2(side)};
        const UIRect box = stacked.mirrored ? UICanvas::Mirrored(leftBox, rect) : leftBox;
        const glm::vec2 centre = (box.min + box.max) * 0.5f;

        if (side >= 1.0f) {
            const bool pictured = drawPicture(registry, draw, toggle.checked ? toggle.onImage : toggle.offImage, box, UIImageComponent::Border{}, glm::vec2(0.0f), scale,
                                              glm::vec4(1.0f, 1.0f, 1.0f, dim));
            if (!pictured) {
                // Pressed beats hovered, as a button's does.
                glm::vec4 fill = toggle.boxColor;
                if (toggle.pressed)      fill = toggle.pressColor;
                else if (toggle.hovered) fill = toggle.hoverColor;
                const ImU32 fillColor = toColor(withAlpha(fill, dim));
                const ImU32 markColor = toColor(withAlpha(toggle.checkColor, dim));

                if (toggle.group > 0) {
                    // A radio: a disc, and a smaller one inside it when it is the chosen one.
                    draw->AddCircleFilled(toVec(centre), side * 0.5f, fillColor, 32);
                    if (toggle.checked) draw->AddCircleFilled(toVec(centre), side * 0.28f, markColor, 24);
                } else {
                    draw->AddRectFilled(toVec(box.min), toVec(box.max), fillColor, side * 0.2f);
                    if (toggle.checked) {
                        const ImVec2 mark[3] = {ImVec2(box.min.x + side * 0.22f, box.min.y + side * 0.52f), ImVec2(box.min.x + side * 0.43f, box.min.y + side * 0.72f),
                                                ImVec2(box.min.x + side * 0.78f, box.min.y + side * 0.30f)};
                        draw->AddPolyline(mark, 3, markColor, ImDrawFlags_None, std::max(1.0f, side * 0.12f));
                    }
                }
            }
        }

        const float size = toggle.fontSize * scale * textScale;
        if (const std::string& caption = shownText(strings, toggle.label, toggle.textKey, toggle.args, scratch); !caption.empty() && size >= 1.0f) {
            ImFont* face = faceOr(toggle.font, font);
            UIText::Style style = captionStyle(size, flow);
            style.direction = toggle.direction;
            const FittedText fitted = fitText(face, caption, style);
            const float left = stacked.mirrored ? box.min.x - 10.0f * scale - fitted.size.x : box.max.x + 10.0f * scale;
            const glm::vec2 origin(left, (rect.min.y + rect.max.y) * 0.5f - fitted.size.y * 0.5f);
            drawFitted(draw, face, fitted, caption, origin, toColor(withAlpha(toggle.textColor, dim)));
        }
    }

    for (const entt::entity entity : elements.sliders) {
        auto& slider = registry.get<UISliderComponent>(entity);
        ++visits;
        if (!slider.visible || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
        const ClipScope clip(draw, stacked, entity);

        const UIRect rect = placedRect(stacked, entity, slider.anchor, slider.offset, slider.size, gameRect, scale);
        const UICanvas::UISliderRange range{slider.minValue, slider.maxValue, slider.step, slider.horizontal};
        UICanvas::UISliderGeometry parts = UICanvas::SliderGeometry(range, slider.value, rect);
        const bool fromTheRight = stacked.mirrored && slider.horizontal;   // HU5: the minimum is at the right
        if (fromTheRight) {
            parts.handle = UICanvas::Mirrored(parts.handle, rect);
            parts.track = UICanvas::Mirrored(parts.track, rect);
            parts.fill = UICanvas::Mirrored(parts.fill, rect);
        }
        const float dim = slider.enabled ? 1.0f : 0.45f;
        const glm::vec4 white(1.0f, 1.0f, 1.0f, dim);

        const float thickness = std::min(parts.track.size().x, parts.track.size().y);
        const float rounding = thickness * 0.5f;

        if (!drawPicture(registry, draw, slider.trackImage, parts.track, UIImageComponent::Border{}, glm::vec2(0.0f), scale, white)) {
            draw->AddRectFilled(toVec(parts.track.min), toVec(parts.track.max), toColor(withAlpha(slider.trackColor, dim)), rounding);
        }

        // The fill, from the minimum end to the handle's centre. A picture is CROPPED to the filled part rather than squashed into it, so art on a fill is not
        // stretched thinner as the value falls: the fraction of the track the fill covers is the fraction of the picture it shows (a vertical one from its bottom).
        const float fillLength = slider.horizontal ? parts.fill.size().x : parts.fill.size().y;
        if (fillLength >= 1.0f) {
            const float trackLength = slider.horizontal ? parts.track.size().x : parts.track.size().y;
            const float part = trackLength > 0.0f ? std::min(1.0f, fillLength / trackLength) : 0.0f;
            glm::vec2 uvMin(0.0f);
            glm::vec2 uvMax(1.0f);
            if (fromTheRight) uvMin.x = 1.0f - part; else if (slider.horizontal) uvMax.x = part; else uvMin.y = 1.0f - part;
            if (!drawPicture(registry, draw, slider.fillImage, parts.fill, UIImageComponent::Border{}, glm::vec2(0.0f), scale, white, uvMin, uvMax)) {
                draw->AddRectFilled(toVec(parts.fill.min), toVec(parts.fill.max), toColor(withAlpha(slider.fillColor, dim)), rounding);
            }
        }

        const bool hot = slider.hovered || slider.dragging;
        if (!drawPicture(registry, draw, slider.handleImage, parts.handle, UIImageComponent::Border{}, glm::vec2(0.0f), scale, white)) {
            const float handleSide = std::min(parts.handle.size().x, parts.handle.size().y);
            draw->AddRectFilled(toVec(parts.handle.min), toVec(parts.handle.max), toColor(withAlpha(hot ? slider.handleHoverColor : slider.handleColor, dim)),
                                handleSide * 0.5f);
        }
    }

    // Fields between the buttons and the loose text, so a field's own contents
    // read over its box and under nothing.
    for (const entt::entity entity : elements.fields) {
        auto& field = registry.get<UITextFieldComponent>(entity);
        ++visits;
        if (!field.visible || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
        const ClipScope clip(draw, stacked, entity);

        const UIRect rect = placedRect(stacked, entity, field.anchor, field.offset,
                                       field.size, gameRect, scale);

        const bool live = field.focused && field.enabled;
        draw->AddRectFilled(toVec(rect.min), toVec(rect.max),
                            toColor(live ? field.focusColor : field.color),
                            field.cornerRadius * scale);
        draw->AddRect(toVec(rect.min), toVec(rect.max),
                      toColor(live ? field.focusBorderColor : field.borderColor),
                      field.cornerRadius * scale, 0, live ? 2.0f * scale : 1.0f * scale);

        const float size = field.fontSize * scale * textScale;
        if (size < 1.0f) continue;

        // The placeholder only while there is nothing to show. Dimmed, and
        // never once a character has been typed, or a name would read as a
        // suggestion.
        const bool empty = field.text.empty();
        const std::string& shown = empty ? shownText(strings, field.placeholder, field.textKey, field.args, scratch) : field.text;

        const float padding = 10.0f * scale;
        ImFont* face = faceOr(field.font, font);   // the text, the placeholder and the caret are all measured in the field's own face
        if (field.bidiEditing) {
            drawEditedField(draw, face, field, shown, rect, size, scale, stacked.mirrored, flow, live);
            continue;
        }
        // The placeholder is shaped like any caption; what was typed is drawn as stored, because the caret is counted in the order it was typed (HU5).
        UIText::Style style = captionStyle(size, flow);
        style.direction = empty ? field.direction : UIText::Direction::AsIs;
        const FittedText fitted = fitText(face, shown, style);
        const float baseline = (rect.min.y + rect.max.y) * 0.5f - fitted.size.y * 0.5f;
        const ImVec2 origin(rect.min.x + padding, baseline);

        if (!shown.empty()) {
            draw->PushClipRect(ImVec2(rect.min.x + padding * 0.5f, rect.min.y),
                               ImVec2(rect.max.x - padding * 0.5f, rect.max.y), true);
            drawFitted(draw, face, fitted, shown, glm::vec2(origin.x, origin.y), toColor(empty ? field.placeholderColor : field.textColor));
            draw->PopClipRect();
        }

        if (!live) continue;

        // The caret, measured by asking the font how wide the text BEFORE it
        // is. Deriving it from a character count would put it in the wrong
        // place the moment a name contains a wide letter or an accent.
        const std::string before = field.text.substr(
            0, static_cast<size_t>(std::max(0, field.caret)));
        const float caretX = origin.x +
            textExtent(face, size, 0.0f, before.c_str()).x;

        // Blinking on the wall clock rather than on a frame counter, so it
        // keeps time when the frame rate does not - and it stays lit for the
        // longer half of the cycle, which is what makes a caret easy to find.
        if (std::fmod(ImGui::GetTime(), 1.06) < 0.66) {
            draw->AddLine(ImVec2(caretX, rect.min.y + padding),
                          ImVec2(caretX, rect.max.y - padding),
                          toColor(field.textColor), std::max(1.0f, scale));
        }
    }

    for (const TouchControls::Placed& widget : elements.widgets) {
        ++visits;
        const ImVec2 centre(widget.centre.x, widget.centre.y);
        // The widget a layout screen is resizing (HU14) wears a ring, under it so the widget's own picture is unchanged.
        if (const auto* state = registry.ctx().find<TouchControls::TouchState>();
            state != nullptr && state->resize && state->selected == widget.entity) {
            draw->AddCircle(centre, widget.radius + 4.0f * scale, IM_COL32(255, 255, 255, 220), 48, std::max(3.0f * scale, 1.0f));
        }
        if (widget.stick) {
            const auto& stick = registry.get<UIVirtualStickComponent>(widget.entity);
            draw->AddCircleFilled(centre, widget.radius, toColor(stick.color), 48);
            // The knob goes where the value says: up is positive and the screen's y runs down.
            const glm::vec2 knob = widget.centre + glm::vec2(stick.value.x, -stick.value.y) * widget.radius;
            draw->AddCircleFilled(ImVec2(knob.x, knob.y), std::max(stick.knobRadius, 0.0f) * scale, toColor(stick.knobColor), 32);
            continue;
        }
        const auto& button = registry.get<UITouchButtonComponent>(widget.entity);
        const float dim = button.enabled ? 1.0f : 0.45f;
        draw->AddCircleFilled(centre, widget.radius, toColor(withAlpha(button.contact >= 0 ? button.pressedColor : button.color, dim)), 48);
        const float size = button.fontSize * scale * textScale;
        const std::string& caption = shownText(strings, button.label, button.textKey, button.args, scratch);
        if (caption.empty() || size < 1.0f) continue;
        ImFont* face = faceOr(button.font, font);
        const FittedText fitted = fitText(face, caption, captionStyle(size, flow));
        drawFitted(draw, face, fitted, caption, widget.centre - fitted.size * 0.5f, toColor(withAlpha(button.textColor, dim)));
    }

    for (const entt::entity entity : elements.texts) {
        auto& text = registry.get<UITextComponent>(entity);
        ++visits;
        if (!text.visible || stacked.Hidden(entity) || stacked.Clipped(entity)) continue;
        const std::string& shown = shownText(strings, text.text, text.textKey, text.args, scratch);
        if (shown.empty()) continue;
        const ClipScope clip(draw, stacked, entity);

        const float size = text.fontSize * scale * textScale;
        if (size < 1.0f) continue;

        // Measured before placing: a right-anchored label has to know its own
        // width to put its right edge where it belongs - and a wrapped one has
        // to know its own HEIGHT, which is what the wrap decides.
        ImFont* face = faceOr(text.font, font);
        const FittedText fitted = fitText(face, shown, labelStyle(text, scale, textScale, flow));
        const glm::vec2 measured = fitted.size;

        UIRect rect;
        if (text.worldSpace) {
            if (FogHidesPart(registry, entity, &FogExtras::worldUi)) continue;   // a name over a unit the fog of war hides (core/FogExtras.hpp)
            glm::vec3 screen(0.0f);
            if (!UICanvas::ProjectToScreen(viewProj, worldPositionOf(registry, entity), gameRect,
                                           screen)) {
                // Behind the camera, or outside the depth range. Drawn anyway,
                // a label behind the viewer lands mirrored in front of it.
                continue;
            }

            // Centred horizontally on the point and offset from it, which is
            // what a name plate over a unit means - or hung from it by an edge
            // (UITextComponent::align). The anchor is unused here - there is no
            // screen edge to hang from.
            float left = screen.x - measured.x * 0.5f;
            if (text.align == UITextComponent::Align::Left) {
                left = screen.x;
            } else if (text.align == UITextComponent::Align::Right) {
                left = screen.x - measured.x;
            }
            rect.min = glm::vec2(left, screen.y - measured.y * 0.5f) + text.offset * scale;
            rect.max = rect.min + measured;
        } else {
            if (const auto it = stacked.rects.find(entity); it != stacked.rects.end()) {
                // The stack decided where; the measurement decided how big.
                rect.min = it->second.min;
                rect.max = rect.min + measured;
            } else {
                rect = UICanvas::PlaceMeasured(text.anchor, text.offset * scale,
                                               measured, gameRect);
                if (stacked.mirrored) rect = UICanvas::Mirrored(rect, gameRect);
            }
        }

        // The shadow is offset by a fraction of the size rather than a fixed pixel, so it stays proportional at every resolution. White text over a bright sky is
        // unreadable without it.
        const float drop = text.shadow ? std::max(1.0f, fitted.fontSize * 0.06f) : 0.0f;
        drawFitted(draw, face, fitted, shown, rect.min, toColor(text.color), drop, IM_COL32(0, 0, 0, static_cast<int>(text.color.a * 160.0f)));
    }

    // The focus ring (S14, stage 4): an outline stood off the focused element, on ITS layer and after everything else on it, so a menu's ring is over the menu and under
    // whatever is raised above it, and confined to the clip its element has, so a row half scrolled out of a list has half a ring. Thickness and padding are authored
    // units and scale with the UI like every other size here.
    const auto next = std::next(rank);
    const bool lastOfLayer = next == ranks.end() || next->first.first != layer;   // HK15: the ring is over every z of its layer
    if (lastOfLayer && ringed != entt::null && layerOf(registry, ringed) == layer) {
        const auto& ring = registry.ctx().get<UICanvas::UINavigationSettings>();
        UIRect target;
        float rounding = 0.0f;
        if (ring.ringThickness > 0.0f && ringTargetOf(registry, stacked, ringed, gameRect, scale, target, rounding)) {
            const ClipScope clip(draw, stacked, ringed);
            const float padding = ring.ringPadding * scale;
            draw->AddRect(toVec(target.min - glm::vec2(padding)), toVec(target.max + glm::vec2(padding)), toColor(ring.ringColor),
                          rounding > 0.0f ? rounding + std::max(padding, 0.0f) : 0.0f, 0, ring.ringThickness * scale);
        }
    }

    }  // layer

    draw->PopClipRect();
    drawCaptions(registry, gameRect);
    registry.ctx().insert_or_assign(UIDrawCounts{visits});
}

void PrefetchImages(entt::registry& registry) {
    const UIImageResolver* resolver = registry.ctx().find<UIImageResolver>();
    if (resolver == nullptr || !*resolver) return;
    for (const auto [entity, image] : registry.view<UIImageComponent>().each()) {
        if (!image.path.empty()) (*resolver)(image.path);   // the answer is the store's to keep; this is only the ask
    }
    // The pictures of a button's skin, a toggle and a slider (S14): the same ask, for the same reason.
    const auto ask = [resolver](const std::string& path) { if (!path.empty()) (*resolver)(path); };
    for (const auto [entity, button] : registry.view<UIButtonComponent>().each()) {
        const UIStateSkin& skin = button.skin;
        ask(skin.normal);
        ask(skin.hover);
        ask(skin.pressed);
        ask(skin.disabled);
        ask(skin.focused);
    }
    for (const auto [entity, toggle] : registry.view<UIToggleComponent>().each()) {
        ask(toggle.onImage);
        ask(toggle.offImage);
    }
    for (const auto [entity, slider] : registry.view<UISliderComponent>().each()) {
        ask(slider.trackImage);
        ask(slider.fillImage);
        ask(slider.handleImage);
    }
}

} // namespace UISystem

} // namespace Supersonic
