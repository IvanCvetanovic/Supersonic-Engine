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
 *  - Tweens and animation events (14.12): ctx->animationEx starts and stops tweens (position, rotation, scale, tint, camera height or a state value, through 31 easing curves, on
 *    the tick, so a replay reproduces them), controls a sprite flipbook, and reads sprite events and finishes BY QUERY. Skeletal events and a clip's `finished` are the FRAME's
 *    and are NOT in the block (a script runs inside a tick; a footstep from a model's clip is a layer's, in OnUpdate). AnimationDemoScript below is the sample, over
 *    assets/scenes/AnimationDemo.scene.
 *  - Widgets (14.11): ctx->widgets reads and writes toggles and sliders by token, enables and focuses elements, switches focus navigation on and sets the player's UI scale;
 *    SettingsMenuScript below is the sample, and the header's note at the block says which of its reads a recording reproduces and which are live pointer state.
 *  - Particle emitters are run through ctx->emitter (14.13): play, pause, stop, clear and burst, by the token of the entity that carries the emitter. They are writes of
 *    presentation state with nothing to read back, so a script can not let the frame rate into simulation state; EmitterDemoScript below is the sample.
 *  - The 2D camera rig is reached through ctx->camera (14.14): shake, setTarget, setZoom and cut, the token 0 being the primary camera. CameraDemoScript below is the sample, over
 *    assets/scenes/CameraFollowDemo.scene.
 *  - Effects are played and stopped through ctx->effects (14.15): playEffect makes a prefab at a place with a colour, a count and a lifetime asked for, queued to the end of the tick
 *    that asked (the token it returns names nothing until then), and stopEffect ends one gracefully. EffectDemoScript below is the sample, over assets/prefabs/SparkBurst.prefab.
 *  - A level change is asked for through ctx->globals (14.16): loadSceneMode(path, 0) replaces the world as loadScene does, loadSceneMode(path, 1) is a Switch that keeps every entity
 *    tagged PersistOnLoad, and lastLoadFailed answers whether the load before it failed. The same block holds the named numbers and strings a game keeps between levels (score,
 *    lives, a slot name): setGlobal and getGlobal act at once, no load touches them, and they are in the hash and the recording. LevelSwitchScript below is the sample, over
 *    assets/scenes/LevelSwitchReplace.scene and LevelSwitchSwitch.scene.
 *  - Shooting and what it leaves behind (14.19): ctx->aim turns a first-person aim and gives the direction of a shot with its cone, ctx->projectiles fires a prefab and reports this tick's
 *    hits, ctx->physics finds what a surface is made of and the hit zones of a skinned character (raycastHitboxes, overlapHitboxes), ctx->ragdoll drops a character, ctx->decals leaves a mark
 *    and ctx->debug draws for the eyes. ToolboxScript below is the sample. ctx->effects->setOwner (in EffectDemoScript) hides an effect with its unit in the fog of war, and
 *    ctx->widgets->setNavigationOptions (in SettingsMenuScript) sets how the pad walks a menu.
 *  - Mouse movement is per TICK now: read it, apply it, do not scale it by deltaTime.
 *  - Sound is played through ctx->audio (14.9): play and playAt return a HANDLE the engine's ledger mints, and isPlaying and wasFinished answer from the tick clock and the
 *    clip's length, never from the sound card, so a script may branch on them and still replay. See AudioDemoScript below, and never time a branch to what you hear.
 *  - Pads are SLOTS 0 to 3 (14.10): input->padConnected(opaque, slot) is a tick query (recorded), input->rumble and input->vibrate are outputs that return nothing.
 *    PadPresenceScript below is the example. Which control belongs to which player is the input map's (a .inputmap file under assets/input): name an action P2Jump and read it.
 *  - A character is moved by ctx->character->move (14.8): the engine's collide-and-slide, slopes, steps and platform carry. For the entity the script is
 *    running as, the engine pushes ctx->position into the transform before the call and pulls the moved transform back into it after, so a script may
 *    read ctx->position after move (and may teleport by writing it first). PlatformerCharacter and PlatformLiftScript below are the two examples, over
 *    assets/scenes/PlatformerDemo.scene; the platform must move BEFORE the character in the same tick, or the carry lags a tick. Of two scripts the one
 *    whose component was ADDED LATER runs first (EnTT walks a view newest first; a scene file creates its entities in file order), so the platform is the LATER entity
 *    of the scene, as the Lift is in PlatformerDemo.scene (and the carry is exact; test_scripts holds both orders).
 */

#include "core/ScriptPluginApi.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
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

// Signals between entities, the two halves: an emitter and a listener. They are the sample for the
// lookup and events blocks (ABI 14.1) and what assets/scenes/SignalDemo.scene runs, so that a recorded
// run has pending events, groups and a destroyed entity in its hash and tools/verify-replay.sh can show
// that they reproduce.
//
// The emitter is the SOURCE of every event it sends and addresses nobody (target 0): a listener decides
// for itself that it cares. Events are delivered one tick after they are emitted, in an order that
// does not depend on who emitted first, so a sequence is carried in value[0] - here a running count.
//
// Parameters (authored in the Inspector, read with data->param): `period`, the ticks between pings
// (default 30; the ping is sent on the last tick of each period); `destroyAt`, the tick on which the
// emitter destroys the entity named "Doomed" (0, the default, never).
void eventEmitScript(SupersonicScriptContext* ctx) {
    if (!ctx->events || !ctx->lookup || !ctx->data || !ctx->world) return;
    const SupersonicEntity self = ctx->entityId;

    // This script's own counters live in the engine's per-entity state, which a replay hashes: kept in a
    // static here they would be lost at every hot reload and would not be state at all.
    const float ticks = ctx->data->getState(ctx->data->opaque, self, "ticks", 0.0f);
    const int tick = static_cast<int>(ticks);

    // On the first tick, join a group. Queued: it takes effect at the tick boundary, so the listeners
    // (which may run before or after this script) see it on the same tick, the next one.
    if (tick == 0) ctx->lookup->addToGroup(ctx->lookup->opaque, self, "emitters");

    // On the LAST tick of each period (29, 59, 89 for a period of 30), and not the first: a recording
    // takes its checkpoints at the top of ticks 0, 60, 120 and 180, so an event emitted on tick 59 is
    // still pending when tick 60's checkpoint is hashed, and the hash holds an event that has not been
    // delivered yet. That is the thing assets/scenes/SignalDemo.scene exists to show.
    const int period = static_cast<int>(ctx->data->param(ctx->data->opaque, self, "period", 30.0f));
    if (period > 0 && (tick + 1) % period == 0) {
        const float sent = ctx->data->getState(ctx->data->opaque, self, "sent", 0.0f);
        const float value[4] = {sent, 0.0f, 0.0f, 0.0f};
        ctx->events->emit(ctx->events->opaque, "ping", self, SUPERSONIC_ENTITY_NONE, value);
        ctx->data->setState(ctx->data->opaque, self, "sent", sent + 1.0f);
    }

    // Destroy something by NAME on the chosen tick: the lookup block finds it, the world block queues the
    // destroy, and every listener is told one tick later by an ENTITY_DESTROYED event.
    const int destroyAt = static_cast<int>(ctx->data->param(ctx->data->opaque, self, "destroyAt", 0.0f));
    if (destroyAt > 0 && tick == destroyAt) {
        const SupersonicEntity doomed = ctx->lookup->findByName(ctx->lookup->opaque, "Doomed");
        if (doomed != SUPERSONIC_ENTITY_NONE) ctx->world->destroyEntity(ctx->world->opaque, doomed);
    }

    ctx->data->setState(ctx->data->opaque, self, "ticks", ticks + 1.0f);
}

// Reads what this tick was delivered and keeps a tally in its own state: how many pings, the value of
// the last one, how many scene loads and destroyed entities it was told of, and how many entities the
// "emitters" group held when it looked. The tally is hashed, so a replay in which these events are not
// pending where the checkpoints expect them, or never arrive, diverges here. It does NOT tell a delivery
// one tick late from an on-time one, nor two events arriving in another order: the four checkpoints fall
// where neither moves a tally, and the counters do not depend on arrival order (test_events holds both).
void eventListenScript(SupersonicScriptContext* ctx) {
    if (!ctx->events || !ctx->lookup || !ctx->data) return;
    const SupersonicEntity self = ctx->entityId;
    const SupersonicScriptEvents* events = ctx->events;
    const SupersonicScriptData* data = ctx->data;

    // Compared by id, not by string: the name is hashed once on the way in.
    const unsigned int ping = events->nameId(events->opaque, "ping");

    float pings = data->getState(data->opaque, self, "pings", 0.0f);
    float last = data->getState(data->opaque, self, "last", -1.0f);
    float loaded = data->getState(data->opaque, self, "loaded", 0.0f);
    float destroyed = data->getState(data->opaque, self, "destroyed", 0.0f);

    // Who is listening, for the log lines below. The engine copies the name into this buffer.
    char me[32] = "?";
    if (ctx->lookup->getName(ctx->lookup->opaque, self, me, static_cast<int>(sizeof(me))) <= 0) me[0] = '?', me[1] = '\0';

    const int count = events->count(events->opaque);
    for (int i = 0; i < count; ++i) {
        SupersonicEvent event;
        if (!events->at(events->opaque, i, &event)) continue;
        char line[96];
        if (event.kind == SUPERSONIC_EVENT_SCENE_LOADED) {
            loaded += 1.0f;
            std::snprintf(line, sizeof(line), "%s: the scene was loaded", me);
        } else if (event.kind == SUPERSONIC_EVENT_ENTITY_DESTROYED) {
            destroyed += 1.0f;
            std::snprintf(line, sizeof(line), "%s: an entity was destroyed", me);
        } else if (event.kind == SUPERSONIC_EVENT_USER && event.name == ping) {
            pings += 1.0f;
            last = event.value[0];
            std::snprintf(line, sizeof(line), "%s: ping #%d", me, static_cast<int>(event.value[0]));
        } else {
            continue;
        }
        if (ctx->log) ctx->log->message(ctx->log->opaque, SUPERSONIC_SCRIPT_LOG_INFO, line);
    }

    data->setState(data->opaque, self, "pings", pings);
    data->setState(data->opaque, self, "last", last);
    data->setState(data->opaque, self, "loaded", loaded);
    data->setState(data->opaque, self, "destroyed", destroyed);

    // The group, as it stood when this pass began. Capacity 0: only the total is wanted.
    const int emitters = ctx->lookup->findInGroup(ctx->lookup->opaque, "emitters", nullptr, 0);
    data->setState(data->opaque, self, "emitters", static_cast<float>(emitters));
}

// Paces time, to show what a recording of a stuttering world is: every `hitStopEvery` of its OWN executed
// ticks it asks for a hit-stop of `hitStopSeconds` of real time, every `flipEvery` it flips the time scale
// between 1 and 0.5, and once, on tick `holdAt`, it asks the engine to hold the world for `holdTicks` ticks.
// assets/scenes/TimeStutter.scene is this script over a floor and three crates, and tools/verify-replay.sh
// on it records, replays and corrupts a run whose pacing keeps changing: the claim being shown is that a
// replay does not care, because the dial changes how many ticks run per second and never what one does.
//
// A script cannot count a hold down or release one: scripts are not run while the world is held, so this
// script's tick counter STANDS STILL for the held ticks, and the counted hold is the engine's to pay. It
// also cannot pause or read back any of this (see SupersonicScriptTime), which is why the three calls below
// are all it has. Its counters live in the engine's per-entity state, which a replay hashes, so a replay in
// which any of this happened on another tick diverges.
//
// Parameters (authored in the Inspector, read with data->param): `hitStopEvery` (default 90 ticks, 0 never),
// `hitStopSeconds` (0.08), `flipEvery` (300, 0 never), `holdAt` (0, never) and `holdTicks` (30).
void timeStutterScript(SupersonicScriptContext* ctx) {
    if (!ctx->timeControl || !ctx->data) return;
    const SupersonicEntity self = ctx->entityId;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicScriptTime* pacing = ctx->timeControl;

    const float ticks = data->getState(data->opaque, self, "ticks", 0.0f);
    const int tick = static_cast<int>(ticks);

    const int hitStopEvery = static_cast<int>(data->param(data->opaque, self, "hitStopEvery", 90.0f));
    if (hitStopEvery > 0 && tick > 0 && tick % hitStopEvery == 0) {
        pacing->requestHitStop(pacing->opaque, data->param(data->opaque, self, "hitStopSeconds", 0.08f));
    }

    const int flipEvery = static_cast<int>(data->param(data->opaque, self, "flipEvery", 300.0f));
    if (flipEvery > 0 && tick > 0 && tick % flipEvery == 0) {
        const float slow = data->getState(data->opaque, self, "slow", 0.0f) > 0.5f ? 0.0f : 1.0f;
        data->setState(data->opaque, self, "slow", slow);
        pacing->setTimeScale(pacing->opaque, slow > 0.5f ? 0.5f : 1.0f);
    }

    const int holdAt = static_cast<int>(data->param(data->opaque, self, "holdAt", 0.0f));
    if (holdAt > 0 && tick == holdAt) {
        pacing->requestWorldHold(pacing->opaque, static_cast<int>(data->param(data->opaque, self, "holdTicks", 30.0f)));
    }

    data->setState(data->opaque, self, "ticks", ticks + 1.0f);
}

// Wanders its own entity at random, from a stream that is ITS OWN: perEntity = 1 draws the stream of the entity being
// updated, which the engine keys by that entity's identity, so each walker's path is its own whatever the others draw and in
// whatever order the scripts run (a shared stream would hand each walker the numbers the walkers before it left). It draws
// exactly three numbers a tick, rested or not, so a walker's place in its stream is its tick count and not its luck, and it
// keeps where it started and how many ticks it has walked in the engine's per-entity state, which a replay hashes.
// assets/scenes/RandomWalk.scene is this script over six walkers; tools/verify-replay.sh on it records, replays and corrupts
// a run whose every tick draws, which is the claim being shown: the numbers belong to the run, are the same on every machine,
// and are in the state hash from their first draw, so a replay that draws in another order or a number fewer diverges.
//
// Parameters (authored in the Inspector, read with data->param): `step` (the most it moves on an axis in a tick, 0.05), `rest`
// (the chance it stands still for a tick, 0.1) and `leash` (how far from where it started it may go before it is put back, 2).
void randomWalkScript(SupersonicScriptContext* ctx) {
    if (!ctx->rng || !ctx->data) return;
    const SupersonicScriptRandom* rng = ctx->rng;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;

    if (data->getState(data->opaque, self, "started", 0.0f) < 0.5f) {
        data->setState(data->opaque, self, "started", 1.0f);
        data->setState(data->opaque, self, "homeX", ctx->position[0]);
        data->setState(data->opaque, self, "homeZ", ctx->position[2]);
    }
    const float homeX = data->getState(data->opaque, self, "homeX", 0.0f);
    const float homeZ = data->getState(data->opaque, self, "homeZ", 0.0f);
    const float step = data->param(data->opaque, self, "step", 0.05f);
    const float rest = data->param(data->opaque, self, "rest", 0.1f);
    const float leash = data->param(data->opaque, self, "leash", 2.0f);

    // Three draws, always: a chance (always one draw, whatever the probability) and the two axes of the step.
    const int resting = rng->chance(rng->opaque, "walk", 1, rest);
    const float dx = rng->range(rng->opaque, "walk", 1, -step, step);
    const float dz = rng->range(rng->opaque, "walk", 1, -step, step);
    if (resting == 0) {
        ctx->position[0] += dx;
        ctx->position[2] += dz;
    }

    // Put back on the leash, so a long run stays where the camera is.
    const float offX = ctx->position[0] - homeX;
    const float offZ = ctx->position[2] - homeZ;
    if (offX > leash) ctx->position[0] = homeX + leash;
    if (offX < -leash) ctx->position[0] = homeX - leash;
    if (offZ > leash) ctx->position[2] = homeZ + leash;
    if (offZ < -leash) ctx->position[2] = homeZ - leash;

    data->setState(data->opaque, self, "ticks", data->getState(data->opaque, self, "ticks", 0.0f) + 1.0f);
}


// Drives the entity's animation graph (HP13, ABI 14.18): put it on an entity with an Animator and an Animation Graph. Each tick the graph's Float parameter
// `speed` is the length of the MoveX and MoveY axes (at most 1) times `topSpeed`, and the Jump action sets the Trigger `jump`. On a SIMULATED animator the
// graph also answers back: the script keeps the parameter in its state `speed`, and whether the first layer is in a state named `Jump` in `jumping`.
// A name the graph does not declare is refused by the engine and changes nothing. tests/smoke/graph_character.animgraph is a graph it drives.
//
// Parameters: topSpeed 1.
void graphCharacterScript(SupersonicScriptContext* ctx) {
    if (!ctx->animGraph || !ctx->input || !ctx->data) return;
    const SupersonicScriptAnimationGraph* graph = ctx->animGraph;
    const SupersonicScriptInput* input = ctx->input;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;

    const float x = input->axis(input->opaque, "MoveX");
    const float y = input->axis(input->opaque, "MoveY");
    const float stick = std::sqrt(x * x + y * y);
    const float topSpeed = data->param(data->opaque, self, "topSpeed", 1.0f);
    graph->setParameter(graph->opaque, self, "speed", (stick < 1.0f ? stick : 1.0f) * topSpeed);
    if (input->wasPressed(input->opaque, "Jump")) graph->setTrigger(graph->opaque, self, "jump");

    data->setState(data->opaque, self, "speed", graph->getParameter(graph->opaque, self, "speed", 0.0f));
    data->setState(data->opaque, self, "jumping", graph->isInState(graph->opaque, self, nullptr, "Jump") ? 1.0f : 0.0f);
}

// A platformer character on the kinematic controller (S2): walks on the MoveX axis, jumps on the Jump action, and is moved by character->move, the engine's collide-and-slide.
//
// What a person feels in it, and where it lives: VARIABLE JUMP HEIGHT (Jump released while rising cuts the upward speed by `cut`), COYOTE TIME (a jump is still allowed for
// `coyoteTicks` ticks after the character walks off a ledge) and JUMP BUFFERING (a press up to `bufferTicks` ticks before landing jumps on landing). The counters are TICK counters kept in the
// script's per-entity state through data->setState, NOT in a plugin-local variable: state is in the hash, so a replay sees it, and it survives a hot reload of this very library, which
// a file-static map (ClickCounterScript's) does not. The vertical speed is state too.
//
// Parameters (data->param): speed 6 m/s, jumpSpeed 11, gravity 30 (a jump of 11 m/s under 30 m/s^2 is 2.0 m high, a fall multiplier of a game that likes a snappy arc), maxFall 24, coyoteTicks 6,
// bufferTicks 6, cut 0.5. The entity needs a kinematic RigidBody, a collider and a CharacterControllerComponent; a character locked to a plane (RigidBodyComponent::LockToPlane) is a 2D one.
// The engine keeps ctx->position the position of the character after the call (the own-entity rule of ScriptPluginApi.h 14.8), so a script may read it after move.
void platformerCharacterScript(SupersonicScriptContext* ctx) {
    if (!ctx->input || !ctx->character || !ctx->data) return;
    const SupersonicScriptInput* input = ctx->input;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;

    const float speed = data->param(data->opaque, self, "speed", 6.0f);
    const float jumpSpeed = data->param(data->opaque, self, "jumpSpeed", 11.0f);
    const float gravity = data->param(data->opaque, self, "gravity", 30.0f);
    const float maxFall = data->param(data->opaque, self, "maxFall", 24.0f);
    const float coyoteTicks = data->param(data->opaque, self, "coyoteTicks", 6.0f);
    const float bufferTicks = data->param(data->opaque, self, "bufferTicks", 6.0f);
    const float cut = data->param(data->opaque, self, "cut", 0.5f);

    float vy = data->getState(data->opaque, self, "vy", 0.0f);
    float coyote = data->getState(data->opaque, self, "coyote", 0.0f);
    float buffer = data->getState(data->opaque, self, "buffer", 0.0f);
    const bool grounded = data->getState(data->opaque, self, "grounded", 0.0f) > 0.5f;

    // The tick counters: a press fills the buffer, standing fills the coyote window, and both drain by one a tick.
    if (input->wasPressed(input->opaque, "Jump")) buffer = bufferTicks;
    else if (buffer > 0.0f) buffer -= 1.0f;
    if (grounded) coyote = coyoteTicks;
    else if (coyote > 0.0f) coyote -= 1.0f;

    if (buffer > 0.0f && coyote > 0.0f) {
        vy = jumpSpeed;
        buffer = 0.0f;
        coyote = 0.0f;
    }
    // Let go of Jump while rising: the rest of the rise is cut.
    if (input->wasReleased(input->opaque, "Jump") && vy > 0.0f) vy *= cut;

    vy -= gravity * ctx->deltaTime;
    if (vy < -maxFall) vy = -maxFall;

    const float velocity[3] = {input->axis(input->opaque, "MoveX") * speed, vy, 0.0f};
    SupersonicCharacterState state;
    if (ctx->character->move(ctx->character->opaque, self, velocity, ctx->deltaTime, &state)) {
        vy = state.velocity[1];   // a floor takes the fall out of it, a ceiling the rise
        data->setState(data->opaque, self, "grounded", state.grounded ? 1.0f : 0.0f);
    }
    data->setState(data->opaque, self, "vy", vy);
    data->setState(data->opaque, self, "coyote", coyote);
    data->setState(data->opaque, self, "buffer", buffer);
}

// A platform that moves itself between two places, by moveKinematic on its own entity (S2): the controller's rider is carried by exactly what it moves, because the platform moves BEFORE
// the character's script when it is the LATER entity of the scene: EnTT walks a view of components newest first, so of two scripts the one added later runs first, and a scene file adds in file order
// (the Lift is after the Character in PlatformerDemo.scene; the other way round the rider follows one move of the lift late, 2 cm each way at 1.2 m/s; otherwise two scripts have no defined order, ScriptPluginApi.h 14.8).
// A triangle wave of `amplitude` metres along `axis` (0 x, 1 y, 2 z) at `speed` m/s from where the scene put it, taken from the script's own clock so a reload does not move it.
//
// Parameters: amplitude 3, axis 1, speed 1.2.
void platformLiftScript(SupersonicScriptContext* ctx) {
    if (!ctx->character || !ctx->data) return;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;
    if (data->getState(data->opaque, self, "started", 0.0f) < 0.5f) {
        data->setState(data->opaque, self, "started", 1.0f);
        data->setState(data->opaque, self, "homeX", ctx->position[0]);
        data->setState(data->opaque, self, "homeY", ctx->position[1]);
        data->setState(data->opaque, self, "homeZ", ctx->position[2]);
    }
    const float amplitude = data->param(data->opaque, self, "amplitude", 3.0f);
    const int axis = static_cast<int>(data->param(data->opaque, self, "axis", 1.0f));
    const float speed = data->param(data->opaque, self, "speed", 1.2f);
    const float travelled = std::fmod(speed * ctx->elapsed, 2.0f * amplitude);
    const float offset = travelled < amplitude ? travelled : 2.0f * amplitude - travelled;
    float target[3] = {data->getState(data->opaque, self, "homeX", 0.0f), data->getState(data->opaque, self, "homeY", 0.0f), data->getState(data->opaque, self, "homeZ", 0.0f)};
    if (axis >= 0 && axis < 3) target[axis] += offset;
    ctx->character->moveKinematic(ctx->character->opaque, self, target, ctx->deltaTime);
}

// Plays a sound from where its entity stands, on a timer, and decides what to do next from the AUDIO LEDGER's answer alone (S11, ABI 14.9, the audio block).
//
// THE POINT OF THE EXAMPLE is what it reads: `isPlaying` and `wasFinished` come from the engine's ledger, a deterministic count of ticks against the clip's length, and never from the sound card,
// so this script may BRANCH on them (it starts the next sound only once the last has ended) and a recording of it still replays on a machine with another device, other buffer sizes or none. A
// script that waited on what it HEARD could not be replayed. `wasFinished` is a one-tick edge, like `wasPressed`: this script counts the tick it reads it and forgets the handle.
//
// The handle is kept in the script's per-entity state (data->setState), not in a variable of this library: state is in the hash, a replay sees it, and it survives a hot reload of this very
// library, which a file-static does not. A float holds a handle exactly up to 16,777,216, far past the 256 sounds a ledger holds live. After a scene load the ledger starts again at handle 1
// and so does this entity's state, so a stale handle never meets a new sound.
//
// Parameters: `interval` (ticks between one-shots, 90). A value below 1 plays nothing. State: `ticks`, `sound` (the handle, 0 for none), `started` and `finished` (counts of sounds begun and
// of ends read). The sound is assets/audio/ambient.wav, played in the Sfx group at half volume; a path that is not there is a sound of no length, over in the tick after it began, which is
// still a handle and still an edge.
void audioDemoScript(SupersonicScriptContext* ctx) {
    if (!ctx->audio || !ctx->data) return;
    const SupersonicScriptAudio* audio = ctx->audio;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;

    const float interval = data->param(data->opaque, self, "interval", 90.0f);
    const float ticks = data->getState(data->opaque, self, "ticks", 0.0f);
    unsigned int sound = static_cast<unsigned int>(data->getState(data->opaque, self, "sound", 0.0f));
    float started = data->getState(data->opaque, self, "started", 0.0f);
    float finished = data->getState(data->opaque, self, "finished", 0.0f);

    if (sound != 0u) {
        if (audio->wasFinished(audio->opaque, sound)) {
            finished += 1.0f;
            sound = 0u;
        } else if (!audio->isPlaying(audio->opaque, sound)) {
            sound = 0u;   // a handle that is none: the scene was loaded under it
        }
    }
    if (sound == 0u && interval >= 1.0f && std::fmod(ticks, std::floor(interval)) == 0.0f) {
        sound = audio->playAt(audio->opaque, "assets/audio/ambient.wav", ctx->position, 0.5f, 1.0f, SUPERSONIC_AUDIO_GROUP_SFX);
        if (sound != 0u) started += 1.0f;
    }

    data->setState(data->opaque, self, "ticks", ticks + 1.0f);
    data->setState(data->opaque, self, "sound", static_cast<float>(sound));
    data->setState(data->opaque, self, "started", started);
    data->setState(data->opaque, self, "finished", finished);
}

// Who is playing (S12, ABI 14.10): which of the four pad slots have a pad, and a short shake of the first pad on the Interact action. padConnected is a TICK query, so a replay sees the recorded
// answer and a recorded two-player session replays as two players on a machine with no pad at all; rumble is an OUTPUT that returns nothing, so the shake can change no state: it is dropped
// when the pad cannot rumble, when the slot is empty, in a hidden run and while a recording is replayed. The count and the mask are per-entity state, which is hashed, so a script that
// branches on them reproduces.
//
// Parameters: rumbleSeconds 0.25 (0 turns the shake off), low 0.8, high 0.4.
void padPresenceScript(SupersonicScriptContext* ctx) {
    if (!ctx->input || !ctx->data || !ctx->input->padConnected) return;
    const SupersonicScriptInput* input = ctx->input;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;

    float mask = 0.0f;
    float count = 0.0f;
    for (int pad = 0; pad < 4; ++pad) {
        if (input->padConnected(input->opaque, pad)) {
            mask += static_cast<float>(1 << pad);
            count += 1.0f;
        }
    }
    data->setState(data->opaque, self, "padMask", mask);
    data->setState(data->opaque, self, "pads", count);

    const float seconds = data->param(data->opaque, self, "rumbleSeconds", 0.25f);
    if (seconds > 0.0f && input->rumble && input->wasPressed(input->opaque, "Interact")) {
        input->rumble(input->opaque, 0, data->param(data->opaque, self, "low", 0.8f), data->param(data->opaque, self, "high", 0.4f), seconds);
    }
}

// A settings menu that listens to its widgets (S14, ABI 14.11): a volume slider, a mute toggle and an interface-scale slider, found by name, read through
// ctx->widgets and kept in the script's per-entity state.
//
// Assign it to ANY one entity of the menu (it reads its widgets by name: `MusicVolume` a slider, `Muted` a toggle, `MenuScale` a slider whose range is the interface scale
// it offers; any of the three may be absent). What it shows, and what a game copies:
//  - The change is the TICK's: widgets->wasChanged is true on the one tick that has the player's edit, and on exactly that tick in a replay, whatever the live pointer did
//    (UIInput's latch; a value a replayed tick was handed is installed from the recording). The script writes the value into its OWN state (data->setState) then, so
//    the menu's settings are in the state hash and a replay shows them. That is the cheap pattern and not the only safe one: getValue, isChecked and wasChanged are all
//    TICK scope, the recording keeps every widget's level on EVERY tick and a replayed tick installs it, so a script that reads a level on a tick without the edge reads the
//    recorded one (test_scriptabi holds it). What must not go into a script's state is what is NOT recorded (hover, a field's text, a submit, the focus). The header's note
//    at the widgets block says which reads are which.
//  - Its own writes (setEnabled here) are not reported back to it as changes.
//  - The first tick turns focus navigation on (setNavigation), lets the left stick and a held direction walk it (setNavigationOptions, 14.19) and puts the focus on the volume slider
//    (setFocus): the pad and the arrow keys then move between the widgets
//    and the A button or Enter presses them, with the game's own input held while the ring shows. Navigation is OPT-IN: a game that never calls setNavigation, and sets no
//    UINavigationSettings, keeps exactly the pointer-only menus it had.
//  - Muting greys the volume slider out (setEnabled), and the scale slider sets the player's interface scale (setUiScale: a display setting, not simulation state).
//    The scale is applied on EVERY change here, to show the edge; a real menu applies a scale when the drag ends or on an Apply button. A slider that sets the layout it is dragged
//    over is a feedback loop while the pointer moves (each move reads the rectangle the last scale left, and the new scale moves the track again): the engine no longer re-reads a
//    pointer that is standing still (UICanvas::UpdateSlider), which is the loop that does not need a hand, and the one a moving hand makes is a menu design to avoid.
//
// State: `volume`, `muted`, `scale` (the last values heard), `changes` (how many edits it has heard).
void settingsMenuScript(SupersonicScriptContext* ctx) {
    if (!ctx->widgets || !ctx->lookup || !ctx->data) return;
    const SupersonicScriptWidgets* w = ctx->widgets;
    const SupersonicScriptLookup* lookup = ctx->lookup;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;
    const SupersonicEntity volume = lookup->findByName(lookup->opaque, "MusicVolume");
    const SupersonicEntity muted = lookup->findByName(lookup->opaque, "Muted");
    const SupersonicEntity scale = lookup->findByName(lookup->opaque, "MenuScale");

    if (data->getState(data->opaque, self, "started", 0.0f) < 0.5f) {
        data->setState(data->opaque, self, "started", 1.0f);
        data->setState(data->opaque, self, "volume", w->getValue(w->opaque, volume));
        data->setState(data->opaque, self, "muted", static_cast<float>(w->isChecked(w->opaque, muted)));
        data->setState(data->opaque, self, "scale", w->getValue(w->opaque, scale));
        w->setNavigation(w->opaque, 1);
        // 14.19: the pad's left stick walks the menu too, and a direction held down presses again. The capture of the game's input stays on (the default); each bit is the setting's value.
        const SupersonicNavigationOptions navigation{SUPERSONIC_NAV_DEFAULT_FLAGS | SUPERSONIC_NAV_LEFT_STICK, 0.4f, 0.1f};
        w->setNavigationOptions(w->opaque, &navigation);
        w->setFocus(w->opaque, volume);
    }

    int heard = 0;
    if (w->wasChanged(w->opaque, volume)) {
        data->setState(data->opaque, self, "volume", w->getValue(w->opaque, volume));
        ++heard;
    }
    if (w->wasChanged(w->opaque, muted)) {
        const int isMuted = w->isChecked(w->opaque, muted);
        data->setState(data->opaque, self, "muted", static_cast<float>(isMuted));
        w->setEnabled(w->opaque, volume, isMuted ? 0 : 1);
        ++heard;
    }
    if (w->wasChanged(w->opaque, scale)) {
        const float factor = w->getValue(w->opaque, scale);
        data->setState(data->opaque, self, "scale", factor);
        w->setUiScale(w->opaque, factor);
        ++heard;
    }
    if (heard > 0) data->setState(data->opaque, self, "changes", data->getState(data->opaque, self, "changes", 0.0f) + static_cast<float>(heard));
}

// Tweens and animation events (S18, ABI 14.12, the animationEx block): a conductor that starts four tweens on a prop and one on itself, restarts a spin each time it finishes,
// counts a flipbook's authored events by QUERY, and restarts the flipbook each time it finishes.
//
// WHAT IT SHOWS, and what a game copies. Everything it does is TICK scope: a tween runs by the tick's fixed step and is in the state hash while it exists, a sprite event is
// derived from the flipbook's hashed state, and the counts the script keeps are its own per-entity state (also hashed), so a recording of this scene replays to the same
// checkpoints (tools/check.sh replay pins them) at any frame rate. What it does NOT do is read a SKELETAL event or the clip's `finished` flag, because the block has no
// call for them: they are the frame's and presentation only (a footstep sound, a puff of dust), and a script that let one decide a counter could not be replayed; the header says so
// where the block is declared, and a layer reads them in OnUpdate.
//
// The prop has no script, on purpose: a tween on the transform of a scripted entity races that script's write-back (the header's note at tweenStart). Its tint and a state
// value of this script's own entity are channels the context does not carry, which is why those two are safe to tween on a scripted entity.
//
// Scene: assets/scenes/AnimationDemo.scene. Finds `TweenProp` (any entity with a transform and a material) and `SpriteStrip` (a flipbook with authored events named `step` and
// `land`) by name; either may be absent. Parameters: `duration` (seconds of one position sweep, 2), `easing` (the curve of it, 23 is OutBack: 1 + 3 * family + mode).
// State: `started`, `spin` (the id of the spin tween), `spins`, `steps`, `lands`, `finishes` (counts), and `phase` (written by the tween on this entity, 0 to 1 and round again).
void animationDemoScript(SupersonicScriptContext* ctx) {
    if (!ctx->animationEx || !ctx->lookup || !ctx->data || !ctx->events) return;
    const SupersonicScriptAnimationEx* a = ctx->animationEx;
    const SupersonicScriptLookup* lookup = ctx->lookup;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicScriptEvents* events = ctx->events;
    const SupersonicEntity self = ctx->entityId;
    const SupersonicEntity prop = lookup->findByName(lookup->opaque, "TweenProp");
    const SupersonicEntity strip = lookup->findByName(lookup->opaque, "SpriteStrip");
    const float duration = data->param(data->opaque, self, "duration", 2.0f);
    const int easing = static_cast<int>(data->param(data->opaque, self, "easing", 23.0f));

    if (data->getState(data->opaque, self, "started", 0.0f) < 0.5f) {
        data->setState(data->opaque, self, "started", 1.0f);
        const float from[4] = {-3.0f, 0.5f, 0.0f, 0.0f};
        const float to[4] = {3.0f, 0.5f, 0.0f, 0.0f};
        a->tweenStart(a->opaque, prop, SUPERSONIC_TWEEN_POSITION, easing, SUPERSONIC_TWEEN_PING_PONG, from, to, duration, nullptr);
        const float small[4] = {1.0f, 1.0f, 1.0f, 0.0f};
        const float big[4] = {1.5f, 1.5f, 1.5f, 0.0f};
        a->tweenStart(a->opaque, prop, SUPERSONIC_TWEEN_SCALE, 0, SUPERSONIC_TWEEN_LOOP, small, big, duration * 0.5f, nullptr);
        const float cold[4] = {0.2f, 0.4f, 1.0f, 1.0f};
        const float warm[4] = {1.0f, 0.4f, 0.2f, 1.0f};
        a->tweenStart(a->opaque, prop, SUPERSONIC_TWEEN_MATERIAL_TINT, 15, SUPERSONIC_TWEEN_PING_PONG, cold, warm, duration, nullptr);
        const float zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        const float one[4] = {1.0f, 0.0f, 0.0f, 0.0f};
        a->tweenStart(a->opaque, self, SUPERSONIC_TWEEN_STATE_VALUE, 0, SUPERSONIC_TWEEN_LOOP, zero, one, duration, "phase");
        const float turn0[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        const float turn1[4] = {0.0f, kTau, 0.0f, 0.0f};
        data->setState(data->opaque, self, "spin",
                       static_cast<float>(a->tweenStart(a->opaque, prop, SUPERSONIC_TWEEN_ROTATION, 0, SUPERSONIC_TWEEN_ONCE, turn0, turn1, duration, nullptr)));
    }

    // A Once tween is finished for exactly the tick it completed: count it and start the next turn.
    const unsigned int spin = static_cast<unsigned int>(data->getState(data->opaque, self, "spin", 0.0f));
    if (spin != 0u && a->tweenIsFinished(a->opaque, prop, spin)) {
        data->setState(data->opaque, self, "spins", data->getState(data->opaque, self, "spins", 0.0f) + 1.0f);
        const float turn0[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        const float turn1[4] = {0.0f, kTau, 0.0f, 0.0f};
        data->setState(data->opaque, self, "spin",
                       static_cast<float>(a->tweenStart(a->opaque, prop, SUPERSONIC_TWEEN_ROTATION, 0, SUPERSONIC_TWEEN_ONCE, turn0, turn1, duration, nullptr)));
    }

    // The flipbook's events of THIS tick, by query, as contacts are read.
    const unsigned int stepId = events->nameId(events->opaque, "step");
    const unsigned int landId = events->nameId(events->opaque, "land");
    const int count = a->spriteEventCount(a->opaque);
    for (int i = 0; i < count; ++i) {
        SupersonicAnimationEvent event;
        if (!a->spriteEventAt(a->opaque, i, &event) || event.entity != strip) continue;
        if (event.kind == SUPERSONIC_ANIM_EVENT_SPRITE_FRAME && event.name == stepId) {
            data->setState(data->opaque, self, "steps", data->getState(data->opaque, self, "steps", 0.0f) + 1.0f);
        } else if (event.kind == SUPERSONIC_ANIM_EVENT_SPRITE_FRAME && event.name == landId) {
            data->setState(data->opaque, self, "lands", data->getState(data->opaque, self, "lands", 0.0f) + 1.0f);
        } else if (event.kind == SUPERSONIC_ANIM_EVENT_SPRITE_FINISHED) {
            data->setState(data->opaque, self, "finishes", data->getState(data->opaque, self, "finishes", 0.0f) + 1.0f);
            a->spriteRestart(a->opaque, strip);
        }
    }
}

// A runner for a camera to follow (S16, ABI 14.14): it paces to and fro along x, and on every turn it asks the 2D camera rig, through ctx->camera, for a shake and a new zoom; once, at
// tick `cutAt`, it jumps back to where it started and cuts the camera there.
//
// Assign it to the entity the rig follows (assets/scenes/CameraFollowDemo.scene: the runner, followed by the primary camera's CameraFollowComponent). What it shows, and what a game copies:
//  - Every call names the camera by the token 0, which is THE PRIMARY CAMERA; a game with more than one rig keeps their tokens (lookup->findByName) and passes them.
//  - Each call answers 1 when it reached a rig and wrote, and 0 when there is nothing to write to (no camera, a camera with no rig): a script that does not mind never looks.
//  - The calls are made on the SIMULATION, in the tick, and the rig runs after every script of the tick: the shake and the zoom are in the picture of the tick that asked, a replay
//    that makes the same calls on the same ticks agrees, and none of it reads the clock. The shake is presentation (the camera itself never moves by it); the zoom and the cut are the rig's.
//  - The facing is the sign of scale.x, which the rig's look-ahead reads when the rig is set to look where the target faces.
//
// Parameters (authored in the Inspector, read with data->param): `speed` (units a second, 6), `range` (how far from where it started it turns, 8), `near` and `far` (the orthographic
// heights it asks for at the right turn and at the left one, 6 and 10) and `cutAt` (the tick of the cut, 130; 0 never cuts).
// State: `tick`, `dir` (1 or -1), `homeX`, `turns`.
void cameraDemoScript(SupersonicScriptContext* ctx) {
    if (!ctx->data) return;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;

    if (data->getState(data->opaque, self, "started", 0.0f) < 0.5f) {
        data->setState(data->opaque, self, "started", 1.0f);
        data->setState(data->opaque, self, "homeX", ctx->position[0]);
        data->setState(data->opaque, self, "dir", 1.0f);
    }
    const float homeX = data->getState(data->opaque, self, "homeX", 0.0f);
    float dir = data->getState(data->opaque, self, "dir", 1.0f);
    const float tick = data->getState(data->opaque, self, "tick", 0.0f) + 1.0f;
    data->setState(data->opaque, self, "tick", tick);

    const float speed = data->param(data->opaque, self, "speed", 6.0f);
    const float range = data->param(data->opaque, self, "range", 8.0f);
    const float nearHeight = data->param(data->opaque, self, "near", 6.0f);
    const float farHeight = data->param(data->opaque, self, "far", 10.0f);
    const float cutAt = data->param(data->opaque, self, "cutAt", 130.0f);

    ctx->position[0] += dir * speed * ctx->deltaTime;

    // A turn: the runner is put on the end it reached, faces back, and the camera is shaken and told how close to be.
    const float offset = ctx->position[0] - homeX;
    if (ctx->camera && (offset >= range || offset <= -range)) {
        const SupersonicScriptCamera* camera = ctx->camera;
        ctx->position[0] = homeX + (offset >= range ? range : -range);
        dir = offset >= range ? -1.0f : 1.0f;
        data->setState(data->opaque, self, "dir", dir);
        data->setState(data->opaque, self, "turns", data->getState(data->opaque, self, "turns", 0.0f) + 1.0f);
        camera->shake(camera->opaque, 0, 0.35f);
        camera->setZoom(camera->opaque, 0, dir < 0.0f ? nearHeight : farHeight);
    }
    ctx->scale[0] = (dir < 0.0f ? -1.0f : 1.0f) * (ctx->scale[0] < 0.0f ? -ctx->scale[0] : ctx->scale[0]);

    // The jump: back to the start, and the camera with it with no smoothing at all.
    if (ctx->camera && cutAt > 0.5f && tick == static_cast<float>(static_cast<int>(cutAt))) {
        const SupersonicScriptCamera* camera = ctx->camera;
        ctx->position[0] = homeX;
        data->setState(data->opaque, self, "dir", 1.0f);
        camera->cut(camera->opaque, 0);
    }
}

// A piece of feedback played from a script (S27, ABI 14.15): ctx->effects plays an effect (a prefab with an emitter and, usually, the built-in TimedDestroyScript that ends it)
// at a place, with a colour, a count and a lifetime asked for on the way in, and stops one gracefully.
//
// What it shows, and what a game copies:
//  - playEffect is QUEUED, like spawnPrefabEx: the effect is made at the END OF THE TICK that asked, so it does not exist yet when the call returns, and the token it hands back
//    names nothing until then. The entities of an effect are in the state hash, which is why its lifetime is counted in TICKS (TimedDestroyScript) and never in the frame's time.
//  - The parameter record is filled by flag: only what a flag names is applied (SUPERSONIC_EFFECT_COLOUR, _COUNT_SCALE, _LIFETIME), so a field the script does not mean is left out
//    and the prefab's own value stands. A null record is the prefab as authored.
//  - stopEffect ends an effect gracefully: its emitters stop emitting and the entity is destroyed when its longest particle would have finished, on a tick. The token a script wants to
//    stop is found here by NAME, because a token is 64 bits and a script's state is a float: the demo does not keep tokens.
//
//  - setOwner (14.19) says whose effect it is, so a game's FogHider hides it with the unit that made it; here the script's own entity. It is presentation and changes nothing a replay reads.
//
// Plays assets/prefabs/SparkBurst.prefab at the script's own position on its first tick and every `interval` ticks after, with its colour, count and lifetime changed by the
// parameters below, and at `stopAt` stops every SparkBurst it finds (up to eight).
//
// Parameters: interval 30 (ticks between plays), scale 1 (the count scale; 1 leaves the prefab's counts alone), life 0 (seconds: 0 leaves the prefab's own lifetime), red -1 (a tint:
// below 0 leaves the colours alone), green 1, blue 1, alpha 1, stopAt 0 (ticks from the first; 0 never stops anything).
// State: `ticks` (ticks it has run) and `played` (effects it has asked for).
void effectDemoScript(SupersonicScriptContext* ctx) {
    if (!ctx->effects || !ctx->data) return;
    const SupersonicScriptEffects* effects = ctx->effects;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;

    const float ticks = data->getState(data->opaque, self, "ticks", 0.0f);
    const float interval = data->param(data->opaque, self, "interval", 30.0f);
    const float scale = data->param(data->opaque, self, "scale", 1.0f);
    const float life = data->param(data->opaque, self, "life", 0.0f);
    const float red = data->param(data->opaque, self, "red", -1.0f);
    const float stopAt = data->param(data->opaque, self, "stopAt", 0.0f);

    if (ticks == 0.0f || (interval >= 1.0f && std::fmod(ticks, std::floor(interval)) == 0.0f)) {
        SupersonicEffectParams params;
        std::memset(&params, 0, sizeof params);
        if (red >= 0.0f) {
            params.flags |= SUPERSONIC_EFFECT_COLOUR;
            params.colour[0] = red;
            params.colour[1] = data->param(data->opaque, self, "green", 1.0f);
            params.colour[2] = data->param(data->opaque, self, "blue", 1.0f);
            params.colour[3] = data->param(data->opaque, self, "alpha", 1.0f);
        }
        if (scale != 1.0f) {
            params.flags |= SUPERSONIC_EFFECT_COUNT_SCALE;
            params.countScale = scale;
        }
        if (life > 0.0f) {
            params.flags |= SUPERSONIC_EFFECT_LIFETIME;
            params.lifetime = life;
        }
        const float where[3] = {ctx->position[0], ctx->position[1], ctx->position[2]};
        const SupersonicEntity made = effects->playEffect(effects->opaque, "assets/prefabs/SparkBurst.prefab", where, params.flags != 0u ? &params : nullptr);
        if (made != SUPERSONIC_ENTITY_NONE) {
            data->setState(data->opaque, self, "played", data->getState(data->opaque, self, "played", 0.0f) + 1.0f);
            effects->setOwner(effects->opaque, made, self);   // queued with the effect: it is hidden with whoever played it
        }
    }
    if (stopAt > 0.0f && ticks == std::floor(stopAt) && ctx->lookup) {
        SupersonicEntity found[8];
        const int count = ctx->lookup->findAllByName(ctx->lookup->opaque, "SparkBurst", found, 8);
        for (int i = 0; i < count && i < 8; ++i) effects->stopEffect(effects->opaque, found[i]);
    }
    data->setState(data->opaque, self, "ticks", ticks + 1.0f);
}

// A level change from a script (S19, ABI 14.16): the globals a game keeps between levels, and the two kinds of scene load. Put it on one entity of a level; the sample scenes are
// assets/scenes/LevelSwitchReplace.scene (asks for assets/scenes/LevelSwitchNext.scene as a Replace, mode 0: the whole world goes, the player with it) and
// assets/scenes/LevelSwitchSwitch.scene (the same level, the player tagged PersistOnLoad, asking as a Switch, mode 1: the player stays and the file's entities arrive around it).
//
// What it shows, and what a game copies:
//  - The globals are the score, the lives, the slot name: state the engine owns, which no load touches (a load replaces ENTITIES), which the hash and a recording hold, and
//    which Stop puts back. A script that keeps its number in a static of its own would be in none of them. setGlobal acts at once (the store is the simulation's own state,
//    in the pass's order), so two scripts that run in one tick see each other's writes in the order the pass runs them, which is the same on a replay.
//  - A level's first tick counts the visit (`visits`, a number) and writes which level it was (`last`, a string, "level1"), so a recording of two levels is a recording in
//    which the second level's script READ what the first wrote across a load. `score` goes up by 0.5 a tick wherever it is.
//  - loadSceneMode is a request, applied at the end of the frame after every tick of it (loadScene is the same with mode 0); the next level's scripts run from the frame after.
//    lastLoadFailed is the answer to the request before: a scene that was missing or unreadable leaves the world as it was and reads 1, which this script writes down as
//    `loadFailed` (a game would show a message and stay on its menu).
// Parameters: at 0 (the tick, counted from this script's first, at which it asks for the next level; 0 asks for none), mode 0 (0 replaces the world, 1 switches and keeps what is
// tagged PersistOnLoad), level 1 (the number its `last` string says).
// State: `ticks` (ticks it has run).
void levelSwitchScript(SupersonicScriptContext* ctx) {
    if (!ctx->globals || !ctx->data) return;
    const SupersonicScriptGlobals* globals = ctx->globals;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;

    const float ticks = data->getState(data->opaque, self, "ticks", 0.0f);
    const float at = data->param(data->opaque, self, "at", 0.0f);
    const float mode = data->param(data->opaque, self, "mode", 0.0f);
    const float level = data->param(data->opaque, self, "level", 1.0f);

    if (ticks == 0.0f) {
        globals->setGlobal(globals->opaque, "visits", globals->getGlobal(globals->opaque, "visits", 0.0f) + 1.0f);
        char name[32];
        std::snprintf(name, sizeof name, "level%d", static_cast<int>(level));
        globals->setGlobalString(globals->opaque, "last", name);
    }
    globals->setGlobal(globals->opaque, "score", globals->getGlobal(globals->opaque, "score", 0.0f) + 0.5f);
    if (globals->lastLoadFailed(globals->opaque) != 0) globals->setGlobal(globals->opaque, "loadFailed", 1.0f);
    if (at >= 1.0f && ticks == std::floor(at)) {
        globals->loadSceneMode(globals->opaque, "assets/scenes/LevelSwitchNext.scene", mode >= 1.0f ? SUPERSONIC_LOAD_SWITCH : SUPERSONIC_LOAD_REPLACE);
    }
    data->setState(data->opaque, self, "ticks", ticks + 1.0f);
}

// An emitter run from a script (X6, ABI 14.13): ctx->emitter starts, pauses, stops and clears the emitter the script's own entity carries, and asks for a burst of
// particles. Assign it to an entity that has a Particle Emitter (give that emitter "Play On Awake" off, or the engine has already started it).
//
// What it shows, and what a game copies:
//  - The calls are WRITES of presentation state: the pool, the run's clock and the play state are advanced by the FRAME after the ticks, in no hash and no recording, and there
//    is no read to branch on (no isPlaying, no live count), so a script cannot let the frame rate into simulation state. The script's own state (`ticks`, `bursts`) is
//    what a replay compares, and it counts what the script asked, not what was drawn.
//  - The first tick plays the emitter; every `interval` ticks after that it asks for `count` particles at once (a burst waits if the emitter is paused); at `pauseAt` it
//    pauses, at `resumeAt` it plays again (a pause freezes the pool where it is), and at `stopAt` it stops and clears. A value of 0 leaves that step out.
//
// Parameters: interval 60 (ticks between bursts), count 12, pauseAt 0, resumeAt 0, stopAt 0 (ticks from the first).
// State: `ticks` (ticks it has run) and `bursts` (bursts it has asked for).
void emitterDemoScript(SupersonicScriptContext* ctx) {
    if (!ctx->emitter || !ctx->data) return;
    const SupersonicScriptEmitter* emitter = ctx->emitter;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;

    const float ticks = data->getState(data->opaque, self, "ticks", 0.0f);
    const float interval = data->param(data->opaque, self, "interval", 60.0f);
    const float count = data->param(data->opaque, self, "count", 12.0f);
    const float pauseAt = data->param(data->opaque, self, "pauseAt", 0.0f);
    const float resumeAt = data->param(data->opaque, self, "resumeAt", 0.0f);
    const float stopAt = data->param(data->opaque, self, "stopAt", 0.0f);

    if (ticks == 0.0f) emitter->play(emitter->opaque, self);
    if (interval >= 1.0f && ticks > 0.0f && std::fmod(ticks, std::floor(interval)) == 0.0f) {
        // `count` is a float parameter and `burst` takes an int: a float past an int, or one that is not a number, converted without a check is
        // undefined behaviour (and a different number on x86 and on ARM). fmax returns its other operand for a NaN, so NaN is 0; the ceiling is far
        // above any pool and far under an int.
        emitter->burst(emitter->opaque, self, static_cast<int>(std::fmin(std::fmax(count, 0.0f), 100000.0f)));
        data->setState(data->opaque, self, "bursts", data->getState(data->opaque, self, "bursts", 0.0f) + 1.0f);
    }
    if (pauseAt > 0.0f && ticks == std::floor(pauseAt)) emitter->pause(emitter->opaque, self);
    if (resumeAt > 0.0f && ticks == std::floor(resumeAt)) emitter->play(emitter->opaque, self);
    if (stopAt > 0.0f && ticks == std::floor(stopAt)) {
        emitter->stop(emitter->opaque, self);
        emitter->clear(emitter->opaque, self);
    }
    data->setState(data->opaque, self, "ticks", ticks + 1.0f);
}

// Shooting and what it leaves behind, from a script (HP1, HP4, HP7, HP8, HP10, HP14 and S22a; ABI 14.19). Put it on the shooter: an entity with a Transform and, for the aim, a PlayerAim
// component (with a Recoil component to kick). Each part is behind its own check, so what an older engine or a plain entity does not have is left out.
//
// What it shows, and what a game copies:
//  - aim->look turns the aim from the LookX and LookY axes, and aim->spread gives the direction of a shot (the aim with its recoil, inside a cone), drawn from the engine's own stream so that a
//    replay draws the same. aim->fire walks the recoil pattern.
//  - projectiles->spawn fires a prefab from the muzzle, with a velocity and the shooter as its owner; it is made at the end of the tick and first moves in the next, and hitCount and hitAt report
//    this tick's hits. Only this script's own are taken (hit.owner). What they strike is damaged (hit.damage, a hit zone's multiplier) into the globals, marked with a decal when the shot stopped
//    there, and dropped into a ragdoll when it met a hit zone: away from the shot, along minus the hit's normal.
//  - A projectile meets HIT ZONES only when its PREFAB says so ("Projectile": {"HitHitboxes": true}, as assets/prefabs/ToolboxBullet.prefab does); a script cannot ask for it. Without it every hit
//    is a collider's: hitbox SUPERSONIC_NO_HITBOX and damage 1. A skinned character takes no decal.
//  - physics->raycastHitboxes is the instant shot at a skinned character's hit zones; physics->overlapHitboxes is an explosion, counted once for each character (the first zone of a character
//    is its nearest).
//  - What a surface is made of: hit.surface and physics->contactSurface are compared with physics->surfaceId("metal"), which is 0 (and so matches nothing that has a surface) with no table.
//  - debug->line and debug->sphere draw the shot and the blast for the eyes; they are void and change nothing.
//
// Parameters: interval 20 (ticks between shots; 0 fires none), speed 30 (metres a second), turn 2.5 (radians a second for a full look axis), spread 0.02 (radians), eyeHeight 1.6,
// blastAt 0 (the tick of an explosion at the eye; 0 is none), radius 4, push 3 (metres a second the ragdoll is thrown at).
// State: `ticks`, `shots`, `marks` (decals asked for), `drops` (ragdolls asked for), `metalContacts` and `metalHits`. Globals it adds to: `damage`, `zoneDamage`, `blastDamage`.
void toolboxScript(SupersonicScriptContext* ctx) {
    if (!ctx->data) return;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;

    const float ticks = data->getState(data->opaque, self, "ticks", 0.0f);
    data->setState(data->opaque, self, "ticks", ticks + 1.0f);

    const float interval = data->param(data->opaque, self, "interval", 20.0f);
    const float speed = data->param(data->opaque, self, "speed", 30.0f);
    const float turn = data->param(data->opaque, self, "turn", 2.5f) * ctx->deltaTime;
    const float spread = data->param(data->opaque, self, "spread", 0.02f);
    const float eye[3] = {ctx->position[0], ctx->position[1] + data->param(data->opaque, self, "eyeHeight", 1.6f), ctx->position[2]};
    const float blastAt = data->param(data->opaque, self, "blastAt", 0.0f);
    const float radius = data->param(data->opaque, self, "radius", 4.0f);
    const float push = data->param(data->opaque, self, "push", 3.0f);

    const auto count = [&](const char* name) { data->setState(data->opaque, self, name, data->getState(data->opaque, self, name, 0.0f) + 1.0f); };
    const auto addGlobal = [&](const char* name, float amount) {
        if (ctx->globals) ctx->globals->setGlobal(ctx->globals->opaque, name, ctx->globals->getGlobal(ctx->globals->opaque, name, 0.0f) + amount);
    };
    const SupersonicScriptPhysics* physics = ctx->physics;
    const unsigned int metal = physics ? physics->surfaceId(physics->opaque, "metal") : 0u;

    if (ctx->aim && ctx->input) {
        const SupersonicScriptInput* input = ctx->input;
        ctx->aim->look(ctx->aim->opaque, self, input->axis(input->opaque, "LookX") * turn, input->axis(input->opaque, "LookY") * turn);
    }

    // A shot: the direction from the aim, a projectile from a muzzle in front of the eye, the instant hit zone ray along it, and the line for the eyes.
    float direction[3] = {0.0f, 0.0f, 0.0f};
    if (interval >= 1.0f && std::fmod(ticks, std::floor(interval)) == 0.0f && ctx->aim && ctx->aim->spread(ctx->aim->opaque, self, spread, direction)) {
        const float muzzle[3] = {eye[0] + direction[0] * 0.6f, eye[1] + direction[1] * 0.6f, eye[2] + direction[2] * 0.6f};
        const float velocity[3] = {direction[0] * speed, direction[1] * speed, direction[2] * speed};
        if (ctx->projectiles &&
            ctx->projectiles->spawn(ctx->projectiles->opaque, "assets/prefabs/ToolboxBullet.prefab", muzzle, velocity, self) != SUPERSONIC_ENTITY_NONE) {
            count("shots");
            ctx->aim->fire(ctx->aim->opaque, self, 1.0f);   // 0 for an entity with no recoil pattern: nothing to walk
        }
        SupersonicScriptHitboxHit zone;
        if (physics && physics->raycastHitboxes(physics->opaque, muzzle, direction, 100.0f, self, SUPERSONIC_LAYERS_ALL, 0u, &zone)) addGlobal("zoneDamage", zone.damage);
        if (ctx->debug) {
            const float ahead[3] = {muzzle[0] + velocity[0] * 0.1f, muzzle[1] + velocity[1] * 0.1f, muzzle[2] + velocity[2] * 0.1f};
            const float yellow[4] = {1.0f, 0.9f, 0.2f, 1.0f};
            ctx->debug->line(ctx->debug->opaque, muzzle, ahead, yellow);
        }
    }

    // This tick's hits of the shots this script fired.
    if (ctx->projectiles) {
        const int hits = ctx->projectiles->hitCount(ctx->projectiles->opaque);
        for (int i = 0; i < hits; ++i) {
            SupersonicScriptProjectileHit hit;
            if (!ctx->projectiles->hitAt(ctx->projectiles->opaque, i, &hit) || hit.owner != self) continue;
            addGlobal("damage", hit.damage);
            if (metal != 0u && hit.surface == metal) count("metalHits");
            if (hit.other == SUPERSONIC_ENTITY_NONE) continue;   // what it struck is gone: a mark would land in the world
            if (hit.outcome == SUPERSONIC_PROJECTILE_STOPPED && ctx->decals) {
                SupersonicDecal mark;
                std::memset(&mark, 0, sizeof mark);
                mark.flags = SUPERSONIC_DECAL_HAS_LIFETIME | SUPERSONIC_DECAL_HAS_FADE;
                for (int k = 0; k < 3; ++k) {
                    mark.point[k] = hit.point[k];
                    mark.normal[k] = hit.normal[k];
                }
                mark.size = 0.2f;
                mark.lifetimeTicks = 600u;
                mark.fadeTicks = 60u;
                mark.color[0] = mark.color[1] = mark.color[2] = 0.1f;
                mark.color[3] = 1.0f;
                if (ctx->decals->place(ctx->decals->opaque, &mark, nullptr, hit.other)) count("marks");
            }
            if (hit.hitbox != SUPERSONIC_NO_HITBOX && ctx->ragdoll && !ctx->ragdoll->isRagdoll(ctx->ragdoll->opaque, hit.other)) {
                SupersonicRagdollActivation how;
                std::memset(&how, 0, sizeof how);
                how.flags = SUPERSONIC_RAGDOLL_HAS_VELOCITY;
                for (int k = 0; k < 3; ++k) how.velocity[k] = -hit.normal[k] * push;
                if (ctx->ragdoll->activate(ctx->ragdoll->opaque, hit.other, &how, nullptr)) count("drops");
            }
        }
    }

    // What this entity is touching, by what it is made of: counted when a contact begins.
    if (ctx->world && physics && metal != 0u) {
        const int contacts = ctx->world->contactCount(ctx->world->opaque, self);
        for (int i = 0; i < contacts; ++i) {
            int phase = -1;
            if (ctx->world->contactAt(ctx->world->opaque, self, i, nullptr, nullptr, &phase, nullptr) && phase == 0 &&
                physics->contactSurface(physics->opaque, self, i) == metal) {
                count("metalContacts");
            }
        }
    }

    // An explosion at the eye: every hit zone in reach, nearest first, and each character hurt by its nearest zone once.
    if (physics && blastAt >= 1.0f && ticks == std::floor(blastAt)) {
        SupersonicScriptHitboxHit reached[16];
        const int found = physics->overlapHitboxes(physics->opaque, eye, radius, self, SUPERSONIC_LAYERS_ALL, 0u, reached, 16);
        for (int i = 0; i < found; ++i) {
            bool seen = false;
            for (int k = 0; k < i; ++k) seen = seen || reached[k].entity == reached[i].entity;
            if (!seen) addGlobal("blastDamage", reached[i].damage);
        }
        if (ctx->debug) {
            const float orange[4] = {1.0f, 0.5f, 0.1f, 1.0f};
            ctx->debug->sphere(ctx->debug->opaque, eye, radius, orange);
        }
    }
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
    host->registerScript(host->opaque, "EventEmitScript", &eventEmitScript);
    host->registerScript(host->opaque, "EventListenScript", &eventListenScript);
    host->registerScript(host->opaque, "TimeStutterScript", &timeStutterScript);
    host->registerScript(host->opaque, "RandomWalkScript", &randomWalkScript);
    host->registerScript(host->opaque, "PlatformerCharacter", &platformerCharacterScript);
    host->registerScript(host->opaque, "PlatformLiftScript", &platformLiftScript);
    host->registerScript(host->opaque, "AudioDemoScript", &audioDemoScript);
    host->registerScript(host->opaque, "PadPresenceScript", &padPresenceScript);
    host->registerScript(host->opaque, "SettingsMenuScript", &settingsMenuScript);
    host->registerScript(host->opaque, "AnimationDemoScript", &animationDemoScript);
    host->registerScript(host->opaque, "EmitterDemoScript", &emitterDemoScript);
    host->registerScript(host->opaque, "CameraDemoScript", &cameraDemoScript);
    host->registerScript(host->opaque, "EffectDemoScript", &effectDemoScript);
    host->registerScript(host->opaque, "LevelSwitchScript", &levelSwitchScript);
    host->registerScript(host->opaque, "GraphCharacterScript", &graphCharacterScript);
    host->registerScript(host->opaque, "ToolboxScript", &toolboxScript);
}

} // extern "C"
