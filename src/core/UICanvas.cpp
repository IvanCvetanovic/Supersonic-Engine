#include "core/UICanvas.hpp"

#include "core/Locale.hpp"
#include "core/Localisation.hpp"

#include <algorithm>
#include <cmath>

namespace Supersonic {

namespace UICanvas {

namespace {

// Horizontal and vertical position of an anchor within its rect, 0 = start,
// 0.5 = centre, 1 = end. Derived from the enum's order rather than switched on,
// so adding a row or column cannot leave one case behind.
glm::vec2 anchorFraction(UIAnchor anchor) {
    const auto index = static_cast<uint8_t>(anchor);
    const float column = static_cast<float>(index % 3) * 0.5f;
    const float row = static_cast<float>(index / 3) * 0.5f;
    return { column, row };
}

} // namespace

float ScaleFor(const glm::vec2& screenSize) {
    if (screenSize.y <= 0.0f) return 1.0f;
    return screenSize.y / kReferenceHeight;
}

float ScaleFor(const glm::vec2& screenSize, const UIScaleSettings& settings) {
    // A reference that is not a finite number above zero (a hand-edited file, a NaN, an infinity that would make every scale zero) is the default one and not a
    // division by zero.
    const float referenceHeight = settings.referenceHeight > 0.0f && std::isfinite(settings.referenceHeight) ? settings.referenceHeight : kReferenceHeight;
    const float referenceWidth = settings.referenceWidth > 0.0f && std::isfinite(settings.referenceWidth) ? settings.referenceWidth : kReferenceWidth;

    // `!(x > 0)` and not `x <= 0` in the three modes that are new: a NaN is not above zero either, and std::min would otherwise hand back whichever of two ratios
    // it was given first. Height keeps the old test, because it IS the one-argument form to the bit, a NaN height included.
    float scale = 1.0f;
    switch (settings.mode) {
    case UIScaleSettings::Mode::Width:
        if (!(screenSize.x > 0.0f)) return 1.0f;
        scale = screenSize.x / referenceWidth;
        break;
    case UIScaleSettings::Mode::Shrink:
        if (!(screenSize.x > 0.0f) || !(screenSize.y > 0.0f)) return 1.0f;
        scale = std::min(screenSize.x / referenceWidth, screenSize.y / referenceHeight);
        break;
    case UIScaleSettings::Mode::Match: {
        if (!(screenSize.x > 0.0f) || !(screenSize.y > 0.0f)) return 1.0f;
        // `!(x > 0)` and not `x < 0` so that a NaN is the width end, like every other value this function does not take at its word.
        const float t = !(settings.match > 0.0f) ? 0.0f : std::min(settings.match, 1.0f);
        if (t == 0.0f) {
            scale = screenSize.x / referenceWidth;    // the ends ARE the two rules, to the bit: exp(log(a)) of a ratio is a few ulp from it
        } else if (t == 1.0f) {
            scale = screenSize.y / referenceHeight;
        } else {
            const float logWidth = std::log(screenSize.x / referenceWidth);
            const float logHeight = std::log(screenSize.y / referenceHeight);
            scale = std::exp(logWidth + (logHeight - logWidth) * t);
        }
        break;
    }
    case UIScaleSettings::Mode::Height:
    default:
        // The old model, and the only line the default settings reach: the same division ScaleFor(screenSize) makes, then a multiplication by one.
        if (screenSize.y <= 0.0f) return 1.0f;
        scale = screenSize.y / referenceHeight;
        break;
    }

    if (settings.userScale > 0.0f && std::isfinite(settings.userScale)) scale *= settings.userScale;
    if (settings.minScale > 0.0f) scale = std::max(scale, settings.minScale);
    if (settings.maxScale > 0.0f) scale = std::min(scale, settings.maxScale);   // after the minimum, so a pair given the wrong way round ends at the maximum
    return scale;
}

float ScaleOf(const entt::registry& registry, const UIRect& gameRect) {
    const UIScaleSettings* settings = registry.ctx().find<UIScaleSettings>();
    return settings != nullptr ? ScaleFor(gameRect.size(), *settings) : ScaleFor(gameRect.size());
}

std::optional<UIDirectionSettings::Direction> DirectionNamed(std::string_view word) {
    if (word == "ltr") return UIDirectionSettings::Direction::LeftToRight;
    if (word == "rtl") return UIDirectionSettings::Direction::RightToLeft;
    if (word == "language") return UIDirectionSettings::Direction::FollowLanguage;
    return std::nullopt;
}

UIFlow FlowOf(const entt::registry& registry) {
    const auto* settings = registry.ctx().find<UIDirectionSettings>();
    if (settings == nullptr) return {};
    UIFlow flow{settings->direction == UIDirectionSettings::Direction::RightToLeft, settings->hyphenJoinsNumbers};
    if (settings->direction == UIDirectionSettings::Direction::FollowLanguage) {
        const Localisation* strings = registry.ctx().find<Localisation>();
        flow.rightToLeft = strings != nullptr && Locale::IsRightToLeft(strings->Language());
    }
    return flow;
}

UIRect Mirrored(const UIRect& rect, const UIRect& screen) {
    const float twiceTheMiddle = screen.min.x + screen.max.x;
    return UIRect{glm::vec2(twiceTheMiddle - rect.max.x, rect.min.y), glm::vec2(twiceTheMiddle - rect.min.x, rect.max.y)};
}

bool HudVisible(const entt::registry& registry) {
    const UIHudSettings* settings = registry.ctx().find<UIHudSettings>();
    return settings == nullptr || settings->visible;
}

glm::vec2 MeasureStack(const std::vector<glm::vec2>& sizes, bool horizontal, float spacing) {
    glm::vec2 block(0.0f);
    for (size_t i = 0; i < sizes.size(); ++i) {
        if (horizontal) {
            block.x += sizes[i].x + (i > 0 ? spacing : 0.0f);
            block.y = std::max(block.y, sizes[i].y);
        } else {
            block.y += sizes[i].y + (i > 0 ? spacing : 0.0f);
            block.x = std::max(block.x, sizes[i].x);
        }
    }
    return block;
}

std::vector<UIRect> LayoutStack(const std::vector<glm::vec2>& sizes, bool horizontal,
                                float spacing, UIAnchor anchor, const glm::vec2& offset,
                                const UIRect& screen) {
    return LayoutStack(sizes, horizontal, spacing, anchor, offset, screen,
                       ScaleFor(screen.size()));
}

UIRect Stretch(const UIRect& rect, const UIRect& screen, bool fillWidth, bool fillHeight) {
    UIRect out = rect;
    if (fillWidth) { out.min.x = screen.min.x; out.max.x = screen.max.x; }
    if (fillHeight) { out.min.y = screen.min.y; out.max.y = screen.max.y; }
    return out;
}

std::vector<UIRect> LayoutStack(const std::vector<glm::vec2>& sizes, bool horizontal,
                                float spacing, UIAnchor anchor, const glm::vec2& offset,
                                const UIRect& screen, float scale) {
    std::vector<UIRect> rects;
    if (sizes.empty()) return rects;

    const float gap = spacing * scale;

    // The block first, so it can be placed as one thing.
    //
    // Measuring the group and then anchoring it is what makes "centre" mean the
    // group is centred. Anchoring each child independently centres every child
    // on the same point, which stacks them all on top of one another and looks
    // like the layout silently did nothing.
    glm::vec2 block(0.0f);
    for (size_t i = 0; i < sizes.size(); ++i) {
        const glm::vec2 size = sizes[i] * scale;
        if (horizontal) {
            block.x += size.x + (i > 0 ? gap : 0.0f);
            block.y = std::max(block.y, size.y);
        } else {
            block.y += size.y + (i > 0 ? gap : 0.0f);
            block.x = std::max(block.x, size.x);
        }
    }

    // Placed through the same Place() every other element uses, with what one
    // element of the block's size would hand it - offset and size both scaled
    // to pixels - so a stack sits where that element would and the two cannot
    // drift apart. This passed the block in authored units and the offset
    // unscaled, which is the same thing only at a scale of 1: at 1280x720
    // Wolf Brigade's bottom bar landed 120 pixels left of centre and 38 high.
    const UIRect placed = Place(anchor, offset * scale, block, screen);

    float cursor = horizontal ? placed.min.x : placed.min.y;
    rects.reserve(sizes.size());
    for (const glm::vec2& authored : sizes) {
        const glm::vec2 size = authored * scale;

        UIRect rect;
        if (horizontal) {
            // Centred on the cross axis, which is what a row of buttons of
            // different heights should look like.
            rect.min = glm::vec2(cursor, placed.min.y + (block.y - size.y) * 0.5f);
            cursor += size.x + gap;
        } else {
            rect.min = glm::vec2(placed.min.x + (block.x - size.x) * 0.5f, cursor);
            cursor += size.y + gap;
        }
        rect.max = rect.min + size;
        rects.push_back(rect);
    }

    return rects;
}

bool ProjectToScreen(const glm::mat4& viewProj, const glm::vec3& world, const UIRect& screen,
                     glm::vec3& outScreen) {
    const glm::vec4 clip = viewProj * glm::vec4(world, 1.0f);

    // Perspective puts everything behind the eye at w <= 0; orthographic keeps
    // w at 1 and expresses the same thing as a depth outside 0..1. Both are
    // checked, because the engine now has both projections and a label must not
    // depend on which one the camera happens to be using.
    if (clip.w <= 0.0f) return false;

    const glm::vec3 ndc = glm::vec3(clip) / clip.w;
    if (ndc.z < 0.0f || ndc.z > 1.0f) return false;

    // NDC x and y are already in the convention the screen uses: the projection
    // negates its Y row for Vulkan, so +Y in clip space points DOWN, the same
    // way pixel rows count. No second flip here - doing it in both places is
    // how picking was mirrored about the horizontal centreline for a while.
    const glm::vec2 size = screen.size();
    outScreen.x = screen.min.x + (ndc.x * 0.5f + 0.5f) * size.x;
    outScreen.y = screen.min.y + (ndc.y * 0.5f + 0.5f) * size.y;
    outScreen.z = ndc.z;
    return true;
}

UIRect Place(UIAnchor anchor, const glm::vec2& offset, const glm::vec2& size,
             const UIRect& screen) {
    const glm::vec2 screenSize = screen.size();
    const glm::vec2 fraction = anchorFraction(anchor);

    // The anchor point on the screen, then back off by the same fraction of the
    // element's own size. A centred element is centred on its own middle; a
    // right-anchored one has its right edge on the right.
    const glm::vec2 anchorPoint = screen.min + screenSize * fraction;
    glm::vec2 topLeft = anchorPoint - size * fraction;

    // Inward, so the same offset means the same thing at every anchor. Applied
    // per axis, because an anchor can be centred on one axis and not the other:
    // TopCenter takes the vertical offset downward and ignores the horizontal
    // direction entirely, since there is no edge to come in from.
    topLeft.x += (fraction.x == 0.0f) ?  offset.x
               : (fraction.x == 1.0f) ? -offset.x
                                      :  offset.x;
    topLeft.y += (fraction.y == 0.0f) ?  offset.y
               : (fraction.y == 1.0f) ? -offset.y
                                      :  offset.y;

    return { topLeft, topLeft + size };
}

bool Contains(const UIRect& rect, const glm::vec2& point) {
    return point.x >= rect.min.x && point.x <= rect.max.x &&
           point.y >= rect.min.y && point.y <= rect.max.y;
}

UIRect FillHorizontal(const UIRect& rect, float fraction) {
    const float clamped = std::clamp(fraction, 0.0f, 1.0f);
    return { rect.min, glm::vec2(rect.min.x + rect.size().x * clamped, rect.max.y) };
}


UIButtonState UpdateButton(const UIButtonState& previous, const UIRect& rect,
                           const UIPointer& pointer) {
    UIButtonState state;

    // Something else owns the pointer. Everything resets, including a press
    // that was in progress: a button left armed while a dialog is open would
    // fire the moment the dialog closed.
    if (!pointer.active) return state;

    state.hovered = Contains(rect, pointer.position);

    const bool pressEdge = pointer.down && !pointer.wasDown;

    if (previous.pressed && pointer.down) {
        // Still held. Deliberately not re-testing the rectangle: sliding off a
        // button and back on is how every real toolkit behaves, and a player
        // adjusting their aim mid-press should not lose the press.
        state.pressed = true;
    } else if (pressEdge && state.hovered) {
        state.pressed = true;
    }

    // The release has to happen over the same button the press started on.
    // Testing only "the pointer is up and over the button" would fire for a
    // press that began somewhere else entirely - which is how a player who
    // drags across a menu ends up activating whatever they let go over.
    state.clicked = previous.pressed && !pointer.down && state.hovered;

    return state;
}

SkinState ChooseSkinState(bool enabled, bool pressed, bool hovered, bool focused) {
    if (!enabled) return SkinState::Disabled;
    if (pressed) return SkinState::Pressed;
    if (hovered) return SkinState::Hover;
    if (focused) return SkinState::Focused;
    return SkinState::Normal;
}

namespace {

// The numbers a slider's arithmetic needs from its range, once. A range that is not two finite numbers with the maximum above the minimum has no span: it is held
// at its minimum (zero when that is not a number either) and has a fraction of zero, rather than a division by it.
struct SliderSpan {
    float minValue{0.0f};
    float span{0.0f};   // maxValue - minValue, above zero, or zero for a range with none
};

SliderSpan spanOf(const UISliderRange& range) {
    SliderSpan out;
    if (!std::isfinite(range.minValue) || !std::isfinite(range.maxValue)) return out;
    out.minValue = range.minValue;
    if (range.maxValue > range.minValue) out.span = range.maxValue - range.minValue;
    return out;
}

// The handle's length along the axis (its cross-axis size, or the whole length when that is shorter) and the travel it has.
struct SliderAxis {
    float length{0.0f};   // the rectangle's size along the slider's axis
    float cross{0.0f};    // and across it
    float handle{0.0f};   // the handle's length along the axis
    float travel{0.0f};   // length - handle
};

SliderAxis axisOf(const UISliderRange& range, const UIRect& rect) {
    SliderAxis out;
    const glm::vec2 size = rect.size();
    out.length = std::max(0.0f, range.horizontal ? size.x : size.y);
    out.cross = std::max(0.0f, range.horizontal ? size.y : size.x);
    out.handle = std::min(out.cross, out.length);
    out.travel = out.length - out.handle;
    return out;
}

float fractionOf(const SliderSpan& span, float value) {
    if (!(span.span > 0.0f) || !std::isfinite(value)) return 0.0f;
    return std::clamp((value - span.minValue) / span.span, 0.0f, 1.0f);
}

// A pointer coordinate as a distance along the axis from the minimum end: from the left, or from the BOTTOM.
float alongOf(const UISliderRange& range, const UIRect& rect, const glm::vec2& position) {
    return range.horizontal ? position.x - rect.min.x : rect.max.y - position.y;
}

} // namespace

UISliderGeometry SliderGeometry(const UISliderRange& range, float value, const UIRect& rect) {
    UISliderGeometry out;
    const SliderAxis axis = axisOf(range, rect);
    out.fraction = fractionOf(spanOf(range), value);

    const float handleStart = out.fraction * axis.travel;        // from the minimum end, to the handle's near edge
    const float handleCentre = handleStart + axis.handle * 0.5f;
    const float thickness = axis.cross * 0.4f;
    const float trackStart = (axis.cross - thickness) * 0.5f;     // across the axis, from the rectangle's edge

    if (range.horizontal) {
        out.handle = UIRect{glm::vec2(rect.min.x + handleStart, rect.min.y), glm::vec2(rect.min.x + handleStart + axis.handle, rect.min.y + axis.cross)};
        out.track = UIRect{glm::vec2(rect.min.x, rect.min.y + trackStart), glm::vec2(rect.min.x + axis.length, rect.min.y + trackStart + thickness)};
        out.fill = UIRect{out.track.min, glm::vec2(rect.min.x + handleCentre, out.track.max.y)};
    } else {
        // The minimum is at the bottom, so distances along the axis are measured up from rect.max.y.
        out.handle = UIRect{glm::vec2(rect.min.x, rect.max.y - handleStart - axis.handle), glm::vec2(rect.min.x + axis.cross, rect.max.y - handleStart)};
        out.track = UIRect{glm::vec2(rect.min.x + trackStart, rect.max.y - axis.length), glm::vec2(rect.min.x + trackStart + thickness, rect.max.y)};
        out.fill = UIRect{glm::vec2(out.track.min.x, rect.max.y - handleCentre), out.track.max};
    }
    return out;
}

float SnapSliderValue(const UISliderRange& range, float value) {
    const SliderSpan span = spanOf(range);
    if (!(span.span > 0.0f) || !std::isfinite(span.minValue + span.span)) return span.minValue;
    if (std::isnan(value)) return span.minValue;
    const float maxValue = span.minValue + span.span;
    const float clamped = std::clamp(value, span.minValue, maxValue);
    if (!(range.step > 0.0f) || !std::isfinite(range.step)) return clamped;

    const float steps = std::round((clamped - span.minValue) / range.step);
    if (!std::isfinite(steps)) return clamped;   // a step too small to divide by: continuous
    float snapped = std::min(span.minValue + steps * range.step, maxValue);
    // The maximum is reachable even when it is not on the grid: the nearer of the grid point and the end.
    if (maxValue - clamped < std::fabs(clamped - snapped)) snapped = maxValue;
    return snapped;
}

float StepSlider(const UISliderRange& range, float value, int direction) {
    const SliderSpan span = spanOf(range);
    float amount = (range.step > 0.0f && std::isfinite(range.step)) ? range.step : span.span * 0.1f;
    if (!(amount > 0.0f)) amount = 0.0f;
    const float sign = direction > 0 ? 1.0f : (direction < 0 ? -1.0f : 0.0f);
    // A NaN value is the minimum before the step is taken, not after: NaN plus a step is NaN, and a step from nowhere is a step from the start.
    const float from = std::isnan(value) ? span.minValue : value;
    return SnapSliderValue(range, from + sign * amount);
}

UISliderState UpdateSlider(const UISliderState& previous, const UISliderRange& range, const UIRect& rect, const UIPointer& pointer) {
    UISliderState state;
    state.value = previous.value;

    // Something else owns the pointer: a drag in progress is dropped (a slider left held while a dialog is open would move the moment it closed), the value stays.
    if (!pointer.active) return state;

    state.hovered = Contains(rect, pointer.position);

    const bool pressEdge = pointer.down && !pointer.wasDown;
    const SliderAxis axis = axisOf(range, rect);
    const SliderSpan span = spanOf(range);

    // A press that takes the HANDLE moves nothing: it is taken where it is, however the pointer sits on it. Everything else that drags - a press on the track, a held
    // drag - sets the value from where the pointer is.
    bool tookTheHandle = false;
    bool readsThePointer = true;
    if (previous.dragging && pointer.down) {
        // Still held. The rectangle is not tested again, as a held button's is not: the drag belongs to the slider until the pointer comes up.
        state.dragging = true;
        state.grabOffset = previous.grabOffset;
        // A pointer that has not moved says nothing new: what the value is now (a key's step, a script's write, a layout that moved under it) stands until the hand moves.
        readsThePointer = pointer.position != previous.lastPointer;
    } else if (pressEdge && state.hovered) {
        state.dragging = true;
        // On the handle: keep where it was taken. On the track: the handle's centre goes to the pointer.
        const UISliderGeometry geometry = SliderGeometry(range, previous.value, rect);
        if (Contains(geometry.handle, pointer.position)) {
            const float centre = fractionOf(span, previous.value) * axis.travel + axis.handle * 0.5f;
            state.grabOffset = alongOf(range, rect, pointer.position) - centre;
            tookTheHandle = true;
        } else {
            state.grabOffset = 0.0f;
        }
    }

    // With no travel (a rectangle shorter than it is thick: the handle fills it) there is nowhere to move a value to, and a drag leaves it alone.
    state.lastPointer = pointer.position;
    if (state.dragging && readsThePointer && !tookTheHandle && axis.travel > 0.0f) {
        const float fraction = std::clamp((alongOf(range, rect, pointer.position) - state.grabOffset - axis.handle * 0.5f) / axis.travel, 0.0f, 1.0f);
        state.value = SnapSliderValue(range, span.minValue + fraction * span.span);
        state.changed = state.value != previous.value;
    }
    return state;
}

bool ResolveRadio(std::vector<UIRadioEntry>& entries, size_t activated) {
    if (activated >= entries.size()) return false;
    UIRadioEntry& chosen = entries[activated];
    if (chosen.group <= 0) {
        chosen.checked = !chosen.checked;
        return true;
    }

    bool changed = false;
    if (!chosen.checked) {
        chosen.checked = true;
        changed = true;
    }
    for (size_t i = 0; i < entries.size(); ++i) {
        if (i == activated || entries[i].group != chosen.group || !entries[i].checked) continue;
        entries[i].checked = false;
        changed = true;
    }
    return changed;
}

namespace {

// A byte that continues a character rather than starting one. Every edit here
// steps over these, because a caret between two of them is inside a character
// and every splice made there produces a string that is not valid UTF-8 - which
// the font will not draw and the script ABI must not hand to a plugin.
bool isContinuation(unsigned char byte) { return (byte & 0xC0u) == 0x80u; }

int snapToLeadByte(const std::string& value, int index) {
    const int size = static_cast<int>(value.size());
    if (index <= 0) return 0;
    if (index >= size) return size;
    while (index > 0 && isContinuation(static_cast<unsigned char>(value[static_cast<size_t>(index)]))) {
        --index;
    }
    return index;
}

int nextCharacter(const std::string& value, int index) {
    const int size = static_cast<int>(value.size());
    if (index >= size) return size;
    ++index;
    while (index < size && isContinuation(static_cast<unsigned char>(value[static_cast<size_t>(index)]))) {
        ++index;
    }
    return index;
}

// How many CHARACTERS the string holds, which is what an author counts and is
// not the same as how many bytes it takes.
int characterCount(const std::string& value) {
    int count = 0;
    for (const char byte : value) {
        if (!isContinuation(static_cast<unsigned char>(byte))) ++count;
    }
    return count;
}

int previousCharacter(const std::string& value, int index) {
    if (index <= 0) return 0;
    --index;
    while (index > 0 && isContinuation(static_cast<unsigned char>(value[static_cast<size_t>(index)]))) {
        --index;
    }
    return index;
}

// UTF-8 for one codepoint, appended. Returns how many bytes it took, or 0 for
// something that is not a character worth having in a name: a control code, a
// surrogate half - which is not a codepoint at all, only half of an encoding
// GLFW does not use - or anything past the top of Unicode.
int encodeUtf8(unsigned int codepoint, char out[4]) {
    if (codepoint < 0x20u || codepoint == 0x7Fu) return 0;
    if (codepoint >= 0xD800u && codepoint <= 0xDFFFu) return 0;
    if (codepoint > 0x10FFFFu) return 0;

    if (codepoint < 0x80u) {
        out[0] = static_cast<char>(codepoint);
        return 1;
    }
    if (codepoint < 0x800u) {
        out[0] = static_cast<char>(0xC0u | (codepoint >> 6));
        out[1] = static_cast<char>(0x80u | (codepoint & 0x3Fu));
        return 2;
    }
    if (codepoint < 0x10000u) {
        out[0] = static_cast<char>(0xE0u | (codepoint >> 12));
        out[1] = static_cast<char>(0x80u | ((codepoint >> 6) & 0x3Fu));
        out[2] = static_cast<char>(0x80u | (codepoint & 0x3Fu));
        return 3;
    }
    out[0] = static_cast<char>(0xF0u | (codepoint >> 18));
    out[1] = static_cast<char>(0x80u | ((codepoint >> 12) & 0x3Fu));
    out[2] = static_cast<char>(0x80u | ((codepoint >> 6) & 0x3Fu));
    out[3] = static_cast<char>(0x80u | (codepoint & 0x3Fu));
    return 4;
}

} // namespace

UITextEditState EditText(const UITextEditState& previous, std::string& value,
                         int maxLength, const UIKeyboard& keyboard) {
    UITextEditState state{};

    // submitted and cancelled are one-frame flags and are deliberately not
    // carried over, for the same reason a button's `clicked` is not: a submit
    // that stayed true would be acted on every frame until the next keystroke.
    state.caret = snapToLeadByte(value, previous.caret);

    // Something else owns the keyboard. The caret is still snapped above -
    // the value may have been changed by a script since - but nothing is typed
    // and nothing is submitted.
    if (!keyboard.active) return state;

    // Characters first, then the edit keys.
    //
    // Within one frame that ordering is arbitrary and it is the one place not
    // having a merged event queue shows: type 'x' and press Backspace inside
    // the same frame and the backspace erases what was before the 'x' and keeps
    // the 'x', rather than erasing it. Unreachable at typing speed and sixty
    // frames a second, reachable during a hitch, and cheap to live with next to
    // a second GLFW callback and a discriminated union.
    // Counted once and kept up to date, rather than walked per character: a
    // field is short and this loop is short, but recounting inside it makes the
    // cost quadratic in the length of a name for no reason.
    int length = maxLength > 0 ? characterCount(value) : 0;

    for (int i = 0; i < keyboard.characterCount && keyboard.characters; ++i) {
        char encoded[4];
        const int bytes = encodeUtf8(keyboard.characters[i], encoded);
        if (bytes == 0) continue;

        // Characters, because that is what the author counted. Whole ones -
        // there is no such thing as most of a character, and a value cut
        // through the middle of one is a string the font will not draw and the
        // script ABI must not hand to a plugin.
        if (maxLength > 0 && length >= maxLength) continue;

        value.insert(static_cast<size_t>(state.caret), encoded, static_cast<size_t>(bytes));
        state.caret += bytes;
        ++length;
    }

    if (keyboard.backspace && state.caret > 0) {
        const int from = previousCharacter(value, state.caret);
        value.erase(static_cast<size_t>(from), static_cast<size_t>(state.caret - from));
        state.caret = from;
    }

    if (keyboard.deleteForward && state.caret < static_cast<int>(value.size())) {
        const int to = nextCharacter(value, state.caret);
        value.erase(static_cast<size_t>(state.caret), static_cast<size_t>(to - state.caret));
    }

    // The caret moves by CHARACTERS, not bytes: an arrow key that stepped one
    // byte would land inside a two-byte letter and the next edit would split it.
    if (keyboard.caretLeft)  state.caret = previousCharacter(value, state.caret);
    if (keyboard.caretRight) state.caret = nextCharacter(value, state.caret);
    if (keyboard.caretHome)  state.caret = 0;
    if (keyboard.caretEnd)   state.caret = static_cast<int>(value.size());

    state.submitted = keyboard.submit;
    state.cancelled = keyboard.cancel;

    // A last clamp, because a script may have replaced the value underneath a
    // focused field between frames - setText is reachable from the plugin ABI -
    // and every index above was computed against the string as it was.
    state.caret = snapToLeadByte(value, state.caret);
    return state;
}

int SliceNine(const UIRect& box, const glm::vec2& textureSize, float left, float top,
              float right, float bottom, float scale, UIPatch out[9]) {
    if (textureSize.x <= 0.0f || textureSize.y <= 0.0f) return 0;
    if (left <= 0.0f && top <= 0.0f && right <= 0.0f && bottom <= 0.0f) return 0;

    const float boxWidth = box.max.x - box.min.x;
    const float boxHeight = box.max.y - box.min.y;
    if (boxWidth <= 0.0f || boxHeight <= 0.0f) return 0;

    // The borders as they land ON SCREEN, which is where they have to fit.
    const float screenLeft = std::max(left, 0.0f) * scale;
    const float screenTop = std::max(top, 0.0f) * scale;
    const float screenRight = std::max(right, 0.0f) * scale;
    const float screenBottom = std::max(bottom, 0.0f) * scale;

    // TOO SMALL FOR ITS OWN FRAME. Refused rather than squeezed: shrinking
    // the borders to fit would silently redesign the art, and the naive
    // arithmetic would produce a middle of negative width whose patches
    // overlap and read as a doubled, mirrored frame. One stretched quad is a
    // legible symptom of a box too small for its own corners.
    if (screenLeft + screenRight >= boxWidth) return 0;
    if (screenTop + screenBottom >= boxHeight) return 0;

    // And as fractions of the texture, which is what a UV is. The border is
    // authored in texture pixels precisely so that re-exporting the art at
    // another resolution changes this number and not the authored one.
    const float uvLeft = std::max(left, 0.0f) / textureSize.x;
    const float uvTop = std::max(top, 0.0f) / textureSize.y;
    const float uvRight = std::max(right, 0.0f) / textureSize.x;
    const float uvBottom = std::max(bottom, 0.0f) / textureSize.y;

    // A border wider than the texture it is cut from is a typo, and would
    // give a middle column with its edges crossed over.
    if (uvLeft + uvRight >= 1.0f || uvTop + uvBottom >= 1.0f) return 0;

    // The four cut lines on each axis, on screen and in the texture. Writing
    // them out once is what keeps the nine patches below from each deriving
    // their own edges and disagreeing at a seam.
    const float x[4] = { box.min.x, box.min.x + screenLeft, box.max.x - screenRight, box.max.x };
    const float y[4] = { box.min.y, box.min.y + screenTop, box.max.y - screenBottom, box.max.y };
    const float u[4] = { 0.0f, uvLeft, 1.0f - uvRight, 1.0f };
    const float v[4] = { 0.0f, uvTop, 1.0f - uvBottom, 1.0f };

    int count = 0;
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            // A zero-width column or zero-height row happens whenever an edge
            // is not sliced - a frame with only left and right borders has no
            // top or bottom strip - and a patch with no area is a draw call
            // that paints nothing.
            if (x[column + 1] <= x[column] || y[row + 1] <= y[row]) continue;

            UIPatch& patch = out[count++];
            patch.rect.min = glm::vec2(x[column], y[row]);
            patch.rect.max = glm::vec2(x[column + 1], y[row + 1]);
            patch.uvMin = glm::vec2(u[column], v[row]);
            patch.uvMax = glm::vec2(u[column + 1], v[row + 1]);
        }
    }
    return count;
}

int TileNine(const UIRect& box, const glm::vec2& textureSize, float left, float top, float right, float bottom, float scale, std::vector<UIPatch>& out,
             const glm::vec2& uvMin, const glm::vec2& uvMax, bool* capped) {
    out.clear();
    if (capped != nullptr) *capped = false;
    const glm::vec2 boxSize = box.max - box.min;
    if (!(textureSize.x > 0.0f && textureSize.y > 0.0f && boxSize.x > 0.0f && boxSize.y > 0.0f && scale > 0.0f)) return 0;

    const bool framed = left > 0.0f || top > 0.0f || right > 0.0f || bottom > 0.0f;
    UIPatch base[9];
    int parts = 1;
    base[0] = UIPatch{box, uvMin, uvMax};
    if (framed) {
        parts = SliceNine(box, textureSize, left, top, right, bottom, scale, base);
        if (parts == 0) return 0;
    }

    // The middle of the picture, as fractions of it (SliceNine's own numbers) and as the size one repeat of it has in the box.
    const glm::vec2 cutMin(std::max(left, 0.0f) / textureSize.x, std::max(top, 0.0f) / textureSize.y);
    const glm::vec2 cutMax(1.0f - std::max(right, 0.0f) / textureSize.x, 1.0f - std::max(bottom, 0.0f) / textureSize.y);
    const glm::vec2 tile = framed ? textureSize * (cutMax - cutMin) * scale : textureSize * glm::abs(uvMax - uvMin) * scale;

    // Which parts repeat, and how often, counted before anything is written so that a huge box costs nothing.
    struct Repeats {
        bool x{false};
        bool y{false};
        int across{1};
        int down{1};
    };
    Repeats repeats[9];
    const auto times = [](float length, float step) {
        if (!(step > 0.0f)) return static_cast<double>(kMaxTiledPatches) + 1.0;
        // A hair over a whole number of tiles is that number, not one more tile of no width.
        return std::max(std::ceil(static_cast<double>(length) / static_cast<double>(step) - 1e-4), 1.0);
    };
    double total = 0.0;
    for (int i = 0; i < parts; ++i) {
        Repeats& r = repeats[i];
        r.x = !framed || (base[i].uvMin.x == cutMin.x && base[i].uvMax.x == cutMax.x);
        r.y = !framed || (base[i].uvMin.y == cutMin.y && base[i].uvMax.y == cutMax.y);
        const double across = r.x ? times(base[i].rect.max.x - base[i].rect.min.x, tile.x) : 1.0;
        const double down = r.y ? times(base[i].rect.max.y - base[i].rect.min.y, tile.y) : 1.0;
        total += across * down;
        if (!(total <= static_cast<double>(kMaxTiledPatches))) {
            if (capped != nullptr) *capped = true;
            if (framed) out.assign(base, base + parts);
            return static_cast<int>(out.size());
        }
        r.across = static_cast<int>(across);
        r.down = static_cast<int>(down);
    }

    // One axis of one tile: its two edges and the part of the picture between them. An edge two tiles share is computed the same way for both.
    struct Cut {
        float from, to, uvFrom, uvTo;
    };
    const auto cut = [](bool repeats, int index, int count, float from, float to, float uvFrom, float uvTo, float step) {
        if (!repeats) return Cut{from, to, uvFrom, uvTo};
        const float start = from + static_cast<float>(index) * step;
        const float end = index + 1 == count ? to : from + static_cast<float>(index + 1) * step;
        const float shown = (end - start) / step;
        return Cut{start, end, uvFrom, shown >= 1.0f - 1e-5f ? uvTo : uvFrom + (uvTo - uvFrom) * shown};
    };
    out.reserve(static_cast<std::size_t>(total));
    for (int i = 0; i < parts; ++i) {
        const UIPatch& part = base[i];
        const Repeats& r = repeats[i];
        for (int row = 0; row < r.down; ++row) {
            const Cut y = cut(r.y, row, r.down, part.rect.min.y, part.rect.max.y, part.uvMin.y, part.uvMax.y, tile.y);
            for (int column = 0; column < r.across; ++column) {
                const Cut x = cut(r.x, column, r.across, part.rect.min.x, part.rect.max.x, part.uvMin.x, part.uvMax.x, tile.x);
                out.push_back(UIPatch{UIRect{{x.from, y.from}, {x.to, y.to}}, {x.uvFrom, y.uvFrom}, {x.uvTo, y.uvTo}});
            }
        }
    }
    return static_cast<int>(out.size());
}

// ---- Focus navigation (S14, stage 4) --------------------------------------

namespace {

glm::vec2 centreOf(const UIRect& rect) { return (rect.min + rect.max) * 0.5f; }

// How far along a direction, and how far to the side of it, a displacement is. Screen space: y grows downward, so Down is +y.
struct Offset {
    float along{0.0f};
    float aside{0.0f};
};

Offset offsetIn(const glm::vec2& displacement, UINavDirection direction) {
    switch (direction) {
        case UINavDirection::Up:    return {-displacement.y, std::fabs(displacement.x)};
        case UINavDirection::Down:  return {displacement.y, std::fabs(displacement.x)};
        case UINavDirection::Left:  return {-displacement.x, std::fabs(displacement.y)};
        case UINavDirection::Right: return {displacement.x, std::fabs(displacement.y)};
    }
    return {};
}

// Better means a lower cost, then a smaller sideways offset; the caller keeps the earlier of two that tie on both by only replacing on a strictly better one.
struct Choice {
    entt::entity entity{entt::null};
    float cost{0.0f};
    float aside{0.0f};

    bool beats(float otherCost, float otherAside) const {
        if (entity == entt::null) return true;
        if (otherCost != cost) return otherCost < cost;
        return otherAside < aside;
    }
};

}  // namespace

entt::entity NavigateFocus(const std::vector<UINavCandidate>& candidates, entt::entity from, UINavDirection direction, bool wrap) {
    if (from == entt::null) return entt::null;
    const UINavCandidate* origin = nullptr;
    for (const UINavCandidate& candidate : candidates) {
        if (candidate.entity == from) {
            origin = &candidate;
            break;
        }
    }
    if (origin == nullptr) return entt::null;

    // A named neighbour (UINavigationNeighboursComponent) goes first, when it is something focus can rest on; itself holds the focus where it is.
    const entt::entity named = origin->neighbours[static_cast<size_t>(direction)];
    if (named != entt::null) {
        for (const UINavCandidate& candidate : candidates) {
            if (candidate.entity == named) return named;
        }
    }

    const glm::vec2 here = centreOf(origin->rect);
    Choice ahead;    // the nearest strictly in the half-plane the direction names
    Choice behind;   // for a wrap: the farthest strictly the other way, a sideways offset counting against it as it does for the near one
    for (const UINavCandidate& candidate : candidates) {
        if (candidate.entity == from) continue;
        const Offset offset = offsetIn(centreOf(candidate.rect) - here, direction);
        if (offset.along > 0.0f) {
            const float cost = offset.along + 2.0f * offset.aside;
            if (ahead.beats(cost, offset.aside)) ahead = Choice{candidate.entity, cost, offset.aside};
        } else if (offset.along < 0.0f) {
            const float cost = -(-offset.along - 2.0f * offset.aside);   // the farther and the straighter, the lower
            if (behind.beats(cost, offset.aside)) behind = Choice{candidate.entity, cost, offset.aside};
        }
    }
    if (ahead.entity != entt::null) return ahead.entity;
    if (wrap && behind.entity != entt::null) return behind.entity;
    return from;
}

std::optional<UINavDirection> StickNavDirection(const glm::vec2& stick, std::optional<UINavDirection> held) {
    const auto along = [&stick](UINavDirection direction) {
        switch (direction) {
            case UINavDirection::Up: return -stick.y;
            case UINavDirection::Down: return stick.y;
            case UINavDirection::Left: return -stick.x;
            case UINavDirection::Right: return stick.x;
        }
        return 0.0f;
    };
    if (held && along(*held) >= kNavStickRelease) return held;
    const float x = std::fabs(stick.x);
    const float y = std::fabs(stick.y);
    if (x >= y && x >= kNavStickPress) return stick.x < 0.0f ? UINavDirection::Left : UINavDirection::Right;
    if (y > x && y >= kNavStickPress) return stick.y < 0.0f ? UINavDirection::Up : UINavDirection::Down;
    return std::nullopt;
}

void ApplyHeldNavigation(UINavHeld& held, const UINavigationSettings& settings, const UINavLevels& keys, const glm::vec2& stick, float deltaSeconds, UINavInput& input) {
    bool* const edges[4] = {&input.up, &input.down, &input.left, &input.right};
    bool levels[4] = {keys.up, keys.down, keys.left, keys.right};

    const std::optional<UINavDirection> pushed = settings.leftStick ? StickNavDirection(stick, held.stick) : std::nullopt;
    if (held.primed && pushed && pushed != held.stick) *edges[static_cast<size_t>(*pushed)] = true;
    held.stick = pushed;
    held.primed = true;
    if (pushed) levels[static_cast<size_t>(*pushed)] = true;

    if (!(settings.repeatDelay > 0.0f) || !(settings.repeatInterval > 0.0f)) {
        held.repeating.reset();
        return;
    }
    for (size_t direction = 0; direction < 4; ++direction) {
        if (!*edges[direction]) continue;
        held.repeating = static_cast<UINavDirection>(direction);
        held.untilRepeat = settings.repeatDelay;
        return;
    }
    if (!held.repeating || !levels[static_cast<size_t>(*held.repeating)]) {
        held.repeating.reset();
        return;
    }
    // One press a frame at most: a long frame does not pay out the repeats it swallowed.
    held.untilRepeat -= deltaSeconds;
    if (held.untilRepeat <= 1.0e-5f) {
        *edges[static_cast<size_t>(*held.repeating)] = true;
        held.untilRepeat = settings.repeatInterval;
    }
}

entt::entity FirstFocusable(const std::vector<UINavCandidate>& candidates) {
    const UINavCandidate* best = nullptr;
    for (const UINavCandidate& candidate : candidates) {
        if (best == nullptr || candidate.rect.min.y < best->rect.min.y ||
            (candidate.rect.min.y == best->rect.min.y && candidate.rect.min.x < best->rect.min.x)) {
            best = &candidate;
        }
    }
    return best != nullptr ? best->entity : entt::null;
}

UINavResult UpdateNavigation(const UINavigationState& previous, const UINavigationSettings& settings, const UINavInput& input, const std::vector<UINavCandidate>& candidates) {
    UINavResult result;
    if (!settings.enabled) return result;   // the state is the cleared one

    // The active set: what the highest layer that has anything focusable holds.
    std::vector<UINavCandidate> active;
    int32_t top = 0;
    bool any = false;
    for (const UINavCandidate& candidate : candidates) {
        if (!any || candidate.layer > top) top = candidate.layer;
        any = true;
    }
    for (const UINavCandidate& candidate : candidates) {
        if (candidate.layer == top) active.push_back(candidate);
    }

    const UINavCandidate* focused = nullptr;
    if (previous.focused != entt::null) {
        for (const UINavCandidate& candidate : active) {
            if (candidate.entity == previous.focused) {
                focused = &candidate;
                break;
            }
        }
    }

    result.state = previous;
    if (focused == nullptr) result.state = UINavigationState{};   // a focus that is not there to be focused: gone, and its ring with it

    const bool pressedSomething = input.up || input.down || input.left || input.right || input.accept;
    if (!pressedSomething) {
        if (input.pointerMoved) result.state.ringVisible = false;
        return result;
    }
    if (active.empty()) return result;

    if (focused == nullptr) {
        result.state.focused = FirstFocusable(active);
        result.state.ringVisible = true;
        return result;
    }
    if (!result.state.ringVisible) {
        result.state.ringVisible = true;
        return result;
    }

    // One direction a frame, in a fixed order; a direction beats an accept.
    const bool horizontalSlider = focused->kind == UINavKind::Slider && focused->horizontal;
    const bool verticalSlider = focused->kind == UINavKind::Slider && !focused->horizontal;
    const auto move = [&](UINavDirection direction) {
        result.state.focused = NavigateFocus(active, focused->entity, direction, settings.wrap);
    };
    const auto step = [&](int direction) {
        result.stepped = focused->entity;
        result.stepDirection = direction;
    };
    if (input.up) {
        if (verticalSlider) step(1); else move(UINavDirection::Up);
    } else if (input.down) {
        if (verticalSlider) step(-1); else move(UINavDirection::Down);
    } else if (input.left) {
        if (horizontalSlider) step(-1); else move(UINavDirection::Left);
    } else if (input.right) {
        if (horizontalSlider) step(1); else move(UINavDirection::Right);
    } else if (input.accept && focused->kind != UINavKind::Slider) {
        result.activated = focused->entity;
    }
    return result;
}

} // namespace UICanvas

} // namespace Supersonic
