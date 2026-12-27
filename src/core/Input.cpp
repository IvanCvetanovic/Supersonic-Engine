#include "core/Input.hpp"

#include "core/DetMath.hpp"
#include "core/InputMap.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>
#include <unordered_set>

namespace Supersonic {

namespace {

// One ordered list of sources per action and per axis (core/InputSource.hpp). The Bind* calls append
// to it; the .inputmap asset is the same list written down.
using SourceList = std::vector<InputSource>;
std::unordered_map<std::string, SourceList> g_actions;
std::unordered_map<std::string, SourceList> g_axes;

StickProcessing g_sticks[2];

std::vector<std::string> g_actionNames;
std::vector<std::string> g_axisNames;

// What the game's own code added through the Bind* calls and SetStickProcessing, as opposed to what a map says (Input.hpp,
// CodeBoundMap). Every entry is a source the table really holds: ApplyMap drops the ones its map leaves out.
struct CodeBound {
    bool forAxis{false};
    std::string name;
    InputSource source;
};
std::vector<CodeBound> g_codeBound;
bool g_stickByCode[2] = {false, false};
// Off while the defaults are loaded: they are the engine's, not a game's code.
bool g_recordCodeBinds = true;

RawInputState g_current;
RawInputState g_previous;
bool g_hasPrevious = false;

// The levels a tick and a frame read: what the devices' bindings hold OR what the source that is not a device does (HU14). The devices' alone are beside them.
std::unordered_map<std::string, bool> g_actionCurrent;
std::unordered_map<std::string, bool> g_actionPrevious;
std::unordered_map<std::string, bool> g_deviceCurrent;

// The sources' word (the game's and the widgets'), and every name either has ever held since ClearBindings (in the order first held), so a recording names them.
struct VirtualState {
    std::unordered_set<std::string> actions;
    std::unordered_map<std::string, float> axes;
};
VirtualState g_virtual[2];   // by VirtualSource
std::vector<std::string> g_virtualActionNames;
std::vector<std::string> g_virtualAxisNames;

// HU10, hold-to-toggle: the actions that are switches, and each one's joined level before the switch (now and at the last frame), from which a press is read.
std::set<std::string> g_toggleActions;
std::unordered_map<std::string, bool> g_rawCurrent;
std::unordered_map<std::string, bool> g_rawPrevious;

// What this frame's edges and switches are measured from: last frame's levels, or what a tick has taken since (HU14). So a level a source changes later in the frame is
// one edge, and an edge a tick already has is not latched again.
std::unordered_map<std::string, bool> g_edgeFrom;
std::unordered_map<std::string, bool> g_rawFrom;
// A word said while a tick runs (from BeginTickInput to EndReplayedTick) waits here for the next one, so that a tick reads one input from its first line to its last.
bool g_inTick = false;
std::optional<VirtualInput> g_saidInTick[2];   // by VirtualSource
// This frame's input was dropped (DiscardPendingTickInput), so a word said on it later is dropped too.
bool g_frameDiscarded = false;

// The contacts the source has claimed, and which of them is the pointer (-1: none).
std::vector<int> g_claims;
int g_pointerClaim = -1;
// The pointer is still where a claimed finger left it: set when that claim ends, cleared when the pointer moves or is pressed.
bool g_pointerLeft = false;
glm::vec2 g_pointerLeftAt{0.0f};

// Edges that have happened but no tick has consumed yet, and the set the tick
// currently running is allowed to see. Two sets rather than one because a frame
// may run several ticks, and only the first of them may see a given press.
std::unordered_set<std::string> g_pendingPress;
std::unordered_set<std::string> g_pendingRelease;
std::unordered_set<std::string> g_tickPress;
std::unordered_set<std::string> g_tickRelease;

// The edges this frame added to the pending sets, so a SetVirtualInput that changes the levels can take them back and add the right ones.
std::vector<std::string> g_framePress;
std::vector<std::string> g_frameRelease;

// The wheel's latch, beside the edges': summed per frame into the pending
// value, handed whole to the next tick.
float g_pendingScroll = 0.0f;
float g_tickScroll = 0.0f;

// And the pointer's movement, which is a per-frame difference of two positions and so
// needs the same latch: summed over every frame since the last tick into the pending
// value, handed whole to the next tick.
glm::vec2 g_pendingMouseDelta{0.0f};
glm::vec2 g_tickMouseDelta{0.0f};
glm::vec2 g_pendingMouseDeltaBeforeFrame{0.0f};   // what was pending before this frame's movement was added

// A recorded tick, standing in for the devices while it runs.
//
// Separate storage rather than writing over g_actionCurrent and g_tickPress,
// which would have been fewer lines and one bug: those are also what the
// editor, the UI and the camera read once a frame, and overwriting them would
// mean a replay stole the mouse from the person watching it. Everything here
// is consulted only while g_replayingTick is raised, which is only inside a
// tick.
bool g_replayingTick = false;
std::unordered_set<std::string> g_replayDown;
std::unordered_set<std::string> g_replayPress;
std::unordered_set<std::string> g_replayRelease;
std::unordered_map<std::string, float> g_replayAxes;
float g_replayScroll = 0.0f;
glm::vec2 g_replayMouseDelta{0.0f};
glm::vec2 g_replayMousePosition{0.0f};
std::vector<Contact> g_replayContacts;
uint32_t g_replayPadMask = 0;

glm::vec2 g_mouseDelta{0.0f};

// This frame's contacts, with the phase and delta a snapshot cannot carry.
//
// Rebuilt every Update rather than stored on the snapshot, because one of these
// - the one that just lifted - is not in the current snapshot at all.
std::vector<Contact> g_contacts;
// g_contacts without the claimed ones.
std::vector<Contact> g_visibleContacts;

// Where a contact was in a snapshot, or nothing.
const RawContact* findRaw(const RawInputState& state, int id) {
    const int count = std::min(state.contactCount, Touch::kMaxContacts);
    for (int i = 0; i < count; ++i) {
        if (state.contacts[i].id == id) return &state.contacts[i];
    }
    return nullptr;
}

// Compares the two snapshots and works out what each finger is doing.
//
// Everything still down first, in the order the device reported it, then
// everything that lifted. An id of -1 is skipped: it is what an unfilled slot
// holds, and a device that reports a count larger than the array it filled
// would otherwise produce a phantom finger at the origin.
void rebuildContacts() {
    g_contacts.clear();

    const int count = std::min(g_current.contactCount, Touch::kMaxContacts);
    for (int i = 0; i < count; ++i) {
        const RawContact& now = g_current.contacts[i];
        if (now.id < 0) continue;

        Contact contact;
        contact.id = now.id;
        contact.position = now.position;

        if (const RawContact* before = findRaw(g_previous, now.id)) {
            contact.phase = ContactPhase::Moved;
            contact.delta = now.position - before->position;
        } else {
            // Nothing to subtract from. A gesture that measures movement from
            // the first frame of a touch measures it from here, and a delta
            // against a finger that did not exist last frame is the distance
            // from wherever the previous one happened to lift.
            contact.phase = ContactPhase::Began;
            contact.delta = glm::vec2(0.0f);
        }
        g_contacts.push_back(contact);
    }

    // And the ones that are gone. Reported once, at the last position they were
    // seen at: a gesture that ends on release has to see this frame or it never
    // ends at all.
    const int before = std::min(g_previous.contactCount, Touch::kMaxContacts);
    for (int i = 0; i < before; ++i) {
        const RawContact& gone = g_previous.contacts[i];
        if (gone.id < 0) continue;
        if (findRaw(g_current, gone.id)) continue;

        Contact contact;
        contact.id = gone.id;
        contact.position = gone.position;
        contact.delta = glm::vec2(0.0f);
        contact.phase = ContactPhase::Ended;
        g_contacts.push_back(contact);
    }
}

CursorMode g_requestedCursor = CursorMode::Normal;
bool g_cursorSuppressed = false;
bool g_windowFocused = true;

// IgnoreLiveDevices, and the snapshot Update takes in the devices' place.
bool g_liveDevicesIgnored = false;

// What the pads are asked to do with their motors, and the phone's (S12). Frame-level, outside any hash: see Rumble.
PadRumble g_rumble;

const RawInputState& awayFromTheDevices() {
    static const RawInputState away = [] {
        RawInputState state;
        state.mousePosition = Input::PointerAway();
        return state;
    }();
    return away;
}

// What the last Update ran under. Locking or releasing the pointer moves it -
// GLFW switches between screen coordinates and unbounded virtual ones, and puts
// it back where it was on the way out - so the first frame under a new mode has
// a previous position from the old coordinate space.
CursorMode g_cursorAtLastUpdate = CursorMode::Normal;

bool g_textCaptureActive = false;

// What is pressed in a frame's snapshot, for the inputs a listen can hear, indexed like the arrays below. A pad axis
// is pressed when its PROCESSED value is at or past half in either direction, and `axisSign` says which way.
struct Pressed {
    bool keys[Key::Last + 1]{};
    bool mouse[MouseButton::Count]{};
    bool padButtons[Pad::kMaxPads][Pad::ButtonCount]{};
    bool padAxes[Pad::kMaxPads][Pad::AxisCount]{};
    float axisSign[Pad::kMaxPads][Pad::AxisCount]{};
};

constexpr float kListenThreshold = 0.5f;

struct ListenState {
    bool armed = false;
    ListenFilter filter;
    Pressed held;   // what was down when it was armed, until it is let go
};
ListenState g_listen;

// Focus navigation holds the game's input (S14, stage 4): see Input::SetNavigationCaptureActive.
bool g_navCaptureActive = false;
bool g_navStickCapture = false;


bool keyInRange(int key) { return key >= 0 && key <= Key::Last; }

// A stick's settings brought into the ranges the maths is defined for. A NaN fails every comparison
// below, so it lands on the default like any other nonsense: the processing never reads a value it
// cannot reason about.
StickProcessing sanitised(StickProcessing p) {
    const StickProcessing defaults;
    if (p.shape != StickProcessing::Shape::Axial && p.shape != StickProcessing::Shape::Radial) p.shape = defaults.shape;
    if (!(p.deadzone >= 0.0f && p.deadzone <= 0.95f)) p.deadzone = defaults.deadzone;
    if (!(p.saturation > p.deadzone && p.saturation <= 1.0f)) p.saturation = defaults.saturation;
    if (!(p.exponent >= 0.25f && p.exponent <= 8.0f)) p.exponent = defaults.exponent;
    return p;
}

// The response curve, on a magnitude already brought to 0..1. Exponent 1 is skipped (the default must
// be the old numbers to the bit), 2 is a multiply, and anything else is the engine's own pow so the
// value is the same on every machine (DetMath: a libm pow is not).
float curved(float magnitude, float exponent) {
    if (exponent == 1.0f) return magnitude;
    if (exponent == 2.0f) return magnitude * magnitude;
    return DetMath::pow(magnitude, exponent);
}

// Which stick a pad axis belongs to, or -1 for a trigger.
int stickOf(int padAxis) { return padAxis >= Pad::LeftX && padAxis <= Pad::RightY ? (padAxis < Pad::RightX ? 0 : 1) : -1; }

// What a binding reads from one pad's axis: the stick's dead zone, saturation and curve for a stick, and
// 0..1 for a trigger. Rescales the live region so a control leaving the dead zone starts at zero rather
// than jumping to the dead zone's value; without that a stick feels like it snaps into motion.
//
// The default (Axial, 0.18, 1, 1) is the expression this file always evaluated - the same operations in
// the same order, so the same bits, the sign of a zero included (test_input holds it against a copy of the
// old arithmetic over 2001 values).
float processedPadAxis(const RawPadState& pad, int padAxis) {
    const int stick = stickOf(padAxis);
    if (stick < 0) {
        // A trigger rests at -1 and travels to +1 at the device; a binding reads 0..1, +0.0f at rest.
        return (pad.axes[padAxis] + 1.0f) * 0.5f;
    }

    const StickProcessing& settings = g_sticks[stick];
    if (settings.shape == StickProcessing::Shape::Axial) {
        const float value = pad.axes[padAxis];
        const float magnitude = std::fabs(value);
        if (magnitude <= settings.deadzone) return 0.0f;
        float scaled = (magnitude - settings.deadzone) / (settings.saturation - settings.deadzone);
        if (settings.saturation < 1.0f && scaled > 1.0f) scaled = 1.0f;
        scaled = curved(scaled, settings.exponent);
        return value < 0.0f ? -scaled : scaled;
    }

    // Radial: the pair together. A circular dead zone, the direction kept, and the length rescaled.
    const int xIndex = padAxis - (padAxis & 1);
    const float x = pad.axes[xIndex];
    const float y = pad.axes[xIndex + 1];
    const float length = std::sqrt(x * x + y * y);
    if (!(length > settings.deadzone)) return 0.0f;
    float scaled = (length - settings.deadzone) / (settings.saturation - settings.deadzone);
    if (scaled > 1.0f) scaled = 1.0f;
    scaled = curved(scaled, settings.exponent);
    return (padAxis == xIndex ? x : y) / length * scaled;
}

bool slotInRange(int pad) { return pad == Pad::kAnyPad || (pad >= 0 && pad < Pad::kMaxPads); }

// Calls `visit` for each connected pad a source listens to: its slot, or every connected slot in order.
template <typename Visit>
void forEachPad(const RawInputState& state, int pad, Visit&& visit) {
    const int first = pad == Pad::kAnyPad ? 0 : pad;
    const int last = pad == Pad::kAnyPad ? Pad::kMaxPads - 1 : pad;
    for (int slot = first; slot <= last; ++slot) {
        if (state.pads[slot].connected) visit(state.pads[slot]);
    }
}

bool evaluateBinding(const SourceList& sources, const RawInputState& state, bool navigationHolds, bool stickHeld) {
    // Any source satisfies the action, which is what lets a keyboard and a
    // gamepad drive the same game without either knowing about the other.
    //
    // Unless something is being typed into: then the keys belong to whatever is
    // accepting the name, and the same letters would otherwise walk the player
    // across the level while they spell it. The pad and the mouse below are not
    // gated, because nobody types with a thumbstick.
    //
    // Focus navigation holds the keys AND the pad buttons of every action but its own while its ring shows (`navigationHolds`, S14): the arrow keys and the D-pad that move
    // focus must not also walk the player. The mouse buttons are the pointer's and are not held. A stick is held only where it moves the focus (`stickHeld`: the left one,
    // under UINavigationSettings::leftStick).
    for (const InputSource& source : sources) {
        switch (source.kind) {
            case InputSource::Kind::Key:
                if (!g_textCaptureActive && !navigationHolds && keyInRange(source.a) && state.keys[source.a]) return true;
                break;
            case InputSource::Kind::MouseButton:
                if (source.a >= 0 && source.a < MouseButton::Count && state.mouseButtons[source.a]) return true;
                break;
            case InputSource::Kind::PadButton: {
                if (navigationHolds) break;
                bool down = false;
                forEachPad(state, source.pad, [&](const RawPadState& pad) {
                    if (source.a >= 0 && source.a < Pad::ButtonCount && pad.buttons[source.a]) down = true;
                });
                if (down) return true;
                break;
            }
            case InputSource::Kind::PadAxis: {
                if (stickHeld && (source.a == Pad::LeftX || source.a == Pad::LeftY)) break;
                bool down = false;
                forEachPad(state, source.pad, [&](const RawPadState& pad) {
                    if (source.a < 0 || source.a >= Pad::AxisCount) return;
                    const float value = processedPadAxis(pad, source.a);
                    if (source.value > 0.0f ? value >= source.value : value <= source.value) down = true;
                });
                if (down) return true;
                break;
            }
            case InputSource::Kind::KeyPair:
            case InputSource::Kind::PadButtonPair:
                break;   // an axis's, not an action's
        }
    }
    return false;
}

} // namespace

namespace {

// ---- The source that is not a device (HU14) ----------------------------------------------------------------------------------------------------

bool validVirtualName(const std::string& name) { return !name.empty() && name.find_first_of("\r\n") == std::string::npos; }

void noteName(std::vector<std::string>& names, const std::string& name) {
    if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
}

const Contact* findContact(int id) {
    for (const Contact& contact : g_contacts) {
        if (contact.id == id) return &contact;
    }
    return nullptr;
}

bool claimedContact(int id) { return std::find(g_claims.begin(), g_claims.end(), id) != g_claims.end(); }

// A claim lasts until its finger is gone; a finger that has just landed under a claimed id is a new one.
void pruneClaims() {
    std::erase_if(g_claims, [](int id) {
        const Contact* contact = findContact(id);
        return contact == nullptr || contact->phase == ContactPhase::Began;
    });
    if (g_pointerClaim >= 0 && !claimedContact(g_pointerClaim)) {
        g_pointerClaim = -1;
        g_pointerLeft = true;
        g_pointerLeftAt = g_current.mousePosition;
    }
}

void rebuildVisibleContacts() {
    g_visibleContacts.clear();
    for (const Contact& contact : g_contacts) {
        if (!claimedContact(contact.id)) g_visibleContacts.push_back(contact);
    }
}

// The claimed pointer's left button and movement are the source's. True when the button was down and is not now.
bool maskClaimedPointer() {
    if (g_pointerClaim < 0) return false;
    g_mouseDelta = glm::vec2(0.0f);
    const bool was = g_current.mouseButtons[MouseButton::Left];
    g_current.mouseButtons[MouseButton::Left] = false;
    return was;
}

void evaluateDevices() {
    for (const auto& [name, binding] : g_actions) {
        const bool other = !Input::IsNavigationAction(name);
        g_deviceCurrent[name] = evaluateBinding(binding, g_current, g_navCaptureActive && other, g_navStickCapture && other);
    }
}

// The levels are the devices' or the source's, and the edges that makes against the last frame's are latched for the next tick. Accumulated rather than assigned: several
// frames can pass between two ticks, and a press in any of them still happened.
void joinAndLatch() {
    for (auto& [name, down] : g_actionCurrent) down = false;
    for (const auto& [name, down] : g_deviceCurrent) g_actionCurrent[name] = down;
    for (const VirtualState& source : g_virtual) {
        for (const std::string& name : source.actions) g_actionCurrent[name] = true;
    }

    // A switch's level is the last one, turned over by a press of the joined level (HU10). Worked out from the last frame's levels only, so it can be worked out
    // again in the same frame when a source's word changes.
    for (const std::string& name : g_toggleActions) {
        const auto joined = g_actionCurrent.find(name);
        if (joined == g_actionCurrent.end()) continue;
        const bool raw = joined->second;
        g_rawCurrent[name] = raw;
        const auto before = g_rawFrom.find(name);
        const bool pressed = raw && !(before != g_rawFrom.end() && before->second);
        const auto was = g_edgeFrom.find(name);
        joined->second = (was != g_edgeFrom.end() && was->second) != pressed;
    }

    g_framePress.clear();
    g_frameRelease.clear();
    for (const auto& [name, down] : g_actionCurrent) {
        const auto from = g_edgeFrom.find(name);
        const bool wasDown = from != g_edgeFrom.end() && from->second;
        if (down && !wasDown && g_pendingPress.insert(name).second) g_framePress.push_back(name);
        if (!down && wasDown && g_pendingRelease.insert(name).second) g_frameRelease.push_back(name);
    }
}

// Takes back what this frame added to the pending sets, so that it can be added again after the levels have changed.
void undoFrameLatches() {
    for (const std::string& name : g_framePress) g_pendingPress.erase(name);
    for (const std::string& name : g_frameRelease) g_pendingRelease.erase(name);
    g_framePress.clear();
    g_frameRelease.clear();
}

void claimContacts(const std::vector<int>& ids) {
    for (const int id : ids) {
        const Contact* contact = findContact(id);
        if (id < 0 || contact == nullptr || claimedContact(id)) continue;
        g_claims.push_back(id);
        if (g_pointerClaim < 0 && g_current.mouseButtons[MouseButton::Left] && contact->position == g_current.mousePosition) g_pointerClaim = id;
    }
}

// Takes a source's word: what it holds now, and the fingers it claims. Newer than anything it said inside a tick.
void takeWord(const VirtualInput& input, VirtualSource source) {
    g_saidInTick[static_cast<int>(source)].reset();
    VirtualState& state = g_virtual[static_cast<int>(source)];
    state = VirtualState{};
    for (const std::string& name : input.actions) {
        if (!validVirtualName(name)) continue;
        state.actions.insert(name);
        noteName(g_virtualActionNames, name);
    }
    for (const auto& [name, value] : input.axes) {
        if (!validVirtualName(name)) continue;
        const float held = std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0.0f;
        const auto [it, added] = state.axes.try_emplace(name, held);
        if (!added && std::fabs(held) > std::fabs(it->second)) it->second = held;
        noteName(g_virtualAxisNames, name);
    }

    claimContacts(input.claimedContacts);
}

// Takes what was said inside a tick. True when there was anything.
bool takeSaidInTick() {
    bool taken = false;
    for (int i = 0; i < 2; ++i) {
        if (!g_saidInTick[i]) continue;
        const VirtualInput said = std::move(*g_saidInTick[i]);
        takeWord(said, static_cast<VirtualSource>(i));
        taken = true;
    }
    return taken;
}

// The frame's levels and latches worked out again, after the sources' words have changed them.
void settleWords() {
    rebuildVisibleContacts();
    // A claim made now takes this frame's click and movement back.
    if (g_pointerClaim >= 0) g_pendingMouseDelta = g_pendingMouseDeltaBeforeFrame;
    if (maskClaimedPointer()) evaluateDevices();
    joinAndLatch();
}

} // namespace

void Input::ClearBindings() {
    g_actions.clear();
    g_axes.clear();
    g_sticks[0] = StickProcessing{};
    g_sticks[1] = StickProcessing{};
    g_actionNames.clear();
    g_axisNames.clear();
    g_codeBound.clear();
    g_stickByCode[0] = g_stickByCode[1] = false;
    g_listen = ListenState{};
    g_actionCurrent.clear();
    g_actionPrevious.clear();
    g_deviceCurrent.clear();
    g_rawCurrent.clear();   // the switches' positions go with the levels; which actions are switches is the player's and stays
    g_rawPrevious.clear();
    g_edgeFrom.clear();
    g_rawFrom.clear();
    g_saidInTick[0].reset();
    g_saidInTick[1].reset();
    g_frameDiscarded = false;
    g_virtual[0] = g_virtual[1] = VirtualState{};
    g_virtualActionNames.clear();
    g_virtualAxisNames.clear();
    g_claims.clear();
    g_pointerClaim = -1;
    g_pointerLeft = false;
    g_framePress.clear();
    g_frameRelease.clear();
    g_pendingPress.clear();
    g_pendingRelease.clear();
    g_tickPress.clear();
    g_tickRelease.clear();
    g_pendingScroll = 0.0f;
    g_tickScroll = 0.0f;
    g_pendingMouseDelta = glm::vec2(0.0f);
    g_tickMouseDelta = glm::vec2(0.0f);
    g_hasPrevious = false;
    // One temporary, copied, rather than a second `RawInputState{}`. GCC 13.3 -
    // Ubuntu 24.04's compiler, and so what CI's ubuntu-latest runner has - dies
    // on that second assignment with an internal compiler error in
    // gimple_add_tmp_var. The copy is the same zeroed state either way.
    g_current = RawInputState{};
    g_previous = g_current;
    g_mouseDelta = glm::vec2(0.0f);
    g_contacts.clear();
    g_visibleContacts.clear();

    // A replay in progress is abandoned with everything else. Rebinding while
    // one runs is not a thing anybody should do, but leaving the flag raised
    // over a cleared binding table would make every action read from a
    // recording that no longer describes the actions that exist.
    EndReplayedTick();

    // The pointer and the keyboard are NOT reset here, and the first version of
    // this did reset them.
    //
    // It looked harmless because LoadDefaultBindings is the only caller and it
    // runs once at startup. It stops being harmless the day a settings screen
    // rebinds the controls: reloading the defaults mid-game would silently
    // release a locked pointer and hand the keyboard back, in the middle of a
    // first-person game, from a function whose name says it clears bindings.
    //
    // Who owns the mouse is not a binding. A test that needs it back where it
    // started says so with the ordinary setters, which are public precisely
    // because a game sets them too.
}

void Input::SynthesiseMouseContact(RawInputState& state) {
    if (state.mouseButtons[MouseButton::Left] && !CursorCaptureSuppressed()) {
        state.contacts[0].id = 0;
        state.contacts[0].position = state.mousePosition;
        state.contactCount = 1;
    } else {
        state.contactCount = 0;
    }
}

// THE QUERIES ARE WHAT MAKES A RECORDED FIELD REAL. Storing the contacts in
// the tick and parsing them back is worth nothing until the function a game
// calls consults them, which is why these three go through one accessor rather
// than reading g_contacts directly.
const std::vector<Contact>& Input::contactsNow() {
    return g_replayingTick ? g_replayContacts : g_visibleContacts;
}

int Input::ContactCount() { return static_cast<int>(contactsNow().size()); }

Contact Input::GetContact(int index) {
    const std::vector<Contact>& contacts = contactsNow();
    if (index < 0 || index >= static_cast<int>(contacts.size())) return Contact{};
    return contacts[static_cast<size_t>(index)];
}

bool Input::TryGetContact(int id, Contact& out) {
    for (const Contact& contact : contactsNow()) {
        if (contact.id != id) continue;
        out = contact;
        return true;
    }
    return false;
}

const std::vector<Contact>& Input::DeviceContacts() { return g_contacts; }

bool Input::ContactClaimed(int id) { return claimedContact(id); }

bool Input::PointerClaimed() { return g_pointerClaim >= 0; }

bool Input::PointerWithheld() { return g_pointerClaim >= 0 || g_pointerLeft; }

bool Input::HasVirtualInput(VirtualSource source) {
    const VirtualState& state = g_virtual[static_cast<int>(source)];
    return !state.actions.empty() || !state.axes.empty();
}

void Input::SetVirtualInput(const VirtualInput& input, VirtualSource source) {
    // Never under a tick's feet: the next one is handed it.
    if (g_inTick) {
        g_saidInTick[static_cast<int>(source)] = input;
        return;
    }
    undoFrameLatches();
    takeWord(input, source);
    settleWords();
    if (g_frameDiscarded) DiscardPendingTickInput();
}

void Input::ClaimContacts(const std::vector<int>& ids) {
    if (ids.empty() || g_inTick) return;
    undoFrameLatches();
    claimContacts(ids);
    settleWords();
    if (g_frameDiscarded) DiscardPendingTickInput();
}

const unsigned int* Input::TypedCharacters() { return g_current.textCharacters; }
int Input::TypedCharacterCount() { return g_current.textCharacterCount; }

void Input::SetTextCaptureActive(bool active) { g_textCaptureActive = active; }
bool Input::TextCaptureActive() { return g_textCaptureActive; }

void Input::SetNavigationCaptureActive(bool active) { g_navCaptureActive = active; }
void Input::SetNavigationStickCapture(bool active) { g_navStickCapture = active; }
bool Input::NavigationCaptureActive() { return g_navCaptureActive; }

bool Input::IsNavigationAction(const std::string& action) {
    return action == NavAction::Up || action == NavAction::Down || action == NavAction::Left || action == NavAction::Right || action == NavAction::Accept ||
           action == NavAction::Cancel;
}

void Input::EnsureNavigationBindings() {
    struct Default { const char* action; int key; int button; };
    static constexpr Default defaults[] = {{NavAction::Up, Key::Up, Pad::DpadUp},       {NavAction::Down, Key::Down, Pad::DpadDown},
                                           {NavAction::Left, Key::Left, Pad::DpadLeft}, {NavAction::Right, Key::Right, Pad::DpadRight},
                                           {NavAction::Accept, Key::Enter, Pad::A},     {NavAction::Cancel, Key::Escape, Pad::B}};
    for (const Default& d : defaults) {
        // An action the game already bound (S12's rebinding, or its own) keeps exactly what it was given.
        if (g_actions.find(d.action) != g_actions.end()) continue;
        BindActionKey(d.action, d.key);
        BindActionPadButton(d.action, d.button);
    }
}

void Input::SetToggleActions(const std::vector<std::string>& actions) {
    std::set<std::string> next;
    for (const std::string& name : actions) {
        if (validVirtualName(name) && !IsNavigationAction(name)) next.insert(name);
    }
    // An action that becomes a switch keeps the level it has, and whatever holds it now is not a new press. One that stops being one goes back to the joined level at
    // the next frame, with the edge that makes.
    // Last frame's joined level too, so that this frame's levels, worked out again after a source's word, turn nothing over.
    for (const std::string& name : next) {
        if (g_toggleActions.count(name) != 0) continue;
        if (const auto level = g_actionCurrent.find(name); level != g_actionCurrent.end()) g_rawCurrent[name] = level->second;
        if (const auto level = g_actionPrevious.find(name); level != g_actionPrevious.end()) g_rawPrevious[name] = level->second;
        if (const auto level = g_edgeFrom.find(name); level != g_edgeFrom.end()) g_rawFrom[name] = level->second;
    }
    for (const std::string& name : g_toggleActions) {
        if (next.count(name) != 0) continue;
        g_rawCurrent.erase(name);
        g_rawPrevious.erase(name);
        g_rawFrom.erase(name);
    }
    g_toggleActions = std::move(next);
}

std::vector<std::string> Input::ToggleActions() { return {g_toggleActions.begin(), g_toggleActions.end()}; }

void Input::ResetToggles() {
    for (const std::string& name : g_toggleActions) {
        if (const auto level = g_actionCurrent.find(name); level != g_actionCurrent.end()) level->second = false;
        if (const auto level = g_actionPrevious.find(name); level != g_actionPrevious.end()) level->second = false;
        if (const auto level = g_edgeFrom.find(name); level != g_edgeFrom.end()) level->second = false;
        if (const auto raw = g_rawCurrent.find(name); raw != g_rawCurrent.end()) g_rawPrevious[name] = g_rawFrom[name] = raw->second;
        g_pendingPress.erase(name);
        g_pendingRelease.erase(name);
    }
}

void Input::SetCursorMode(CursorMode mode) { g_requestedCursor = mode; }
CursorMode Input::RequestedCursorMode() { return g_requestedCursor; }

void Input::SuppressCursorCapture(bool suppressed) { g_cursorSuppressed = suppressed; }
bool Input::CursorCaptureSuppressed() { return g_cursorSuppressed; }

void Input::SetWindowFocused(bool focused) { g_windowFocused = focused; }
bool Input::WindowFocused() { return g_windowFocused; }

CursorMode Input::EffectiveCursorMode() {
    // Either veto wins, and neither forgets the request: un-suppressing or
    // coming back to the window restores exactly what the game last asked for.
    if (g_cursorSuppressed || !g_windowFocused) return CursorMode::Normal;
    return g_requestedCursor;
}

bool Input::CursorShapeIsEngineOwned() { return EffectiveCursorMode() != CursorMode::Normal; }

namespace {

// The list for a name, made (and the name recorded in binding order) the first time it is seen.
SourceList& listFor(std::unordered_map<std::string, SourceList>& table, std::vector<std::string>& names,
                    const std::string& name) {
    auto [it, inserted] = table.try_emplace(name);
    if (inserted) names.push_back(name);
    return it->second;
}

InputSource makeSource(InputSource::Kind kind, int a, int b, int pad, float value) {
    InputSource source;
    source.kind = kind;
    source.a = a;
    source.b = b;
    source.pad = pad;
    source.value = value;
    return source;
}

bool sameStickProcessing(const StickProcessing& a, const StickProcessing& b) {
    return a.shape == b.shape && a.deadzone == b.deadzone && a.saturation == b.saturation && a.exponent == b.exponent;
}

// A threshold a binding can use: 0 and NaN are the default, and past one is one (a trigger never reaches more).
float sanitisedThreshold(float threshold) {
    if (!(threshold == threshold) || threshold == 0.0f) return 0.5f;
    return std::clamp(threshold, -1.0f, 1.0f);
}

} // namespace

namespace {

// What every Bind* call comes to: the source added to the end of the name's list unless the list has it already (a call made
// twice is one source, which matters on an axis, where two copies of a key pair add up before the clamp), and remembered as
// the code's when it was really added.
void addCodeSource(bool forAxis, const std::string& name, const InputSource& source) {
    auto& table = forAxis ? g_axes : g_actions;
    auto& names = forAxis ? g_axisNames : g_actionNames;
    SourceList& list = listFor(table, names, name);
    if (std::find(list.begin(), list.end(), source) != list.end()) return;
    list.push_back(source);
    if (g_recordCodeBinds) g_codeBound.push_back(CodeBound{forAxis, name, source});
}

} // namespace

void Input::BindActionKey(const std::string& action, int key) {
    if (!InputMap::IsPlainName(action) || !keyInRange(key)) return;
    addCodeSource(false, action, makeSource(InputSource::Kind::Key, key, -1, Pad::kAnyPad, 1.0f));
}

void Input::BindActionMouseButton(const std::string& action, int button) {
    if (!InputMap::IsPlainName(action) || button < 0 || button >= MouseButton::Count) return;
    addCodeSource(false, action, makeSource(InputSource::Kind::MouseButton, button, -1, Pad::kAnyPad, 1.0f));
}

void Input::BindActionPadButton(const std::string& action, int button, int pad) {
    if (!InputMap::IsPlainName(action) || button < 0 || button >= Pad::ButtonCount || !slotInRange(pad)) return;
    addCodeSource(false, action, makeSource(InputSource::Kind::PadButton, button, -1, pad, 1.0f));
}

void Input::BindActionPadAxis(const std::string& action, int padAxis, float threshold, int pad) {
    if (!InputMap::IsPlainName(action) || padAxis < 0 || padAxis >= Pad::AxisCount || !slotInRange(pad)) return;
    addCodeSource(false, action, makeSource(InputSource::Kind::PadAxis, padAxis, -1, pad, sanitisedThreshold(threshold)));
}

void Input::BindAxisKeys(const std::string& axis, int positiveKey, int negativeKey) {
    if (!InputMap::IsPlainName(axis)) return;
    addCodeSource(true, axis, makeSource(InputSource::Kind::KeyPair, positiveKey, negativeKey, Pad::kAnyPad, 1.0f));
}

void Input::BindAxisPad(const std::string& axis, int padAxis, float scale, int pad) {
    if (!InputMap::IsPlainName(axis) || padAxis < 0 || padAxis >= Pad::AxisCount || !slotInRange(pad)) return;
    addCodeSource(true, axis, makeSource(InputSource::Kind::PadAxis, padAxis, -1, pad, scale));
}

void Input::BindAxisPadButtons(const std::string& axis, int positiveButton, int negativeButton, int pad) {
    if (!InputMap::IsPlainName(axis) || !slotInRange(pad)) return;
    addCodeSource(true, axis, makeSource(InputSource::Kind::PadButtonPair, positiveButton, negativeButton, pad, 1.0f));
}

void Input::SetStickProcessing(Stick stick, const StickProcessing& processing) {
    const int index = stick == Stick::Left ? 0 : 1;
    g_sticks[index] = sanitised(processing);
    if (g_recordCodeBinds) g_stickByCode[index] = true;
}

StickProcessing Input::GetStickProcessing(Stick stick) { return g_sticks[stick == Stick::Left ? 0 : 1]; }

namespace {

// Whether a source is one the live tables can hold and the file format can say: a source of the right kind for
// the list it is in, with every number in the range its reader guards. ApplyMap refuses the rest one by one (a
// hand-built map is not trusted any more than a parsed one) and CurrentMap leaves them out (a Bind* call made
// with an out-of-range key kept a source that reads nothing, which a file cannot say).
bool sourceIsBindable(const InputSource& source, bool forAxis) {
    if (!slotInRange(source.pad)) return false;
    const bool finite = std::isfinite(source.value);
    switch (source.kind) {
        case InputSource::Kind::Key: return !forAxis && keyInRange(source.a);
        case InputSource::Kind::MouseButton: return !forAxis && source.a >= 0 && source.a < MouseButton::Count;
        case InputSource::Kind::PadButton: return !forAxis && source.a >= 0 && source.a < Pad::ButtonCount;
        case InputSource::Kind::PadAxis:
            if (source.a < 0 || source.a >= Pad::AxisCount || !finite) return false;
            return forAxis ? std::fabs(source.value) <= 16.0f : (source.value != 0.0f && std::fabs(source.value) <= 1.0f);
        case InputSource::Kind::KeyPair:
            return forAxis && (source.a < 0 || keyInRange(source.a)) && (source.b < 0 || keyInRange(source.b)) &&
                   (source.a >= 0 || source.b >= 0);
        case InputSource::Kind::PadButtonPair:
            return forAxis && source.a < Pad::ButtonCount && source.b < Pad::ButtonCount && (source.a >= 0 || source.b >= 0);
    }
    return false;
}

// A list of names and their sources, taken from a map: the unbindable sources dropped, an action's PadAxis
// threshold brought to one the reader treats the same as the file says, a name that is empty skipped, and two
// entries of one name merged in file order.
void adoptBindings(const std::vector<InputBinding>& from, bool forAxis, std::unordered_map<std::string, SourceList>& table,
                   std::vector<std::string>& names) {
    for (const InputBinding& binding : from) {
        if (binding.name.empty() || !InputMap::IsPlainName(binding.name)) continue;
        SourceList& list = listFor(table, names, binding.name);
        for (InputSource source : binding.sources) {
            // The threshold of an action's pad axis reads as BindActionPadAxis reads it: nothing, 0 and NaN are 0.5.
            if (!forAxis && source.kind == InputSource::Kind::PadAxis) source.value = sanitisedThreshold(source.value);
            if (!sourceIsBindable(source, forAxis)) continue;
            list.push_back(source);
        }
    }
}

// What the current bindings of one kind say, in binding order, as map entries.
std::vector<InputBinding> bindingsOf(const std::unordered_map<std::string, SourceList>& table,
                                     const std::vector<std::string>& names, bool forAxis) {
    std::vector<InputBinding> out;
    out.reserve(names.size());
    for (const std::string& name : names) {
        InputBinding binding;
        binding.name = name;
        const auto it = table.find(name);
        if (it != table.end()) {
            for (const InputSource& source : it->second) {
                if (sourceIsBindable(source, forAxis)) binding.sources.push_back(source);
            }
        }
        out.push_back(std::move(binding));
    }
    return out;
}

} // namespace

// --- Rebinding ------------------------------------------------------------------------------------------------------

namespace {


void readPressed(const RawInputState& state, const ListenFilter& filter, Pressed& out) {
    if (filter.keys && !g_textCaptureActive) {
        for (int key = 0; key <= Key::Last; ++key) out.keys[key] = state.keys[key];
    }
    if (filter.mouseButtons) {
        for (int button = 0; button < MouseButton::Count; ++button) out.mouse[button] = state.mouseButtons[button];
    }
    const int first = filter.pad == Pad::kAnyPad ? 0 : filter.pad;
    const int last = filter.pad == Pad::kAnyPad ? Pad::kMaxPads - 1 : filter.pad;
    for (int slot = first; slot <= last; ++slot) {
        const RawPadState& pad = state.pads[slot];
        if (!pad.connected) continue;
        if (filter.padButtons) {
            for (int button = 0; button < Pad::ButtonCount; ++button) out.padButtons[slot][button] = pad.buttons[button];
        }
        if (filter.padAxes) {
            for (int axis = 0; axis < Pad::AxisCount; ++axis) {
                const float value = processedPadAxis(pad, axis);
                if (std::fabs(value) >= kListenThreshold) {
                    out.padAxes[slot][axis] = true;
                    out.axisSign[slot][axis] = value < 0.0f ? -1.0f : 1.0f;
                }
            }
        }
    }
}

} // namespace

void Input::BeginListening(const ListenFilter& filter) {
    g_listen = ListenState{};
    g_listen.armed = true;
    g_listen.filter = filter;
    if (!(filter.pad == Pad::kAnyPad || (filter.pad >= 0 && filter.pad < Pad::kMaxPads))) {
        // A slot that does not exist hears nothing, rather than every pad.
        g_listen.filter.padButtons = false;
        g_listen.filter.padAxes = false;
        g_listen.filter.pad = Pad::kAnyPad;
    }
    readPressed(g_current, g_listen.filter, g_listen.held);
}

void Input::CancelListening() { g_listen = ListenState{}; }

bool Input::Listening() { return g_listen.armed; }

bool Input::PollListened(InputSource& out) {
    if (!g_listen.armed || g_replayingTick) return false;

    Pressed now;
    readPressed(g_current, g_listen.filter, now);

    // What was held at arming counts again once it has been let go.
    for (int key = 0; key <= Key::Last; ++key) g_listen.held.keys[key] = g_listen.held.keys[key] && now.keys[key];
    for (int button = 0; button < MouseButton::Count; ++button) g_listen.held.mouse[button] = g_listen.held.mouse[button] && now.mouse[button];
    for (int slot = 0; slot < Pad::kMaxPads; ++slot) {
        for (int button = 0; button < Pad::ButtonCount; ++button) {
            g_listen.held.padButtons[slot][button] = g_listen.held.padButtons[slot][button] && now.padButtons[slot][button];
        }
        for (int axis = 0; axis < Pad::AxisCount; ++axis) {
            g_listen.held.padAxes[slot][axis] = g_listen.held.padAxes[slot][axis] && now.padAxes[slot][axis];
        }
    }

    if (g_listen.filter.keys && now.keys[Key::Escape] && !g_listen.held.keys[Key::Escape]) {
        g_listen = ListenState{};
        return false;
    }

    const int pad = g_listen.filter.pad;
    InputSource found;
    bool have = false;
    for (int key = 0; key <= Key::Last && !have; ++key) {
        if (now.keys[key] && !g_listen.held.keys[key]) {
            found = makeSource(InputSource::Kind::Key, key, -1, Pad::kAnyPad, 1.0f);
            have = true;
        }
    }
    for (int button = 0; button < MouseButton::Count && !have; ++button) {
        if (now.mouse[button] && !g_listen.held.mouse[button]) {
            found = makeSource(InputSource::Kind::MouseButton, button, -1, Pad::kAnyPad, 1.0f);
            have = true;
        }
    }
    for (int slot = 0; slot < Pad::kMaxPads && !have; ++slot) {
        for (int button = 0; button < Pad::ButtonCount && !have; ++button) {
            if (now.padButtons[slot][button] && !g_listen.held.padButtons[slot][button]) {
                found = makeSource(InputSource::Kind::PadButton, button, -1, pad, 1.0f);
                have = true;
            }
        }
    }
    for (int slot = 0; slot < Pad::kMaxPads && !have; ++slot) {
        for (int axis = 0; axis < Pad::AxisCount && !have; ++axis) {
            if (now.padAxes[slot][axis] && !g_listen.held.padAxes[slot][axis]) {
                found = makeSource(InputSource::Kind::PadAxis, axis, -1, pad, now.axisSign[slot][axis] * kListenThreshold);
                have = true;
            }
        }
    }
    if (!have) return false;
    out = found;
    g_listen = ListenState{};
    return true;
}

std::vector<std::string> Input::Conflicts(const InputSource& source, const std::string& exceptName) {
    return CurrentMap().Conflicts(source, exceptName);
}

bool Input::ApplyMap(const InputMap& map) {
    // A replay is feeding the actions from a recording: swapping the tables under it would answer the rest of
    // the run from controls the recording was not made with. Nothing is changed.
    if (g_replayingTick) return false;

    std::unordered_map<std::string, SourceList> actions;
    std::unordered_map<std::string, SourceList> axes;
    std::vector<std::string> actionNames;
    std::vector<std::string> axisNames;
    adoptBindings(map.actions, false, actions, actionNames);
    adoptBindings(map.axes, true, axes, axisNames);

    g_actions = std::move(actions);
    g_axes = std::move(axes);
    g_actionNames = std::move(actionNames);
    g_axisNames = std::move(axisNames);
    for (int i = 0; i < 2; ++i) {
        const StickProcessing next = sanitised(map.sticks[i]);
        // A stick the code set stays the code's while the map hands the same value back (a controls screen reads the live map,
        // changes one binding and applies it whole): only a different value is somebody else's choice.
        if (!sameStickProcessing(g_sticks[i], next)) g_stickByCode[i] = false;
        g_sticks[i] = next;
    }
    // What the code added stays the code's only where the new tables still hold it.
    std::erase_if(g_codeBound, [](const CodeBound& bound) {
        const auto& table = bound.forAxis ? g_axes : g_actions;
        const auto it = table.find(bound.name);
        return it == table.end() || std::find(it->second.begin(), it->second.end(), bound.source) == it->second.end();
    });

    // An action that is no longer there has no state: its held flag, its edges and its latches go, so a name that
    // comes back later does not report a press from before.
    // A name the source holds is kept: it is not the tables' to forget.
    const auto held = [](const std::string& name) {
        return std::find(g_virtualActionNames.begin(), g_virtualActionNames.end(), name) != g_virtualActionNames.end();
    };
    const auto gone = [&](const auto& entry) { return g_actions.find(entry.first) == g_actions.end() && !held(entry.first); };
    std::erase_if(g_actionCurrent, gone);
    std::erase_if(g_actionPrevious, gone);
    std::erase_if(g_rawCurrent, gone);
    std::erase_if(g_rawPrevious, gone);
    std::erase_if(g_edgeFrom, gone);
    std::erase_if(g_rawFrom, gone);
    std::erase_if(g_deviceCurrent, [](const auto& entry) { return g_actions.find(entry.first) == g_actions.end(); });
    const auto goneName = [&](const std::string& name) { return g_actions.find(name) == g_actions.end() && !held(name); };
    std::erase_if(g_pendingPress, goneName);
    std::erase_if(g_pendingRelease, goneName);
    std::erase_if(g_tickPress, goneName);
    std::erase_if(g_tickRelease, goneName);
    return true;
}

InputMap Input::CurrentMap() {
    InputMap map;
    map.actions = bindingsOf(g_actions, g_actionNames, false);
    map.axes = bindingsOf(g_axes, g_axisNames, true);
    map.sticks[0] = g_sticks[0];
    map.sticks[1] = g_sticks[1];
    return map;
}

InputMap Input::CodeBoundMap() {
    InputMap map;
    const auto collect = [](bool forAxis, const std::vector<std::string>& names, std::vector<InputBinding>& out) {
        for (const std::string& name : names) {
            InputBinding binding;
            binding.name = name;
            for (const CodeBound& bound : g_codeBound) {
                if (bound.forAxis == forAxis && bound.name == name) binding.sources.push_back(bound.source);
            }
            if (!binding.sources.empty()) out.push_back(std::move(binding));
        }
    };
    collect(false, g_actionNames, map.actions);
    collect(true, g_axisNames, map.axes);
    return map;
}

bool Input::StickSetByCode(Stick stick) { return g_stickByCode[stick == Stick::Left ? 0 : 1]; }

bool Input::ApplyMapKeepingBinds(const InputMap& map) {
    if (g_replayingTick) return false;
    const std::vector<CodeBound> code = g_codeBound;
    StickProcessing sticks[2] = {g_sticks[0], g_sticks[1]};
    const bool byCode[2] = {g_stickByCode[0], g_stickByCode[1]};
    if (!ApplyMap(map)) return false;
    for (const CodeBound& bound : code) {
        auto& table = bound.forAxis ? g_axes : g_actions;
        auto& names = bound.forAxis ? g_axisNames : g_actionNames;
        SourceList& list = listFor(table, names, bound.name);
        if (std::find(list.begin(), list.end(), bound.source) == list.end()) list.push_back(bound.source);
        // Remembered once: ApplyMap kept the entries whose source the new map holds itself (a source the player took off, which the code then
        // bound again, is in the authored map a reset applies), and listing those again would grow the registry at every reset.
        const bool known = std::any_of(g_codeBound.begin(), g_codeBound.end(), [&](const CodeBound& entry) {
            return entry.forAxis == bound.forAxis && entry.name == bound.name && entry.source == bound.source;
        });
        if (!known) g_codeBound.push_back(bound);
    }
    for (int i = 0; i < 2; ++i) {
        if (!byCode[i]) continue;
        g_sticks[i] = sticks[i];
        g_stickByCode[i] = true;
    }
    return true;
}

void Input::LoadDefaultBindings() {
    ClearBindings();
    // The defaults are the engine's, not a game's code: nothing below is remembered as the code's.
    struct Unrecorded {
        Unrecorded() { g_recordCodeBinds = false; }
        ~Unrecorded() { g_recordCodeBinds = true; }
    } unrecorded;

    // Movement: WASD and arrows, plus the left stick. Y is inverted on the pad
    // because GLFW reports stick up as negative.
    BindAxisKeys("MoveX", Key::D, Key::A);
    BindAxisKeys("MoveY", Key::W, Key::S);
    BindAxisPad("MoveX", Pad::LeftX, 1.0f);
    BindAxisPad("MoveY", Pad::LeftY, -1.0f);

    BindAxisKeys("LookX", Key::Right, Key::Left);
    BindAxisKeys("LookY", Key::Up, Key::Down);
    BindAxisPad("LookX", Pad::RightX, 1.0f);
    BindAxisPad("LookY", Pad::RightY, -1.0f);

    BindActionKey("Jump", Key::Space);
    BindActionPadButton("Jump", Pad::A);

    BindActionMouseButton("Fire", MouseButton::Left);
    BindActionPadButton("Fire", Pad::RightBumper);

    BindActionMouseButton("AltFire", MouseButton::Right);
    BindActionPadButton("AltFire", Pad::LeftBumper);

    BindActionKey("Sprint", Key::LeftShift);
    BindActionPadButton("Sprint", Pad::LeftThumb);

    BindActionKey("Interact", Key::E);
    BindActionPadButton("Interact", Pad::X);

    BindActionKey("Crouch", Key::LeftControl);
    BindActionPadButton("Crouch", Pad::B);

    BindActionKey("Pause", Key::Escape);
    BindActionPadButton("Pause", Pad::Start);
}

void Input::IgnoreLiveDevices(bool ignore) { g_liveDevicesIgnored = ignore; }
bool Input::LiveDevicesIgnored() { return g_liveDevicesIgnored; }
glm::vec2 Input::PointerAway() { return glm::vec2(-1.0f, -1.0f); }

void Input::Update(const RawInputState& devices) {
    const RawInputState& state = g_liveDevicesIgnored ? awayFromTheDevices() : devices;

    g_previous = g_current;
    g_current = state;

    // The first frame has no previous state, so treat it as identical: without
    // this every key already held when the window opens reports as pressed on
    // frame one.
    if (!g_hasPrevious) {
        g_previous = state;
        g_hasPrevious = true;
    }

    // Locking or releasing the pointer teleports it, and a teleport differenced
    // against last frame is a delta of several hundred pixels: the frame a
    // mouse-look game captures the mouse, the camera snaps to face somewhere
    // else entirely. Corrected by moving the BASELINE rather than by zeroing
    // the result, so the delta below stays one subtraction with no second path
    // that could disagree with it.
    //
    // Deliberately not `g_hasPrevious = false`, which would do this and also
    // swallow every key edge for a frame - and the frame a game locks the
    // pointer is usually the frame someone pressed something to make it happen.
    if (const CursorMode effective = EffectiveCursorMode(); effective != g_cursorAtLastUpdate) {
        g_previous.mousePosition = g_current.mousePosition;
        g_cursorAtLastUpdate = effective;
    }

    g_mouseDelta = g_current.mousePosition - g_previous.mousePosition;

    rebuildContacts();
    pruneClaims();
    if (g_pointerLeft && (g_current.mouseButtons[MouseButton::Left] || g_current.mousePosition != g_pointerLeftAt)) g_pointerLeft = false;
    takeSaidInTick();
    rebuildVisibleContacts();
    maskClaimedPointer();

    g_actionPrevious = g_actionCurrent;
    g_rawPrevious = g_rawCurrent;
    evaluateDevices();
    for (const auto& [name, down] : g_deviceCurrent) {
        // An action observed for the very first time - the first frame of the
        // program, or the frame after it was bound - has no previous value to
        // compare against. Seeding it with the current one means an edge always
        // requires a transition that was actually observed, rather than every
        // key already held at startup firing its action on frame one. A switch starts off, and its key, if held, is not a press.
        const bool isSwitch = g_toggleActions.count(name) != 0;
        g_actionPrevious.try_emplace(name, !isSwitch && down);
        if (isSwitch) g_rawPrevious.try_emplace(name, down);
    }

    // A new frame: its edges and switches are measured from the last one's, and no tick has run on it.
    g_edgeFrom = g_actionPrevious;
    g_rawFrom = g_rawPrevious;
    g_inTick = false;
    g_frameDiscarded = false;

    // Latch this frame's edges for whichever tick asks next, with what the source that is not a device still holds.
    joinAndLatch();

    // And the wheel, summed rather than assigned for the same reason: the
    // notches of every frame since the last tick belong to the next one.
    g_pendingScroll += state.scroll;

    // The pointer's movement the same way, taken from the delta computed above: after the
    // cursor-mode rebase, so the teleport of capturing or releasing the pointer is not
    // latched as a look, and zero under a hidden run, which reads no live devices.
    g_pendingMouseDeltaBeforeFrame = g_pendingMouseDelta;
    g_pendingMouseDelta += g_mouseDelta;

    // Nothing special happens when the keyboard changes hands, and that is the
    // decision rather than the omission.
    //
    // The first draft suppressed the edges either side of it, reasoning that a
    // release nobody performed is not a release. But the LEVEL changes - every
    // key-driven action reads false the moment the veto goes up - and an edge
    // that does not fire when the level changes is worse than one that fires
    // without a finger behind it: a game tracking movement by edges would still
    // believe the player was walking, and the run animation would stay stuck
    // mid-stride for as long as the name took to type. The edge and the level
    // agreeing is the property worth keeping.
}

bool Input::IsDown(const std::string& action) {
    if (g_replayingTick) {
        return g_replayDown.find(action) != g_replayDown.end();
    }
    const auto it = g_actionCurrent.find(action);
    return it != g_actionCurrent.end() && it->second;
}

void Input::BeginTickInput() {
    // What the tick before this one said is heard by this one.
    if (takeSaidInTick()) settleWords();

    // Hand the pending edges to this tick and take them off the queue. The
    // next tick in the same frame therefore sees an empty set, which is what
    // stops one keystroke firing three times when the frame is running late.
    g_tickPress = std::move(g_pendingPress);
    g_tickRelease = std::move(g_pendingRelease);
    g_pendingPress.clear();
    g_pendingRelease.clear();
    g_tickScroll = g_pendingScroll;
    g_pendingScroll = 0.0f;
    g_tickMouseDelta = g_pendingMouseDelta;
    g_pendingMouseDelta = glm::vec2(0.0f);
    g_pendingMouseDeltaBeforeFrame = glm::vec2(0.0f);
    g_framePress.clear();
    g_frameRelease.clear();
    // The tick has these levels now: a later change in this frame is measured from them.
    g_edgeFrom = g_actionCurrent;
    g_rawFrom = g_rawCurrent;
    g_inTick = true;
}

void Input::DiscardPendingTickInput() {
    // The pending sets only, NOT g_tickPress and g_tickRelease. Those belong to
    // a tick that has already begun and may still be reading them; the pending
    // ones are edges waiting for a tick that is not coming.
    // A switch turned in a frame nothing will consume is turned back: a press in a pause menu or the editor changes nothing (HU10).
    for (const std::string& name : g_toggleActions) {
        const auto level = g_actionCurrent.find(name);
        const auto from = g_edgeFrom.find(name);
        if (level != g_actionCurrent.end()) level->second = from != g_edgeFrom.end() && from->second;
    }
    g_frameDiscarded = true;
    g_pendingPress.clear();
    g_pendingRelease.clear();
    g_pendingScroll = 0.0f;
    g_pendingMouseDelta = glm::vec2(0.0f);
    g_pendingMouseDeltaBeforeFrame = glm::vec2(0.0f);
    g_framePress.clear();
    g_frameRelease.clear();
}

bool Input::TickWasPressed(const std::string& action) {
    if (g_replayingTick) {
        return g_replayPress.find(action) != g_replayPress.end();
    }
    return g_tickPress.find(action) != g_tickPress.end();
}

bool Input::TickWasReleased(const std::string& action) {
    if (g_replayingTick) {
        return g_replayRelease.find(action) != g_replayRelease.end();
    }
    return g_tickRelease.find(action) != g_tickRelease.end();
}

float Input::TickScroll() { return g_replayingTick ? g_replayScroll : g_tickScroll; }

glm::vec2 Input::TickMouseDelta() { return g_replayingTick ? g_replayMouseDelta : g_tickMouseDelta; }

namespace {

// A switch on a discarded frame does not move, so its frame edges answer for what the player did with the key: a pause menu that reads it still sees the press.
bool rawEdge(const std::string& action, bool down) {
    const auto current = g_rawCurrent.find(action);
    const auto previous = g_rawPrevious.find(action);
    const bool now = current != g_rawCurrent.end() && current->second;
    const bool before = previous != g_rawPrevious.end() && previous->second;
    return now != before && now == down;
}

} // namespace

bool Input::WasPressed(const std::string& action) {
    if (g_frameDiscarded && g_toggleActions.count(action) != 0) return rawEdge(action, true);
    const auto current = g_actionCurrent.find(action);
    if (current == g_actionCurrent.end() || !current->second) return false;
    const auto previous = g_actionPrevious.find(action);
    return previous == g_actionPrevious.end() || !previous->second;
}

bool Input::WasReleased(const std::string& action) {
    if (g_frameDiscarded && g_toggleActions.count(action) != 0) return rawEdge(action, false);
    const auto current = g_actionCurrent.find(action);
    if (current != g_actionCurrent.end() && current->second) return false;
    const auto previous = g_actionPrevious.find(action);
    return previous != g_actionPrevious.end() && previous->second;
}

float Input::GetAxis(const std::string& axis) {
    if (g_replayingTick) {
        // An axis the recording does not name reads zero, exactly as an unbound
        // one does live. A recording carries every bound axis including the
        // ones sitting at rest, so a name missing from it is a name that did
        // not exist when the file was written.
        const auto replayed = g_replayAxes.find(axis);
        return replayed != g_replayAxes.end() ? replayed->second : 0.0f;
    }

    // Whatever a source holds beside the bindings is the answer where it is pushed further (HU14); the game's wins a tie with the widgets'.
    float held = 0.0f;
    for (const VirtualState& source : g_virtual) {
        if (const auto v = source.axes.find(axis); v != source.axes.end() && std::fabs(v->second) > std::fabs(held)) held = v->second;
    }

    const auto it = g_axes.find(axis);
    if (it == g_axes.end()) return held;

    // DIGITAL: every key pair and d-pad pair adds +1 for its positive input and -1 for its negative one,
    // from +0.0f, and the sum is clamped. Gated for the same reason the action bindings are: while a name
    // is being typed, A and D are letters (the d-pad is not a key, and is not gated).
    float digital = 0.0f;
    // ANALOG: the processed value times the scale of every pad axis source, on its slot or on each
    // connected slot. The winner starts at +0.0f and is replaced only by a STRICTLY larger magnitude, so
    // the earliest source and the lowest slot win a tie and a -0.0f (a resting stick at scale -1) never
    // takes the baseline's place.
    float analog = 0.0f;
    for (const InputSource& source : it->second) {
        switch (source.kind) {
            case InputSource::Kind::KeyPair:
                if (!g_textCaptureActive && !g_navCaptureActive) {   // focus navigation holds the arrow keys that move it (S14)
                    if (keyInRange(source.a) && g_current.keys[source.a]) digital += 1.0f;
                    if (keyInRange(source.b) && g_current.keys[source.b]) digital -= 1.0f;
                }
                break;
            case InputSource::Kind::PadButtonPair:
                if (g_navCaptureActive) break;   // the D-pad that moves focus does not also steer (S14)
                forEachPad(g_current, source.pad, [&](const RawPadState& pad) {
                    if (source.a >= 0 && source.a < Pad::ButtonCount && pad.buttons[source.a]) digital += 1.0f;
                    if (source.b >= 0 && source.b < Pad::ButtonCount && pad.buttons[source.b]) digital -= 1.0f;
                });
                break;
            case InputSource::Kind::PadAxis:
                if (g_navStickCapture && (source.a == Pad::LeftX || source.a == Pad::LeftY)) break;   // the stick that moves focus does not also steer
                forEachPad(g_current, source.pad, [&](const RawPadState& pad) {
                    if (source.a < 0 || source.a >= Pad::AxisCount) return;
                    const float value = processedPadAxis(pad, source.a) * source.value;
                    if (std::fabs(value) > std::fabs(analog)) analog = value;
                });
                break;
            case InputSource::Kind::Key:
            case InputSource::Kind::MouseButton:
            case InputSource::Kind::PadButton:
                break;   // an action's, not an axis's
        }
    }
    digital = std::clamp(digital, -1.0f, 1.0f);

    // Whichever is being pushed harder wins, rather than summing: holding a key
    // while a stick is half deflected should not produce 1.5.
    const float result = std::clamp(std::fabs(analog) > std::fabs(digital) ? analog : digital, -1.0f, 1.0f);
    return std::fabs(held) > std::fabs(result) ? held : result;
}

glm::vec2 Input::GetVector(const std::string& xAxis, const std::string& yAxis) {
    glm::vec2 vector(GetAxis(xAxis), GetAxis(yAxis));
    const float length = std::sqrt(vector.x * vector.x + vector.y * vector.y);
    if (length > 1.0f) {
        vector = vector / length;
        // Dividing by the length can leave it one ulp over; one more step makes the bound exact.
        if (std::sqrt(vector.x * vector.x + vector.y * vector.y) > 1.0f) vector = vector * 0.99999994f;
    }
    return vector;
}

// Replayed like the contacts and for the same reason: a game that asks where
// the pointer is during a tick has to be told where it was, not where whoever
// is watching the replay happens to be holding their mouse.
glm::vec2 Input::MousePosition() {
    if (g_replayingTick) return g_replayMousePosition;
    // A live tick, and so the recording made of it, has no pointer where a widget's finger is (HU14): a camera does not scroll to a thumb at the view's edge.
    if (g_inTick && PointerWithheld()) return PointerAway();
    return g_current.mousePosition;
}

// The one query whose replayed answer differs from its live one for a reason
// that is not about recording at all: a delta is a per-FRAME difference, and a
// tick is not a frame. See TickInput's comment - this is the value the tick was
// handed, not one recomputed from positions that no longer exist.
glm::vec2 Input::MouseDelta() { return g_replayingTick ? g_replayMouseDelta : g_mouseDelta; }
float Input::Scroll() { return g_current.scroll; }

uint32_t Input::PadMask() {
    if (g_replayingTick) return g_replayPadMask;
    uint32_t mask = 0;
    for (int slot = 0; slot < Pad::kMaxPads; ++slot) {
        if (g_current.pads[slot].connected) mask |= 1u << slot;
    }
    return mask;
}

bool Input::PadConnected(int slot) {
    return slot >= 0 && slot < Pad::kMaxPads && (PadMask() & (1u << slot)) != 0;
}

bool Input::IsGamepadConnected() { return PadMask() != 0; }

const RawPadState& Input::PadDevice(int slot) {
    static const RawPadState none{};
    return slot >= 0 && slot < Pad::kMaxPads ? g_current.pads[slot] : none;
}

float Input::PadAxisValue(int slot, int padAxis) {
    if (slot < 0 || slot >= Pad::kMaxPads || padAxis < 0 || padAxis >= Pad::AxisCount) return 0.0f;
    const RawPadState& pad = g_current.pads[slot];
    return pad.connected ? processedPadAxis(pad, padAxis) : 0.0f;
}

bool Input::IsKeyDown(int key) {
    return keyInRange(key) && g_current.keys[key];
}

bool Input::WasKeyPressed(int key) {
    if (!keyInRange(key)) return false;
    return g_current.keys[key] && !g_previous.keys[key];
}

bool Input::IsMouseButtonDown(int button) {
    return button >= 0 && button < MouseButton::Count && g_current.mouseButtons[button];
}

// --- One tick's input, as a value -----------------------------------------

bool Input::TickInput::operator==(const TickInput& other) const {
    // Member-wise, and the vectors compare in ORDER. Both sides are built by
    // CaptureTickInput or read back from a file that CaptureTickInput's output
    // produced, and both walk g_actionNames, so the order is the binding order
    // in each case. This is an equality for "is this the same tick as the last
    // one", which is what the delta encoding asks; it is not a set comparison
    // and would be wrong as one.
    return down == other.down && pressed == other.pressed && released == other.released &&
           axes == other.axes && mouseDelta == other.mouseDelta &&
           mousePosition == other.mousePosition && contacts == other.contacts &&
           clicked == other.clicked && hasViewport == other.hasViewport &&
           viewportMin == other.viewportMin && viewportSize == other.viewportSize &&
           pointerOverGame == other.pointerOverGame && scroll == other.scroll && padMask == other.padMask && uiValues == other.uiValues;
}

Input::TickInput Input::CaptureTickInput() {
    TickInput captured;

    // Every bound action, not only the ones doing something. An action that is
    // absent and an action that is present-and-false have to mean the same
    // thing on the way back in, and the cheapest way to guarantee that is for
    // the writer never to produce the ambiguous case: `down` lists what is
    // held, and anything bound and not listed is up.
    const auto take = [&](const std::string& action) {
        if (IsDown(action)) captured.down.push_back(action);
        if (TickWasPressed(action)) captured.pressed.push_back(action);
        if (TickWasReleased(action)) captured.released.push_back(action);
    };
    for (const std::string& action : g_actionNames) take(action);
    // And the names only the source writes, after the bound ones.
    for (const std::string& action : g_virtualActionNames) {
        if (std::find(g_actionNames.begin(), g_actionNames.end(), action) == g_actionNames.end()) take(action);
    }

    // Axes carry a value rather than a flag, so every one of them is written
    // whatever it reads. A missing axis is zero on the way back in - see
    // GetAxis - which makes an axis at rest and an axis nobody bound the same
    // number, and they are.
    captured.axes.reserve(g_axisNames.size());
    for (const std::string& axis : g_axisNames) {
        captured.axes.emplace_back(axis, GetAxis(axis));
    }
    for (const std::string& axis : g_virtualAxisNames) {
        if (std::find(g_axisNames.begin(), g_axisNames.end(), axis) == g_axisNames.end()) captured.axes.emplace_back(axis, GetAxis(axis));
    }

    // The tick's own movement, not the frame's: a frame that ran three ticks would
    // otherwise store its one movement three times, and a frame that ran none would
    // store it nowhere.
    captured.mouseDelta = TickMouseDelta();
    captured.mousePosition = MousePosition();
    captured.scroll = TickScroll();

    // The pointer's contacts, which is what a game that reads taps and drags
    // is actually handed. Without these a recording of a session played with
    // the mouse reproduces the KEYS and none of the pointing, and the replay
    // diverges the moment anything is clicked.
    captured.contacts = g_visibleContacts;

    // Which pads were there, so a game that asks inside the tick is handed the same answer on replay.
    captured.padMask = PadMask();
    return captured;
}

void Input::BeginReplayedTick(const TickInput& input) {
    g_replayDown.clear();
    g_replayPress.clear();
    g_replayRelease.clear();
    g_replayAxes.clear();

    g_replayDown.insert(input.down.begin(), input.down.end());
    g_replayPress.insert(input.pressed.begin(), input.pressed.end());
    g_replayRelease.insert(input.released.begin(), input.released.end());
    for (const auto& [name, value] : input.axes) g_replayAxes[name] = value;
    g_replayMouseDelta = input.mouseDelta;
    g_replayMousePosition = input.mousePosition;
    g_replayScroll = input.scroll;
    g_replayContacts = input.contacts;
    g_replayPadMask = input.padMask & ((1u << Pad::kMaxPads) - 1u);

    // Raised last, so a query that somehow ran during the copy above would read
    // the live devices rather than a half-filled recording.
    g_replayingTick = true;
}

void Input::EndReplayedTick() {
    // Lowered first, for the mirror of the reason it is raised last.
    g_replayingTick = false;
    g_inTick = false;   // the tick is over, replayed or not: what a source says now takes effect at once

    // Cleared rather than left standing. A tick that ends and leaves its input
    // in place costs nothing while the flag is down, and costs an entire
    // afternoon on the day something reads it with the flag accidentally up.
    g_replayDown.clear();
    g_replayPress.clear();
    g_replayRelease.clear();
    g_replayAxes.clear();
    g_replayMouseDelta = glm::vec2(0.0f);
    g_replayMousePosition = glm::vec2(0.0f);
    g_replayScroll = 0.0f;
    g_replayContacts.clear();
    g_replayPadMask = 0;
}

bool Input::ReplayingTick() { return g_replayingTick; }

// Rumble (S12). Outputs: the functions return nothing, and what a request does is decided here, from the frame's snapshot,
// where a tick cannot see it. A replayed tick is dropped (a replay is not a player's hand) and so is a hidden run (the
// pad the OS lists is not this run's player's); an empty slot and a pad with no motor are dropped at once and not held
// for whatever is plugged in next.
void Input::Rumble(int slot, float low, float high, float seconds) {
    if (g_replayingTick || g_liveDevicesIgnored) return;
    if (!PadCanRumble(slot)) return;
    g_rumble.Request(slot, low, high, seconds);
}

void Input::StopRumble(int slot) { g_rumble.Stop(slot); }

void Input::Vibrate(float seconds, float strength) {
    if (g_replayingTick || g_liveDevicesIgnored) return;
    g_rumble.RequestVibrate(seconds, strength);
}

bool Input::PadCanRumble(int slot) {
    if (g_liveDevicesIgnored || slot < 0 || slot >= Pad::kMaxPads) return false;
    const RawPadState& pad = g_current.pads[slot];
    return pad.connected && pad.canRumble;
}

uint32_t Input::AdvanceRumble(double nowSeconds, RumbleCommand (&out)[Pad::kMaxPads]) {
    uint32_t allowed = 0;
    for (int slot = 0; slot < Pad::kMaxPads; ++slot) {
        if (PadCanRumble(slot)) allowed |= 1u << slot;
    }
    return g_rumble.Advance(nowSeconds, g_windowFocused, allowed, out);
}

bool Input::TakeVibrate(float& seconds, float& strength) { return g_rumble.TakeVibrate(seconds, strength); }

void Input::PumpRumble(double nowSeconds, const RumbleSink& sink) {
    RumbleCommand commands[Pad::kMaxPads];
    const uint32_t changed = AdvanceRumble(nowSeconds, commands);
    for (int slot = 0; slot < Pad::kMaxPads; ++slot) {
        if ((changed & (1u << slot)) == 0 || !sink.setMotors) continue;
        // A device that did not take it is asked again at the next pump (a few times: PadRumble::Refused).
        if (!sink.setMotors(slot, commands[slot].low, commands[slot].high)) g_rumble.Refused(slot);
    }

    // Always drained, so a request made while the window was away is dropped and not remembered until it came back.
    float seconds = 0.0f;
    float strength = 0.0f;
    if (TakeVibrate(seconds, strength) && g_windowFocused && sink.vibrate) sink.vibrate(seconds, strength);
}

const std::vector<std::string>& Input::ActionNames() { return g_actionNames; }
const std::vector<std::string>& Input::AxisNames() { return g_axisNames; }

} // namespace Supersonic
