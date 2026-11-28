/*
 * Example hot-reloadable script plugin.
 *
 * Build it, run the engine, then edit the numbers below and build the plugin
 * target again while the engine is still running - HotReloadEngine notices the
 * new binary and swaps it in without a restart. Assign a script by name in the
 * Inspector's Script Component section.
 *
 * Only the flat C ABI in core/ScriptPluginApi.h crosses the boundary. Do not
 * hold engine pointers or allocate anything the engine will free: this module
 * gets unloaded underneath its own function pointers on every reload.
 *
 * Writing a plugin against ABI 14:
 *  - Export the version and the minor with SUPERSONIC_SCRIPT_PLUGIN_EXPORTS, below, and not by
 *    hand: it reports the header this file was compiled against, so the number cannot be wrong.
 *    A plugin with no minor export is refused.
 *  - An entity is a SupersonicEntity, 64 bits, and opaque: compare it, hold it for the tick or
 *    the scene, never do arithmetic on it. 0 is none. It was an unsigned int until 14, and
 *    nothing about a narrowing to one is an error to the compiler by default, which is why this
 *    target builds with -Wconversion (see plugins/CMakeLists.txt) and why you should too.
 *  - Mouse movement is per TICK now: read it, apply it, do not scale it by deltaTime.
 */

#include "core/ScriptPluginApi.h"

#include <cstdint>
#include <cstdio>
#include <type_traits>
#include <unordered_map>

#include <cmath>

namespace {

constexpr float kTau = 6.28318530718f;
constexpr float kDegreesToRadians = 0.01745329252f;

// A figure-eight orbit in the XZ plane.
void orbitScript(SupersonicScriptContext* ctx) {
    const float t = ctx->elapsed * 0.9f;
    const float radius = 2.0f;
    ctx->position[0] = std::sin(t) * radius;
    ctx->position[2] = std::sin(t * 2.0f) * radius * 0.5f;
    ctx->rotation[1] = -t;
}

// Bobs up and down with a per-entity phase offset, so several entities using
// this script do not move in lockstep.
void bobScript(SupersonicScriptContext* ctx) {
    // entityId is a token (the entity's stable id with the scene's generation above it), so its
    // low bits still differ from one entity to the next. Before 14 this took the EnTT handle's
    // index, which starts at 0; ids start at 1, so every entity's phase moved by one step.
    const float phase = static_cast<float>(static_cast<unsigned int>(ctx->entityId % 16u)) / 16.0f * kTau;
    ctx->position[1] += std::cos(ctx->elapsed * 2.2f + phase) * 1.2f * ctx->deltaTime;
}

// Tumbles on all three axes at mutually irrational-ish rates.
void tumbleScript(SupersonicScriptContext* ctx) {
    ctx->rotation[0] += 1.10f * ctx->deltaTime;
    ctx->rotation[1] += 0.70f * ctx->deltaTime;
    ctx->rotation[2] += 0.31f * ctx->deltaTime;
}

// Breathes between two sizes; edit the constants and rebuild to see the reload.
void breatheScript(SupersonicScriptContext* ctx) {
    const float s = 1.0f + 0.30f * std::sin(ctx->elapsed * 1.7f);
    ctx->scale[0] = s;
    ctx->scale[1] = s;
    ctx->scale[2] = s;
}


// Drives the entity from the player's input: WASD or the left stick to move,
// Space or gamepad A to hop, Shift to sprint.
//
// This is the script that proves gameplay can read input at all - before the
// input layer existed there was no way to write it without reaching past the
// engine into GLFW, and a hot-reloaded plugin certainly could not.
void playerScript(SupersonicScriptContext* ctx) {
    if (!ctx->input) return;

    const float speed = ctx->input->isDown(ctx->input->opaque, "Sprint") ? 9.0f : 3.5f;

    // The axes read the same whether the player is on a keyboard or a pad; the
    // script never finds out which.
    const float moveX = ctx->input->axis(ctx->input->opaque, "MoveX");
    const float moveY = ctx->input->axis(ctx->input->opaque, "MoveY");

    ctx->position[0] += moveX * speed * ctx->deltaTime;
    ctx->position[2] -= moveY * speed * ctx->deltaTime;

    // wasPressed is an edge, so holding the button does not re-trigger.
    if (ctx->input->wasPressed(ctx->input->opaque, "Jump")) {
        ctx->position[1] += 1.2f;
    }

    // Fall until something solid is underfoot, rather than toward a hardcoded
    // height. This is the query that did not exist before: a script had no way
    // to ask the world what was beneath it.
    const bool grounded = ctx->physics &&
        ctx->physics->isGrounded(ctx->physics->opaque, ctx->position, 0.2f, ctx->entityId);
    if (!grounded) {
        ctx->position[1] -= 4.0f * ctx->deltaTime;
    }

    // Face the direction of travel.
    if (moveX * moveX + moveY * moveY > 0.01f) {
        ctx->rotation[1] = std::atan2(moveX, moveY);
    }
}


// Switches clips on the move, which is what animation blending exists for.
//
// The engine cross-fades whenever an animator's clip changes; before the
// animation block on the script context, nothing in a running game could make
// that happen - only the inspector could, which is no use to a character that
// should break into a run when it starts moving.
void animatedPlayerScript(SupersonicScriptContext* ctx) {
    if (!ctx->input) return;

    const float moveX = ctx->input->axis(ctx->input->opaque, "MoveX");
    const float moveY = ctx->input->axis(ctx->input->opaque, "MoveY");
    const bool moving = (moveX * moveX + moveY * moveY) > 0.04f;

    const float speed = ctx->input->isDown(ctx->input->opaque, "Sprint") ? 9.0f : 3.5f;
    ctx->position[0] += moveX * speed * ctx->deltaTime;
    ctx->position[2] -= moveY * speed * ctx->deltaTime;

    if (moving) {
        ctx->rotation[1] = std::atan2(moveX, moveY);
    }

    // Asked every frame on purpose. The engine ignores a request for the clip
    // already playing, so this does not restart the animation or hold it at
    // frame zero - which is what makes "play this while that is true" the
    // natural way to write it.
    if (ctx->animation) {
        ctx->animation->play(ctx->animation->opaque, ctx->entityId,
                             moving ? "Twist" : "Bend");
    }
}

// Counts clicks on its own entity into a label.
//
// The count lives in the plugin, keyed by entity, rather than in
// ScriptComponent::elapsed - which is a CLOCK the engine advances every frame,
// so a counter kept there drifts upward whether anything was clicked or not.
// The first version of this script did exactly that and reported four clicks
// for one, which is a good demonstration of why per-entity script state and
// per-entity script time are not the same thing.
//
// Plugin-local means the count resets when the plugin is hot-reloaded. For a
// sample that is fine, and it shows a plugin may keep state of its own.
//
// Keyed by the token itself. It was keyed by an unsigned int, which would take the 64-bit entityId
// and silently drop its upper half - and its generation with it - without a word from the compiler;
// the assert is what stops that coming back.
std::unordered_map<SupersonicEntity, int> g_clickCounts;
static_assert(std::is_same_v<decltype(g_clickCounts)::key_type, SupersonicEntity>,
              "per-entity state is keyed by the whole 64-bit token");

void ClickCounterScript(SupersonicScriptContext* ctx) {
    if (!ctx->ui) return;

    if (ctx->ui->wasClicked(ctx->ui->opaque, ctx->entityId)) {
        const int count = ++g_clickCounts[ctx->entityId];

        char label[64];
        std::snprintf(label, sizeof(label), "CLICKED %d", count);
        ctx->ui->setText(ctx->ui->opaque, ctx->entityId, label);
    }
}

// Demonstrates both halves of the data block.
//
// "speed" and "radius" are AUTHORED: set them per entity in the inspector and
// two crates running this same script patrol differently. Before parameters,
// that needed two scripts.
//
// "phase" is STATE, and the point of it is what happens when you rebuild this
// plugin while the engine is running. It lives on the engine side, so the
// entity keeps the angle it had reached - the crate carries on from where it
// was instead of snapping back to zero. Storing it in a static here would both
// dangle on unload and be shared by every entity using the script.
void patrolScript(SupersonicScriptContext* ctx) {
    if (!ctx || !ctx->data) return;

    const float speed  = ctx->data->param(ctx->data->opaque, ctx->entityId, "speed", 1.0f);
    const float radius = ctx->data->param(ctx->data->opaque, ctx->entityId, "radius", 2.0f);

    float phase = ctx->data->getState(ctx->data->opaque, ctx->entityId, "phase", 0.0f);
    phase += ctx->deltaTime * speed;
    ctx->data->setState(ctx->data->opaque, ctx->entityId, "phase", phase);

    ctx->position[0] += std::cos(phase) * radius * ctx->deltaTime * speed;
    ctx->position[2] += std::sin(phase) * radius * ctx->deltaTime * speed;
}

// Mouse-look, which is the thing a first-person game is made of and which no
// script could write before.
//
// Two halves were missing and either one alone is useless. The pointer was
// never captured, so a turn ran out of desk - or out of screen - part way
// through; and the script context had no way to ask how far the mouse had
// moved, only which of its buttons were down. So the engine could ship a game
// that walks and cannot ship one that looks.
//
// Assign this to the entity holding the scene's primary camera.
void mouseLookScript(SupersonicScriptContext* ctx) {
    if (!ctx->input) return;

    // Asked for every frame rather than once. It is a request, not a takeover:
    // the editor holds the pointer back between plays and while its viewport is
    // unfocused, and losing the window releases it - so the mode a script
    // "already set" may not be the mode in force, and re-asking is how it comes
    // back when play resumes. Setting the same mode twice costs nothing.
    ctx->input->setCursorMode(ctx->input->opaque, SUPERSONIC_CURSOR_LOCKED);

    // And then check, because asking does not make it so. With the pointer
    // free, its motion is someone dragging a window or reaching for a menu, and
    // turning the camera with it is how a game feels broken in the editor.
    if (ctx->input->cursorMode(ctx->input->opaque) != SUPERSONIC_CURSOR_LOCKED) return;

    float delta[2] = {0.0f, 0.0f};
    ctx->input->mouseDelta(ctx->input->opaque, delta);

    // Degrees per pixel. Not scaled by deltaTime: a mouse reports how far it
    // moved, not how fast, so a frame that took twice as long already carries
    // twice the movement and multiplying again would double-count it. This is
    // the single most common bug in a first-person controller.
    const float sensitivity = 0.12f;

    ctx->rotation[1] -= delta[0] * sensitivity * kDegreesToRadians;

    // Pitch, clamped just short of straight up and straight down. Past vertical
    // the view rolls over and the horizon turns upside down.
    const float pitch = ctx->rotation[0] - delta[1] * sensitivity * kDegreesToRadians;
    const float limit = 89.0f * kDegreesToRadians;
    ctx->rotation[0] = pitch < -limit ? -limit : (pitch > limit ? limit : pitch);
}

// Turns by the mouse's movement on the tick, and nothing else: no pointer lock, no clamp.
//
// The replayable cousin of MouseLookScript, for the one place that script cannot run: a hidden or
// replayed run has no locked pointer (a hidden run reads no live devices at all), so the lock check
// that keeps MouseLookScript from turning the camera while somebody drags a window makes it do nothing
// there. This one takes whatever movement the tick was handed - live, or the number a recording holds
// for that tick - and so is what a replay of a recorded mouse can drive, and what docs/planning/
// 2026-11-28-s4-local-handoff.md uses to compare the hash it produces across machines. Not for a game:
// with a free pointer it turns with every window drag.
//
// Per tick and not scaled by deltaTime, as the header says of mouseDelta from 14: the movement
// arrives once, however many ticks the frame ran.
void mouseTurnScript(SupersonicScriptContext* ctx) {
    if (!ctx->input) return;

    float delta[2] = {0.0f, 0.0f};
    ctx->input->mouseDelta(ctx->input->opaque, delta);

    ctx->rotation[1] -= delta[0] * 0.01f;
    ctx->position[0] += delta[1] * 0.01f;
}

// Reads a name out of a text field and greets whoever typed it.
//
// The UI was one-way in both directions and this is the second one closing: a
// button could be pressed and nothing could find out (fixed when the UI block
// arrived), and a question could be drawn and never answered - there was
// nothing on the canvas that could accept a typed name at all.
//
// Assign it to the entity that HAS the field. It reads its own entity, so the
// same script serves as many name boxes as a screen has.
void nameEntryScript(SupersonicScriptContext* ctx) {
    if (!ctx->ui) return;

    // Only when Enter was pressed. Reading every frame would work and would
    // also mean a half-typed name is a name: "Iva" is not what anybody meant.
    if (!ctx->ui->wasSubmitted(ctx->ui->opaque, ctx->entityId)) return;

    // A stack buffer the ENGINE copies into. Nothing engine-side may be pointed
    // at across this boundary - it would dangle the moment the plugin reloads -
    // and getText cuts on a character boundary if the name is longer than this,
    // so what arrives is always valid UTF-8 even when it is not all of it.
    char name[64];
    const int length = ctx->ui->getText(ctx->ui->opaque, ctx->entityId, name, sizeof(name));
    if (length <= 0) return;

    std::printf("[NameEntry] Hello, %s\n", name);

    // Hide the box now it has been answered. A game would move to the next
    // screen here; hiding it also hands the keyboard back, because a hidden
    // field cannot hold focus.
    ctx->ui->setVisible(ctx->ui->opaque, ctx->entityId, 0);
}

} // namespace

// SupersonicScriptPluginVersion and SupersonicScriptPluginMinor, from this file's own header.
SUPERSONIC_SCRIPT_PLUGIN_EXPORTS

extern "C" {

SUPERSONIC_SCRIPT_EXPORT void SupersonicScriptPluginRegister(SupersonicScriptHost* host) {
    if (!host || host->apiVersion != SUPERSONIC_SCRIPT_API_VERSION || !host->registerScript) {
        return;
    }

    host->registerScript(host->opaque, "OrbitScript", &orbitScript);
    host->registerScript(host->opaque, "BobScript", &bobScript);
    host->registerScript(host->opaque, "TumbleScript", &tumbleScript);
    host->registerScript(host->opaque, "BreatheScript", &breatheScript);
    host->registerScript(host->opaque, "PlayerScript", &playerScript);
    host->registerScript(host->opaque, "AnimatedPlayerScript", &animatedPlayerScript);
    host->registerScript(host->opaque, "ClickCounterScript", &ClickCounterScript);
    host->registerScript(host->opaque, "PatrolScript", &patrolScript);
    host->registerScript(host->opaque, "MouseLookScript", &mouseLookScript);
    host->registerScript(host->opaque, "MouseTurnScript", &mouseTurnScript);
    host->registerScript(host->opaque, "NameEntryScript", &nameEntryScript);
}

} // extern "C"
