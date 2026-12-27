// Tests for the script registry that replaced ScriptEngine's hardcoded
// if/else chain, with emphasis on the invariant hot-reload depends on:
// unloading a plugin must remove every function pointer that lives inside it,
// because calling into a freed module is the classic hot-reload crash.

#include "TestHarness.hpp"
#include <cstdio>
#include "core/CameraFollow.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/GlobalState.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/SceneLoadInfo.hpp"
#include "core/SceneSerializer.hpp"
#include <sstream>
#include "core/Json.hpp"
#include "core/ComponentCodec.hpp"

#include <cstddef>
#include "core/Log.hpp"
#include "core/ScriptRegistry.hpp"
#include "core/AudioClipInfo.hpp"
#include "core/AudioLedger.hpp"
#include "core/Input.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ParticleSystem.hpp"
#include "core/SceneManager.hpp"
#include "core/TimeControl.hpp"
#include "core/RandomService.hpp"
#include "core/StateHash.hpp"
#include "core/ContactTracker.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/HotReloadEngine.hpp"
#include "core/SimulationClock.hpp"
#include "core/UICanvas.hpp"
#include "core/UIInput.hpp"
#include "core/Easing.hpp"
#include "core/SpriteAnimationSystem.hpp"
#include "core/SpriteEvents.hpp"
#include "core/SimAnimator.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/AnimationGraphSystem.hpp"
#include "core/TweenSystem.hpp"
#include "core/PlayerAim.hpp"
#include "core/HitboxSystem.hpp"
#include "core/RagdollSystem.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/ScriptDebugBlock.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <functional>
#include <initializer_list>
#include <utility>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

int g_builtinCalls = 0;
int g_pluginCalls = 0;

void builtinA(SupersonicScriptContext* ctx) {
    ++g_builtinCalls;
    ctx->rotation[1] += 1.0f;
}

void pluginA(SupersonicScriptContext* ctx) {
    ++g_pluginCalls;
    ctx->position[1] += 2.0f;
}

void pluginB(SupersonicScriptContext*) { ++g_pluginCalls; }

// The cursor a test script asks for, and what it reads back (S9: 14.4's constant).
int g_cursorAsked = SUPERSONIC_CURSOR_NORMAL;
int g_cursorRead = -1;
void cursorAsker(SupersonicScriptContext* ctx) {
    const SupersonicScriptInput* input = ctx->input;
    input->setCursorMode(input->opaque, g_cursorAsked);
    g_cursorRead = input->cursorMode(input->opaque);
}

// Asks the engine to change level, the way a trigger volume or a menu button
// would. The path is a local on purpose: the ABI promises it is copied, not
// retained, and a script handing over a stack string is the normal case.
void sceneSwitcher(SupersonicScriptContext* ctx) {
    char path[] = "assets/scenes/Level2.scene";
    if (ctx->world && ctx->world->loadScene) {
        ctx->world->loadScene(ctx->world->opaque, path);
    }
}

// The widgets block and ui->setVisible through a REGISTERED script on the real pass (ScriptEngine::Update fills the context): each entity hides itself, a toggle checks itself and a
// slider moves itself, and writes what it reads back into the plan.
struct SelfHidePlan {
    int checkedReadBack{0};      // calls that read the toggle's write back as checked
    int valueReadBack{0};        // calls that read the slider's write back as 0.75
    int changesReported{0};      // calls that were told of a change
    int ranWithWidgets{0};       // calls that were handed the widgets block at all
};
SelfHidePlan g_selfHide;

void selfHider(SupersonicScriptContext* ctx) {
    ctx->ui->setVisible(ctx->ui->opaque, ctx->entityId, 0);
    const SupersonicScriptWidgets* w = ctx->widgets;
    if (!w) return;
    ++g_selfHide.ranWithWidgets;
    w->setChecked(w->opaque, ctx->entityId, 1);
    w->setValue(w->opaque, ctx->entityId, 0.75f);
    if (w->isChecked(w->opaque, ctx->entityId)) ++g_selfHide.checkedReadBack;
    if (w->getValue(w->opaque, ctx->entityId) == 0.75f) ++g_selfHide.valueReadBack;
    if (w->wasChanged(w->opaque, ctx->entityId)) ++g_selfHide.changesReported;
}

// What a script that paces time asks for, per the three calls the time block has. The values are the test's.
float g_timeScaleAsked = 1.0f;
float g_hitStopAsked = 0.0f;
int g_holdAsked = 0;
void timeRequester(SupersonicScriptContext* ctx) {
    const SupersonicScriptTime* block = ctx->timeControl;
    block->setTimeScale(block->opaque, g_timeScaleAsked);
    block->requestHitStop(block->opaque, g_hitStopAsked);
    block->requestWorldHold(block->opaque, g_holdAsked);
}

bool contains(const std::vector<std::string>& names, const std::string& needle) {
    return std::find(names.begin(), names.end(), needle) != names.end();
}

} // namespace

static void testRegisterAndFind() {
    auto& registry = ScriptRegistry::Get();
    registry.Register("BuiltinA", &builtinA, ScriptRegistry::Origin::BuiltIn);

    const auto* entry = registry.Find("BuiltinA");
    CHECK(entry != nullptr);
    if (entry) {
        CHECK(entry->update == &builtinA);
        CHECK(entry->origin == ScriptRegistry::Origin::BuiltIn);
    }

    CHECK_MSG(registry.Find("NotRegistered") == nullptr,
              "an unknown script must resolve to nullptr, not a stale pointer");
}

static void testRejectsInvalidRegistrations() {
    auto& registry = ScriptRegistry::Get();
    const size_t before = registry.Names().size();

    registry.Register("", &builtinA, ScriptRegistry::Origin::BuiltIn);
    registry.Register("NullFn", nullptr, ScriptRegistry::Origin::BuiltIn);

    CHECK_EQ(registry.Names().size(), before);
    CHECK(registry.Find("NullFn") == nullptr);
}

static void testScriptIsInvokable() {
    auto& registry = ScriptRegistry::Get();
    registry.Register("BuiltinA", &builtinA, ScriptRegistry::Origin::BuiltIn);

    g_builtinCalls = 0;
    SupersonicScriptContext ctx{};
    ctx.deltaTime = 1.0f / 60.0f;

    const auto* entry = registry.Find("BuiltinA");
    CHECK(entry != nullptr);
    if (entry && entry->update) entry->update(&ctx);

    CHECK_EQ(g_builtinCalls, 1);
    CHECK_NEAR(ctx.rotation[1], 1.0f);
}

static void testUnloadRemovesOnlyPluginScripts() {
    auto& registry = ScriptRegistry::Get();

    registry.Register("BuiltinA", &builtinA, ScriptRegistry::Origin::BuiltIn);
    registry.Register("PluginA", &pluginA, ScriptRegistry::Origin::Plugin);
    registry.Register("PluginB", &pluginB, ScriptRegistry::Origin::Plugin);

    CHECK_EQ(registry.PluginScriptCount(), size_t{2});
    CHECK(contains(registry.Names(), "PluginA"));

    registry.UnregisterPluginScripts();

    // This is the invariant that keeps a reload from crashing.
    CHECK_EQ(registry.PluginScriptCount(), size_t{0});
    CHECK_MSG(registry.Find("PluginA") == nullptr, "plugin scripts must not survive an unload");
    CHECK_MSG(registry.Find("PluginB") == nullptr, "plugin scripts must not survive an unload");
    CHECK_MSG(registry.Find("BuiltinA") != nullptr, "built-ins must survive a plugin unload");
}

static void testAnEngineThatOpenedNoModuleUnregistersNothingWhenItGoes() {
    // S26 review. A SimulationHost that is refused for other input bindings throws from its constructor body, so the HotReloadEngine it holds is destroyed having opened nothing; and
    // unload() ran for it as for any engine and unregistered every plugin script of the PROCESS, the live host's world's included. The registry's plugin scripts belong to whoever
    // loaded the module they point into, so an engine that loaded none takes none.
    auto& registry = ScriptRegistry::Get();
    registry.Register("BuiltinA", &builtinA, ScriptRegistry::Origin::BuiltIn);
    registry.Register("PluginA", &pluginA, ScriptRegistry::Origin::Plugin);
    registry.Register("PluginB", &pluginB, ScriptRegistry::Origin::Plugin);
    CHECK_EQ(registry.PluginScriptCount(), size_t{2});
    {
        HotReloadEngine idle;   // nothing asked of it at all
        CHECK_MSG(!idle.IsLoaded(), "an engine that was asked for nothing has no module");
    }
    CHECK_MSG(registry.PluginScriptCount() == 2 && registry.Find("PluginA") != nullptr && registry.Find("PluginB") != nullptr,
              "an engine that was never asked to load anything leaves the process's plugin scripts alone when it is destroyed");
    {
        HotReloadEngine missing;   // asked, and there was no file: a start with built-in scripts only
        CHECK_MSG(!missing.LoadInPlace("tests/there_is_no_such_plugin.so") && !missing.IsLoaded(), "a plugin that is not there is not loaded");
    }
    CHECK_MSG(registry.PluginScriptCount() == 2 && registry.Find("PluginA") != nullptr,
              "and neither does one whose plugin was not there");
    registry.UnregisterPluginScripts();
    CHECK_MSG(registry.Find("BuiltinA") != nullptr, "(the built-ins are not the plugin's to begin with)");
}

static void testReRegistrationReplacesPointer() {
    // A reload registers the same names again, pointing into the new module.
    auto& registry = ScriptRegistry::Get();

    registry.Register("Reloadable", &pluginA, ScriptRegistry::Origin::Plugin);
    CHECK(registry.Find("Reloadable")->update == &pluginA);

    registry.UnregisterPluginScripts();
    registry.Register("Reloadable", &pluginB, ScriptRegistry::Origin::Plugin);

    const auto* entry = registry.Find("Reloadable");
    CHECK(entry != nullptr);
    if (entry) {
        CHECK_MSG(entry->update == &pluginB, "re-registration must point at the new function");
    }

    registry.UnregisterPluginScripts();
}

static void testNamesAreSorted() {
    auto& registry = ScriptRegistry::Get();
    registry.Register("Zeta", &builtinA, ScriptRegistry::Origin::BuiltIn);
    registry.Register("Alpha", &builtinA, ScriptRegistry::Origin::BuiltIn);

    const auto names = registry.Names();
    CHECK_MSG(std::is_sorted(names.begin(), names.end()),
              "the Inspector dropdown relies on a stable sorted order");
}

static void testApiVersionIsPinned() {
    // The engine refuses to load a plugin whose version differs; if this
    // constant changes, every plugin must be rebuilt. Version 2 added the input
    // accessors, which is exactly the kind of change the check exists to catch.
    // Version 8 added loadScene to the world block - a widening, but a plugin
    // built against 7 still has a world struct one pointer short, and the
    // engine would read past the end of it. Version 9 widened the INPUT block
    // the same way, with the mouse delta and the cursor mode, and version 10
    // the UI block, with reading a text field and hearing it submitted.
    //
    // Version 11 changed no struct at all, which is why it is the most
    // dangerous bump on this list. Scripts moved inside the fixed tick, so
    // deltaTime is now the tick length rather than the frame's, and
    // wasPressed answers about the tick rather than the frame. A plugin built
    // against 10 has a byte-identical layout and would load happily while
    // moving at the wrong speed - so the gate is doing the only thing that
    // could have caught it.
    //
    // Version 12 is the same kind of change and exists because 11 was applied
    // to half of a pair: wasPressed was rescoped to the tick and wasReleased
    // was left reading the frame, under a comment that said both had moved.
    // That is worse than either being wrong alone - a script that charges on
    // the press and fires on the release saw the press exactly once and the
    // release either never, because the key came up during a frame that ran no
    // tick, or three times, because the frame ran three. The lesson kept here
    // rather than in the fix: the bump list is the only place a plugin can be
    // told that a call it already compiles against now answers differently.
    //
    // Version 13 is the third of the same kind, and by now the pattern is the
    // point: every one of them moved one more input channel off the frame and
    // onto the tick, and each was found only by going looking for the next one.
    // This time it was ui->wasClicked, computed once per frame by the UI pass
    // and read inside the tick - so a frame running no tick dropped the click
    // and a frame running three did the button's action three times. One press
    // of Buy, three purchases, on whichever machine was a frame behind.
    //
    // Version 14 is the one major bump the plan allows for the whole script surface: every entity
    // parameter and result became a 64-bit SupersonicEntity (a stable id plus the scene's
    // generation), which changes the width of the slot - so the context's entityId moved from
    // offset 44 to 48, with reserved0 naming the four bytes between - and two more input channels
    // went onto the tick (the mouse delta and a text field's submit). From here the version is a
    // major and a minor: appends are minors, and test_scriptabi holds the pins for each.
    CHECK_EQ(SUPERSONIC_SCRIPT_API_VERSION, 14);
    CHECK_EQ(SUPERSONIC_SCRIPT_API_MINOR, 19);   // 14.19: the surface, hit zone, projectile, aim, ragdoll, decal and debug calls, after 14.18: HP13's animation graph block, after 14.17: HU4's setTextKey and setTextArg on the ui block, after 14.16: S19's globals block, after 14.15: S27's effects block, after 14.14: S16's camera block, after 14.13: X6's emitter block, after 14.12: S18's animation gameplay block, after 14.11: S14's widgets block, after 14.10: S12's padConnected, rumble and vibrate on the input block, after 14.9: S11's audio block, after 14.8: S2's character block, after 14.7: S3's raycastAll and overlap and X1's shapeCast, after S5's three world slots (14.6), S1's physics and world slots (14.5), S9's cursor constant (14.4), S8's random block (14.3), S7's time block (14.2) and S6's lookup and events (14.1)

    // The world block grew, so its size is pinned here too. This is the struct
    // most likely to be widened next, and a plugin whose copy is shorter than
    // the engine's is the exact failure the version gate exists to prevent.
    // Nine slots through 13; 14.0 appended entityValid, getPosition, getWorldPosition and
    // setPosition; 14.5 appended contactAtEx (S1); 14.6 appended spawnPrefabEx, setActive and isActive (S5).
    CHECK_EQ(sizeof(SupersonicScriptWorld), 17 * sizeof(void*));
    // The physics block: raycast and isGrounded as they were, S1's four after them (14.5), S3's raycastAll and overlap and X1's shapeCast (14.7), and the seven of 14.19 (surfaces and hit zones).
    CHECK_EQ(sizeof(SupersonicScriptPhysics), 17 * sizeof(void*));

    // The time block (14.2): three requests and the opaque, nothing a script could read pacing state from.
    CHECK_EQ(sizeof(SupersonicScriptTime), 4 * sizeof(void*));

    // The random block (14.3): four draws and the opaque, and no slot that takes a salt or a handle.
    CHECK_EQ(sizeof(SupersonicScriptRandom), 5 * sizeof(void*));

    // And the input and UI blocks, for the same reason and now for the same
    // history.
    CHECK_EQ(sizeof(SupersonicScriptInput), 11 * sizeof(void*));   // 8 through 14.9; 14.10 appended padConnected, rumble and vibrate
    CHECK_EQ(sizeof(SupersonicScriptUI), 10 * sizeof(void*));   // 8 through 14.16; 14.17 appended setTextKey and setTextArg
    // The widgets block (14.11): the opaque and eleven slots. It is a block of its own, so the ui block above did not grow for it.
    CHECK_EQ(sizeof(SupersonicScriptWidgets), 13 * sizeof(void*));   // 14.19 appended setNavigationOptions
    CHECK_EQ(sizeof(SupersonicNavigationOptions), size_t{12});
    // The animation gameplay block (14.12): the opaque and eleven slots (the review pass took out the three skeletal reads: a tick script must not read the frame clock), again a
    // block of its own, and the 32-byte event it reads into.
    CHECK_EQ(sizeof(SupersonicScriptAnimationEx), 12 * sizeof(void*));
    CHECK_EQ(sizeof(SupersonicAnimationEvent), size_t{32});
    // The emitter block (14.13): the opaque and five slots (play, pause, stop, clear, burst), a block of its own after the animation block.
    CHECK_EQ(sizeof(SupersonicScriptEmitter), 6 * sizeof(void*));
    // The camera block (14.14, S16): the opaque and four calls (shake, setTarget, setZoom, cut), a block of its own after the emitter block.
    CHECK_EQ(sizeof(SupersonicScriptCamera), 5 * sizeof(void*));
    // The effects block (14.15, S27): the opaque and two calls (playEffect, stopEffect), and 14.19's setOwner, a block of its own after the camera block, and the 32-byte record playEffect reads.
    CHECK_EQ(sizeof(SupersonicScriptEffects), 4 * sizeof(void*));
    CHECK_EQ(sizeof(SupersonicEffectParams), size_t{32});
    // The ragdoll block (14.19, HP8): the opaque and four calls, and the 44-byte record activate reads.
    CHECK_EQ(sizeof(SupersonicScriptRagdoll), 5 * sizeof(void*));
    CHECK_EQ(sizeof(SupersonicRagdollActivation), size_t{44});
    // The decals block (14.19, HP4): the opaque, place and setMaxDistance, and the 64-byte record place reads.
    CHECK_EQ(sizeof(SupersonicScriptDecals), 3 * sizeof(void*));
    CHECK_EQ(sizeof(SupersonicDecal), size_t{64});
    // The debug block (14.19, S22a): the opaque, five shapes and the depth switch.
    CHECK_EQ(sizeof(SupersonicScriptDebug), 7 * sizeof(void*));

    // Context layout is part of the ABI. Offsets rather than a total size: the
    // total moves with padding on a different platform, while an offset that
    // shifts means a plugin built against the old header reads the wrong field.
    CHECK_EQ(offsetof(SupersonicScriptContext, deltaTime), size_t{0});
    CHECK_EQ(offsetof(SupersonicScriptContext, position), sizeof(float) * 2);
    CHECK_EQ(offsetof(SupersonicScriptContext, reserved0), sizeof(float) * 11);   // where entityId was
    CHECK_EQ(offsetof(SupersonicScriptContext, entityId), sizeof(float) * 12);    // and where it is
    CHECK_MSG(offsetof(SupersonicScriptContext, input) >=
                  sizeof(float) * 12 + sizeof(SupersonicEntity),
              "the input pointer must follow entityId, not displace it");

    // The accessors are function pointers into the ENGINE, so a plugin reload
    // cannot dangle them. Their presence is the ABI contract.
    SupersonicScriptInput api{};
    CHECK_MSG(api.isDown == nullptr && api.axis == nullptr,
              "a zero-initialised input block must be inert, not garbage");
    CHECK_MSG(api.mouseDelta == nullptr && api.setCursorMode == nullptr &&
                  api.cursorMode == nullptr,
              "including the accessors a mouse-look script needs");
    CHECK_MSG(api.padConnected == nullptr && api.rumble == nullptr && api.vibrate == nullptr,
              "and the three pad calls 14.10 appended");

    // The cursor constants are part of the ABI, not decoration: a plugin passes
    // one of these integers across and the engine switches on it, so a renumber
    // would silently change what a script asked for.
    CHECK_EQ(SUPERSONIC_CURSOR_NORMAL, 0);
    CHECK_EQ(SUPERSONIC_CURSOR_HIDDEN, 1);
    CHECK_EQ(SUPERSONIC_CURSOR_LOCKED, 2);
    CHECK_EQ(SUPERSONIC_CURSOR_CONFINED, 3);   // 14.4 (S9): the visible, fenced pointer

    SupersonicScriptPhysics physics{};
    CHECK_MSG(physics.raycast == nullptr && physics.isGrounded == nullptr &&
                  physics.raycastEx == nullptr && physics.isGroundedEx == nullptr &&
                  physics.layerMask == nullptr && physics.ignoreCollision == nullptr &&
                  physics.raycastAll == nullptr && physics.overlap == nullptr && physics.shapeCast == nullptr,
              "and so must the physics block");

    SupersonicScriptAnimation animation{};
    CHECK_MSG(animation.play == nullptr && animation.isPlaying == nullptr,
              "and so must the animation block");

    SupersonicScriptUI ui{};
    CHECK_MSG(ui.wasClicked == nullptr && ui.setText == nullptr,
              "and so must the UI block");
    CHECK_MSG(offsetof(SupersonicScriptContext, ui) >
                  offsetof(SupersonicScriptContext, animation),
              "ui follows animation; reordering would silently swap them for a "
              "plugin built against the older header");
    CHECK_MSG(offsetof(SupersonicScriptContext, animation) >
                  offsetof(SupersonicScriptContext, physics),
              "animation follows physics; reordering would silently swap them "
              "for a plugin built against the older header");
    CHECK_MSG(offsetof(SupersonicScriptContext, physics) >
                  offsetof(SupersonicScriptContext, input),
              "physics follows input; reordering would silently swap them for a "
              "plugin built against the older header");
}

static void testParametersAreAuthoredPerEntityAndStateSurvives() {
    // Before this, a script was the same script everywhere it was used: two
    // crates could not patrol at different speeds without being two scripts, or
    // one script reading a component the flat ABI does not carry.
    entt::registry registry;

    const auto fast = registry.create();
    registry.emplace<TransformComponent>(fast);
    auto& fastScript = registry.emplace<ScriptComponent>(fast);
    fastScript.scriptName = "RotatorScript";
    fastScript.parameters.emplace_back("speed", 4.0f);

    const auto slow = registry.create();
    registry.emplace<TransformComponent>(slow);
    auto& slowScript = registry.emplace<ScriptComponent>(slow);
    slowScript.scriptName = "RotatorScript";
    slowScript.parameters.emplace_back("speed", 0.5f);

    // Same name, two entities, two values - which is the whole feature.
    CHECK_NEAR(registry.get<ScriptComponent>(fast).parameters[0].second, 4.0f);
    CHECK_NEAR(registry.get<ScriptComponent>(slow).parameters[0].second, 0.5f);

    // State is separate storage and starts empty.
    CHECK(registry.get<ScriptComponent>(fast).state.empty());
}

static void testParametersRoundTripAndStateDoesNot() {
    // Parameters are authored data and must survive a save. state must NOT: it
    // is where a script has got to, not how it was set up, and persisting it
    // would make a scene depend on how long the game had been running when it
    // was saved.
    entt::registry source;
    const auto entity = source.create();
    source.emplace<TagComponent>(entity, "Patroller");
    source.emplace<TransformComponent>(entity);
    auto& script = source.emplace<ScriptComponent>(entity);
    script.scriptName = "PatrolScript";
    script.parameters.emplace_back("speed", 2.5f);
    script.parameters.emplace_back("radius", 7.25f);
    script.state.emplace_back("phase", 123.0f);

    std::ostringstream out;
    ComponentCodec::Write(source, entity, out, "  ");
        // Write ends with "HasRenderable" and NO trailing comma, so the object
    // closes directly. An earlier version of this test appended a sentinel
    // key to absorb a comma that is not there, which produced two values
    // with no separator between them.
    const std::string text = "{" + out.str() + "}";

    Json::Value node;
    std::string error;
    const bool parsed = Json::Parse(text, node, error);
    if (!parsed) std::printf("TEXT WAS:\n%s\nERROR: [%s]\n", text.c_str(), error.c_str());
    CHECK_MSG(parsed, "the codec must emit valid JSON: " + error);
    if (!parsed) return;

    entt::registry loaded;
    const auto target = loaded.create();
    ComponentCodec::Read(loaded, target, node);

    CHECK(loaded.all_of<ScriptComponent>(target));
    if (!loaded.all_of<ScriptComponent>(target)) return;
    const auto& restored = loaded.get<ScriptComponent>(target);
    CHECK(restored.scriptName == "PatrolScript");
    CHECK_EQ(restored.parameters.size(), size_t{2});

    float speed = 0.0f, radius = 0.0f;
    for (const auto& [name, value] : restored.parameters) {
        if (name == "speed") speed = value;
        if (name == "radius") radius = value;
    }
    CHECK_NEAR(speed, 2.5f);
    CHECK_NEAR(radius, 7.25f);

    CHECK_MSG(restored.state.empty(), "runtime state must not be serialised");
}

// A script could not change the level. SceneManager was a private member of
// EditorLayer, EngineLayer is handed only the registry, and the ABI's world
// block had no scene entry - so a packaged game was exactly one scene for the
// whole of its life, whatever the manifest happened to name.
//
// Pinned here rather than in test_scenemanager because the property is that the
// request survives the whole path: through the C ABI, out of a script running
// inside a view over the registry, and into the deferred queue - WITHOUT the
// load happening while that view is still being walked.
static void testAScriptCanAskForAnotherScene() {
    // Registered as a Plugin so UnregisterPluginScripts can take it back out
    // again - there is deliberately no way to unregister a built-in.
    ScriptRegistry::Get().Register("SceneSwitcher", sceneSwitcher,
                                   ScriptRegistry::Origin::Plugin);

    entt::registry registry;
    SceneManager scenes;
    registry.ctx().insert_or_assign<SceneManager*>(&scenes);

    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& script = registry.emplace<ScriptComponent>(entity);
    script.scriptName = "SceneSwitcher";
    script.isEnabled = true;

    CHECK_MSG(!scenes.HasPending(), "nothing is queued before the script runs");

    ScriptEngine::Update(registry, 1.0f / 60.0f);

    CHECK_MSG(scenes.HasPending(), "loadScene must queue a load");
    CHECK_MSG(registry.valid(entity),
              "and must NOT have cleared the registry the script is running inside");

    // The deferred half. Only now does anything happen to the scene, and this
    // load fails because the file does not exist - which must leave the open
    // scene alone rather than emptying it.
    SerializationResult result{};
    CHECK(scenes.ApplyPending(registry, result));
    CHECK_MSG(!result.ok, "a scene that is not on disk cannot load");
    CHECK_MSG(registry.valid(entity), "a failed load keeps the scene that was open");
    CHECK(scenes.CurrentPath() == SceneManager::kDefaultScene);

    ScriptRegistry::Get().UnregisterPluginScripts();
}

// The card's defect: ui->setVisible reached a text, a panel and a button and ignored every other element. A registered script on each of the others, run through the real pass (which
// also proves the pass hands a script the widgets block: ctx->widgets is not null), hides its own element, and its own write to a toggle or a slider is read back and is not
// reported to it as a change.
static void testARegisteredScriptHidesEveryKindOfElementAndReadsItsOwnWidgetWrite() {
    ScriptRegistry::Get().Register("SelfHider", selfHider, ScriptRegistry::Origin::Plugin);

    entt::registry registry;
    const auto addScripted = [&](auto&& addElement) {
        const auto entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        addElement(entity);
        auto& script = registry.emplace<ScriptComponent>(entity);
        script.scriptName = "SelfHider";
        script.isEnabled = true;
        return entity;
    };
    const auto field = addScripted([&](entt::entity e) { registry.emplace<UITextFieldComponent>(e); });
    const auto image = addScripted([&](entt::entity e) { registry.emplace<UIImageComponent>(e); });
    const auto shape = addScripted([&](entt::entity e) { registry.emplace<UIShapeComponent>(e); });
    const auto stack = addScripted([&](entt::entity e) { registry.emplace<UIStackComponent>(e); });
    const auto toggle = addScripted([&](entt::entity e) { registry.emplace<UIToggleComponent>(e); });
    const auto slider = addScripted([&](entt::entity e) { registry.emplace<UISliderComponent>(e); });
    g_selfHide = SelfHidePlan{};

    ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(!registry.get<UITextFieldComponent>(field).visible, "a script hides a text field");
    CHECK_MSG(!registry.get<UIImageComponent>(image).visible, "an image");
    CHECK_MSG(!registry.get<UIShapeComponent>(shape).visible, "a shape");
    CHECK_MSG(!registry.get<UIStackComponent>(stack).visible, "a stack");
    CHECK_MSG(!registry.get<UIToggleComponent>(toggle).visible && !registry.get<UISliderComponent>(slider).visible, "and a toggle and a slider");
    CHECK_MSG(registry.get<UIToggleComponent>(toggle).checked, "the script's own write to the toggle stands");
    CHECK_MSG(!registry.get<UIToggleComponent>(toggle).changedThisTick && !registry.get<UIToggleComponent>(toggle).changedPending,
              "and is not a change the player made: nothing is latched, so the script is never told about its own write");
    CHECK_MSG(registry.get<UISliderComponent>(slider).value == 0.75f && !registry.get<UISliderComponent>(slider).changedThisTick && !registry.get<UISliderComponent>(slider).changedPending,
              "likewise the slider's: written, not latched");
    CHECK_EQ(g_selfHide.ranWithWidgets, 6);   // every one of the six scripts was handed the block by the real pass
    CHECK_MSG(g_selfHide.checkedReadBack == 1 && g_selfHide.valueReadBack == 1, "each script read its own write back on the same call");
    CHECK_MSG(g_selfHide.changesReported == 0, "and none was told of its own write as a change");

    ScriptRegistry::Get().UnregisterPluginScripts();
}

// A script's three requests on the game's pacing dial (core/TimeControl.hpp), through the real ABI block and the
// real dial, under the card's rule: a script can only make requests that expire by themselves. So the scale is
// held to [1/16, 16] (never 0: nothing in a tick could undo it), a hit-stop is real seconds and the longer wins,
// and a hold is a count of ticks the engine pays down, accepted only inside a tick - which the pacer marks in
// the app, and this test marks by hand.
static void testAScriptSetsTheTimeScaleAndRequestsAHitStopAndAHold() {
    ScriptRegistry::Get().Register("TimeRequester", timeRequester, ScriptRegistry::Origin::Plugin);

    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& script = registry.emplace<ScriptComponent>(entity);
    script.scriptName = "TimeRequester";
    script.isEnabled = true;
    TimeControl& dial = TimeControl::Get(registry);
    dial.inTick = true;

    const auto run = [&](float scale, float hitStop, int hold) {
        g_timeScaleAsked = scale;
        g_hitStopAsked = hitStop;
        g_holdAsked = hold;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
    };

    run(0.5f, 0.1f, 3);
    CHECK_NEAR(dial.scale, 0.5f);
    CHECK_NEAR(dial.hitStopRemaining, 0.1f);
    CHECK_EQ(dial.holdTicksRemaining, uint32_t{3});
    CHECK_MSG(!dial.paused && !dial.worldHeld, "and a script has no way to pause or to hold indefinitely");

    // The scale: never 0 from a script, never past the top, and what is not a number or is negative is not a
    // request. The floor holds outside a tick too: a driver that runs scripts and does not mark the tick (the
    // pacer does) must not be able to stop time through a script.
    run(0.0f, 0.0f, 0);
    CHECK_NEAR(dial.scale, TimeControl::kMinTickScale);
    dial.inTick = false;
    run(1.0f, 0.0f, 0);
    run(0.0f, 0.0f, 0);
    CHECK_NEAR(dial.scale, TimeControl::kMinTickScale);
    run(0.01f, 0.0f, 0);
    CHECK_NEAR(dial.scale, TimeControl::kMinTickScale);
    dial.inTick = true;
    run(1000.0f, 0.0f, 0);
    CHECK_NEAR(dial.scale, TimeControl::kMaxScale);
    run(2.0f, 0.0f, 0);
    run(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0);
    CHECK_NEAR(dial.scale, 2.0f);
    run(-1.0f, 0.0f, 0);
    CHECK_NEAR(dial.scale, 2.0f);
    run(1.0f, 0.0f, 0);

    // The hit-stop: the longer wins, and a request that is not a positive number is nothing; the top is 10 s.
    run(1.0f, 0.05f, 0);
    CHECK_NEAR(dial.hitStopRemaining, 0.1f);
    run(1.0f, 0.2f, 0);
    CHECK_NEAR(dial.hitStopRemaining, 0.2f);
    run(1.0f, std::numeric_limits<float>::quiet_NaN(), 0);
    run(1.0f, -3.0f, 0);
    CHECK_NEAR(dial.hitStopRemaining, 0.2f);
    run(1.0f, 500.0f, 0);
    CHECK_NEAR(dial.hitStopRemaining, TimeControl::kMaxHitStopSeconds);

    // The hold: the larger count wins, none or a negative is nothing, and the top is an hour at 60 Hz.
    run(1.0f, 0.0f, 2);
    CHECK_EQ(dial.holdTicksRemaining, uint32_t{3});
    run(1.0f, 0.0f, -5);
    CHECK_EQ(dial.holdTicksRemaining, uint32_t{3});
    run(1.0f, 0.0f, 1000000);
    CHECK_EQ(dial.holdTicksRemaining, TimeControl::kMaxHoldTicks);
    CHECK_EQ(dial.refusedRequests, uint32_t{0});

    // A hold is refused outside a tick, and counted, even from a script: a driver that runs scripts and does
    // not mark the tick (the pacer does) gets the refusal and not a hold.
    dial.holdTicksRemaining = 0;
    dial.inTick = false;
    run(1.0f, 0.0f, 5);
    CHECK_EQ(dial.holdTicksRemaining, uint32_t{0});
    CHECK_EQ(dial.refusedRequests, uint32_t{1});

    ScriptRegistry::Get().UnregisterPluginScripts();
}

// What a script that draws numbers saw, and drew from where: the draws a script makes through the block's four calls.
std::vector<float> g_jitterSeen;
std::vector<float> g_windSeen;
int g_dieSeen = 0;
void randomDrawer(SupersonicScriptContext* ctx) {
    const SupersonicScriptRandom* rng = ctx->rng;
    g_jitterSeen.push_back(rng->unit(rng->opaque, "jitter", 1));
    g_windSeen.push_back(rng->range(rng->opaque, "wind", 0, -1.0f, 1.0f));
    g_dieSeen = rng->intRange(rng->opaque, "die", 1, 1, 6);
    ctx->position[0] += rng->unit(rng->opaque, "jitter", 1);
}

static void testAScriptDrawsThroughTheAbiAndTheHashSeesIt() {
    ScriptRegistry::Get().Register("RandomDrawer", randomDrawer, ScriptRegistry::Origin::Plugin);
    g_jitterSeen.clear();
    g_windSeen.clear();

    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<ScriptComponent>(entity).scriptName = "RandomDrawer";

    const uint64_t quiet = StateHash::Compute(registry);
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    ScriptEngine::Update(registry, 1.0f / 60.0f);

    // The script was handed an id (it holds a token), and the engine keyed its own stream by it.
    const uint64_t salt = RandomService::EntitySalt(registry, entity);
    CHECK_MSG(EntityIds::Of(registry, entity) != EntityIds::kNone && salt == EntityIds::Of(registry, entity),
              "the scripted entity has an id and its salt is the id");

    // The sequence a script got from ctx->rng is the sequence the engine's service gives that stream: the same
    // draws, in the same order, from the same seed. Per call of the script: jitter (own), wind (shared), the die
    // (own), then jitter again for the position - so two draws of "jitter" a tick.
    RandomService reference;
    bool match = g_jitterSeen.size() == 2 && g_windSeen.size() == 2;
    for (int tick = 0; match && tick < 2; ++tick) {
        match = g_jitterSeen[static_cast<size_t>(tick)] == reference.Stream("jitter", salt).Unit() &&
                g_windSeen[static_cast<size_t>(tick)] == reference.Stream("wind").Range(-1.0f, 1.0f);
        reference.Stream("die", salt).IntRange(1, 6);
        reference.Stream("jitter", salt).Unit();   // the second jitter draw of the tick, for the position
    }
    CHECK_MSG(match, "a script gets, from ctx->rng, what the engine's stream gives: per entity with the flag, shared without");
    CHECK_MSG(g_dieSeen >= 1 && g_dieSeen <= 6, "an integer range stays in range through the ABI");

    // Every draw moved a stream, and the streams are in the hash: reset them and the same world hashes differently.
    CHECK_MSG(RandomService::Get(registry).StreamCount() == 3, "the shared wind and the entity's own jitter and die");
    const uint64_t drawn = StateHash::Compute(registry);
    RandomService::Get(registry).ResetStreams();
    CHECK_MSG(StateHash::Compute(registry) != drawn, "the hash sees the streams a script drew from");
    CHECK_MSG(drawn != quiet, "and a world that has run a drawing script is not the world before it");

    // The world is reproducible: the same script over the same world draws the same numbers and hashes the same.
    g_jitterSeen.clear();
    entt::registry again;
    const entt::entity second = again.create();
    again.emplace<TransformComponent>(second);
    again.emplace<ScriptComponent>(second).scriptName = "RandomDrawer";
    ScriptEngine::Update(again, 1.0f / 60.0f);
    ScriptEngine::Update(again, 1.0f / 60.0f);
    CHECK_MSG(StateHash::Compute(again) == drawn, "a second registry running the same script hashes to the same state");

    ScriptRegistry::Get().UnregisterPluginScripts();
}

// Without a SceneManager published - a test, or any registry nobody is driving
// a frame loop over - asking for a scene must do nothing rather than crash.
static void testLoadSceneWithoutAManagerIsHarmless() {
    // Registered as a Plugin so UnregisterPluginScripts can take it back out
    // again - there is deliberately no way to unregister a built-in.
    ScriptRegistry::Get().Register("SceneSwitcher", sceneSwitcher,
                                   ScriptRegistry::Origin::Plugin);

    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& script = registry.emplace<ScriptComponent>(entity);
    script.scriptName = "SceneSwitcher";
    script.isEnabled = true;

    ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(registry.valid(entity), "no manager, no load, no crash");

    ScriptRegistry::Get().UnregisterPluginScripts();
}

// 14.4 (S9): a script may ask for the Confined pointer, the visible one fenced inside the window. The constant is 3, the engine
// maps it to CursorMode::Confined, and the answer a script reads back (cursorMode) is the EFFECTIVE mode as for the others: 3
// while it is in force, and 0 while the host or the window's focus vetoes it, with the request kept for when it is lifted. A
// number the engine does not know is ignored, as it always was, which is what keeps a plugin built against a newer header from
// turning into a different mode.
static void testAScriptCanAskForTheConfinedPointer() {
    ScriptRegistry::Get().Register("CursorAsker", cursorAsker, ScriptRegistry::Origin::Plugin);

    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& script = registry.emplace<ScriptComponent>(entity);
    script.scriptName = "CursorAsker";
    script.isEnabled = true;

    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);

    g_cursorAsked = SUPERSONIC_CURSOR_CONFINED;
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(Input::RequestedCursorMode() == CursorMode::Confined, "a script's request for 3 is the Confined pointer");
    CHECK_MSG(g_cursorRead == SUPERSONIC_CURSOR_CONFINED, "and with the window focused and no veto it reads back 3: " + std::to_string(g_cursorRead));

    // The host holds the pointer (the editor between plays): the request stays, the answer is Normal.
    Input::SuppressCursorCapture(true);
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(Input::RequestedCursorMode() == CursorMode::Confined && g_cursorRead == SUPERSONIC_CURSOR_NORMAL,
              "under the host's veto a script reads 0 and the request is kept: " + std::to_string(g_cursorRead));
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(false);
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(g_cursorRead == SUPERSONIC_CURSOR_NORMAL, "and so does a window without focus");
    Input::SetWindowFocused(true);

    // Each of the others still maps as it did, and a number nobody knows changes nothing.
    for (const int mode : {SUPERSONIC_CURSOR_HIDDEN, SUPERSONIC_CURSOR_LOCKED, SUPERSONIC_CURSOR_NORMAL}) {
        g_cursorAsked = mode;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_MSG(g_cursorRead == mode, "mode " + std::to_string(mode) + " reads back as itself: " + std::to_string(g_cursorRead));
    }
    g_cursorAsked = SUPERSONIC_CURSOR_CONFINED;
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    g_cursorAsked = 4;
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(Input::RequestedCursorMode() == CursorMode::Confined, "an unknown number is ignored and leaves the pointer as it was");

    Input::SetCursorMode(CursorMode::Normal);
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// What the 14.5 probe script saw, filled by the script and read by the test: every answer of every new slot, beside the same question put to the C++ query.
struct AbiFiveSeen {
    // contactAtEx
    int contact{-1};
    SupersonicEntity other{0};
    float normal[3]{9.0f, 9.0f, 9.0f};
    int phase{-1};
    int isTrigger{-1};
    float point[3]{9.0f, 9.0f, 9.0f};
    float impulse{-1.0f};
    float approach{-1.0f};
    int oldContact{-1};
    int oldNormalMatches{-1};
    float hitNormal[3]{9.0f, 9.0f, 9.0f};
    int nullOriginHit{-1};
    int nullDirectionHit{-1};
    int nullPositionGrounded{-1};
    int pastTheEnd{-1};
    int negativeIndex{-1};
    int noEntity{-1};
    int staleEntity{-1};
    int nullOutputsOk{-1};
    // raycast and raycastEx from above the stack
    int oldHit{-1};
    SupersonicEntity oldEntity{0};
    int allHit{-1};
    SupersonicEntity allEntity{0};
    int maskedHit{-1};
    SupersonicEntity maskedEntity{0};
    int noneHit{-1};
    int triggerHit{-1};
    SupersonicEntity triggerEntity{0};
    float triggerDistance{-1.0f};
    // isGrounded
    int oldGrounded{-1};
    int maskedGrounded{-1};
    int noneGrounded{-1};
    // layerMask
    unsigned int player{99};
    unsigned int enemy{99};
    unsigned int unknown{99};
    unsigned int unknownAgain{99};
    unsigned int empty{99};
    unsigned int nullName{99};
    // ignoreCollision
    int ignoredLive{-1};
    int ignoredSelf{-1};
    int ignoredNone{-1};
    int ignoredStale{-1};
    int lifted{-1};
    int liftedAgain{-1};
    SupersonicEntity liveC{0};
    SupersonicEntity liveA{0};
    SupersonicEntity liveB{0};
    SupersonicEntity stale{0};
};
AbiFiveSeen g_five;

void abiFiveProbe(SupersonicScriptContext* ctx) {
    const SupersonicScriptWorld* world = ctx->world;
    const SupersonicScriptPhysics* physics = ctx->physics;
    AbiFiveSeen& seen = g_five;

    seen.contact = world->contactAtEx(world->opaque, ctx->entityId, 0, &seen.other, seen.normal, &seen.phase, &seen.isTrigger, seen.point, &seen.impulse, &seen.approach);
    float oldNormal[3] = {9.0f, 9.0f, 9.0f};
    int oldPhase = -1;
    seen.oldContact = world->contactAt(world->opaque, ctx->entityId, 0, nullptr, oldNormal, &oldPhase, nullptr);
    seen.oldNormalMatches = oldNormal[0] == seen.normal[0] && oldNormal[1] == seen.normal[1] && oldNormal[2] == seen.normal[2] && oldPhase == seen.phase ? 1 : 0;
    seen.nullOutputsOk = world->contactAtEx(world->opaque, ctx->entityId, 0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);

    const float origin[3] = {0.0f, 6.0f, 0.0f};
    const float down[3] = {0.0f, -1.0f, 0.0f};
    float point[3];
    float normal[3];
    float distance = 0.0f;
    seen.oldHit = physics->raycast(physics->opaque, origin, down, 50.0f, ctx->entityId, point, normal, &distance, &seen.oldEntity);
    seen.allHit = physics->raycastEx(physics->opaque, origin, down, 50.0f, ctx->entityId, 0xFFFFFFFFu, 0, point, normal, &distance, &seen.allEntity);
    seen.maskedHit = physics->raycastEx(physics->opaque, origin, down, 50.0f, ctx->entityId, ~4u, 0, point, normal, &distance, &seen.maskedEntity);
    seen.noneHit = physics->raycastEx(physics->opaque, origin, down, 50.0f, ctx->entityId, 0u, 1, point, normal, &distance, nullptr);
    // The normal is read from a sentinel, so a slot that forgot to write it cannot borrow the value an earlier call left in the array.
    normal[0] = normal[1] = normal[2] = 9.0f;
    seen.triggerHit = physics->raycastEx(physics->opaque, origin, down, 50.0f, ctx->entityId, 0xFFFFFFFFu, 1, point, normal, &seen.triggerDistance, &seen.triggerEntity);

    const float feet[3] = {0.0f, 3.6f, 0.0f};   // 0.1 above the solid box's top face
    seen.oldGrounded = physics->isGrounded(physics->opaque, feet, 0.3f, ctx->entityId);
    seen.maskedGrounded = physics->isGroundedEx(physics->opaque, feet, 0.3f, ctx->entityId, ~4u);
    seen.noneGrounded = physics->isGroundedEx(physics->opaque, feet, 0.3f, ctx->entityId, 0u);

    // The hit's normal and the refusals: a null origin or position, an index out of range, a negative one, the token 0 and a token that names nothing answer 0 and write nothing.
    seen.hitNormal[0] = normal[0]; seen.hitNormal[1] = normal[1]; seen.hitNormal[2] = normal[2];
    seen.nullOriginHit = physics->raycastEx(physics->opaque, nullptr, down, 50.0f, 0, 0xFFFFFFFFu, 0, nullptr, nullptr, nullptr, nullptr);
    seen.nullDirectionHit = physics->raycastEx(physics->opaque, origin, nullptr, 50.0f, 0, 0xFFFFFFFFu, 0, nullptr, nullptr, nullptr, nullptr);
    seen.nullPositionGrounded = physics->isGroundedEx(physics->opaque, nullptr, 0.3f, 0, 0xFFFFFFFFu);
    seen.pastTheEnd = world->contactAtEx(world->opaque, ctx->entityId, 7, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    seen.negativeIndex = world->contactAtEx(world->opaque, ctx->entityId, -1, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    seen.noEntity = world->contactAtEx(world->opaque, 0, 0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    seen.staleEntity = world->contactAtEx(world->opaque, seen.stale, 0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);

    seen.player = physics->layerMask(physics->opaque, "Player");
    seen.enemy = physics->layerMask(physics->opaque, "Enemy");
    seen.unknown = physics->layerMask(physics->opaque, "Nobody");
    seen.unknownAgain = physics->layerMask(physics->opaque, "Nobody");
    seen.empty = physics->layerMask(physics->opaque, "");
    seen.nullName = physics->layerMask(physics->opaque, nullptr);

    seen.ignoredLive = physics->ignoreCollision(physics->opaque, seen.liveA, seen.liveB, 1);
    // A pair asked for and then lifted again (ignore = 0): the flag is honoured, and the call answers 1 for a pair that was already apart too.
    physics->ignoreCollision(physics->opaque, seen.liveB, seen.liveC, 1);
    seen.lifted = physics->ignoreCollision(physics->opaque, seen.liveC, seen.liveB, 0);
    seen.liftedAgain = physics->ignoreCollision(physics->opaque, seen.liveC, seen.liveB, 0);
    seen.ignoredSelf = physics->ignoreCollision(physics->opaque, seen.liveA, seen.liveA, 1);
    seen.ignoredNone = physics->ignoreCollision(physics->opaque, 0, seen.liveB, 1);
    seen.ignoredStale = physics->ignoreCollision(physics->opaque, seen.stale, seen.liveB, 1);
}

// 14.5 (S1): the new slots, driven the way a plugin drives them, and held to the C++ queries they stand for.
static void testAScriptReadsContactDetailAndFiltersRays() {
    CHECK_EQ(SUPERSONIC_SCRIPT_API_VERSION, 14);
    ScriptRegistry::Get().Register("AbiFiveProbe", abiFiveProbe, ScriptRegistry::Origin::Plugin);

    entt::registry registry;
    EntityIds::Attach(registry);
    PhysicsSettings settings;
    settings.layerNames = {"Default", "Player", "", "Enemy"};
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));

    const auto makeStatic = [&](glm::vec3 position, glm::vec3 scale, uint32_t layer, bool trigger) {
        const auto entity = registry.create();
        registry.emplace<TransformComponent>(entity).position = position;
        registry.get<TransformComponent>(entity).scale = scale;
        auto& box = registry.emplace<BoxColliderComponent>(entity);
        box.layer = layer;
        box.isTrigger = trigger;
        EntityIds::Assign(registry, entity);
        return entity;
    };
    // Down the ray from y = 6: a trigger volume at y = 5 (top 5.5), a solid box of layer bit 2 (mask 4) at y = 3 (top 3.5), the floor (layer 1) at y = -0.5 (top 0).
    const auto zone = makeStatic(glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(2.0f, 1.0f, 2.0f), 1u, true);
    const auto crate = makeStatic(glm::vec3(0.0f, 3.0f, 0.0f), glm::vec3(2.0f, 1.0f, 2.0f), 4u, false);
    const auto floor = makeStatic(glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f), 1u, false);

    // The scripted entity: far from the ray, with a contact of its own handed to the tracker (a trigger overlap with the crate, with every field of the detail set).
    const auto probe = registry.create();
    registry.emplace<TransformComponent>(probe).position = glm::vec3(50.0f, 0.0f, 0.0f);
    auto& scripted = registry.emplace<ScriptComponent>(probe);
    scripted.scriptName = "AbiFiveProbe";
    scripted.isEnabled = true;
    EntityIds::Assign(registry, probe);

    const auto liveA = registry.create();
    const auto liveB = registry.create();
    const auto liveC = registry.create();
    const auto gone = registry.create();
    for (const auto entity : {liveA, liveB, liveC, gone}) {
        registry.emplace<TransformComponent>(entity);
        EntityIds::Assign(registry, entity);
    }
    g_five = AbiFiveSeen{};
    g_five.liveA = ScriptEngine::TokenOf(registry, liveA);
    g_five.liveB = ScriptEngine::TokenOf(registry, liveB);
    g_five.liveC = ScriptEngine::TokenOf(registry, liveC);
    g_five.stale = ScriptEngine::TokenOf(registry, gone);
    registry.destroy(gone);
    CHECK_MSG(g_five.liveA != 0 && g_five.liveB != 0 && g_five.stale != 0, "the premise: three tokens");

    ContactTracker tracker;
    registry.ctx().insert_or_assign<ContactTracker*>(&tracker);
    PhysicsSystem::Contact contact;
    contact.a = probe;
    contact.b = crate;
    contact.normal = glm::vec3(0.0f, 1.0f, 0.0f);
    contact.isTrigger = true;
    contact.point = glm::vec3(1.0f, 2.0f, 3.0f);
    contact.impulse = 4.5f;
    contact.approachSpeed = 6.5f;
    tracker.Update({contact});

    ScriptEngine::Update(registry, 1.0f / 60.0f);
    const AbiFiveSeen first = g_five;
    // The same script a second time with no tracker in the registry at all: contactAtEx answers 0 and writes nothing (the last field read below).
    registry.ctx().erase<ContactTracker*>();
    g_five = AbiFiveSeen{};
    g_five.liveA = first.liveA; g_five.liveB = first.liveB; g_five.liveC = first.liveC; g_five.stale = first.stale;
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    const int withoutTracker = g_five.contact;
    g_five = first;
    ScriptRegistry::Get().UnregisterPluginScripts();
    const AbiFiveSeen& seen = g_five;
    CHECK_MSG(withoutTracker == 0, "with no tracker in the registry contactAtEx answers 0: " + std::to_string(withoutTracker));

    // contactAtEx: every field the tracker holds, and the old contactAt still answers.
    CHECK_MSG(seen.contact == 1 && seen.oldContact == 1 && seen.nullOutputsOk == 1, "the contact is there for contactAt and contactAtEx, and every out pointer is optional");
    CHECK_MSG(seen.oldNormalMatches == 1, "and the old contactAt answers the normal and the phase contactAtEx does (it is the same function, and its normal is not overwritten by a point)");
    CHECK_MSG(seen.other == ScriptEngine::TokenOf(registry, crate), "the partner is a token");
    CHECK_MSG(seen.phase == 0 && seen.isTrigger == 1, "an Enter, and a trigger");
    CHECK_MSG(seen.normal[0] == 0.0f && seen.normal[1] == 1.0f && seen.normal[2] == 0.0f, "the normal is the contact's (the asker is the first half of the pair; the second half reads it flipped)");
    CHECK_MSG(seen.point[0] == 1.0f && seen.point[1] == 2.0f && seen.point[2] == 3.0f, "where it touched");
    CHECK_MSG(seen.impulse == 4.5f && seen.approach == 6.5f, "how hard and how fast");

    // Rays: raycastEx with every layer and triggers off is raycast, to the entity; a mask that leaves out the crate's layer skips it; a mask of 0 hits nothing; triggers on
    // hits the volume first. Each matches the C++ query.
    const PhysicsSystem::RayHit viaCpp = PhysicsSystem::Raycast(registry, glm::vec3(0.0f, 6.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 50.0f, probe, false, 0xFFFFFFFFu);
    const PhysicsSystem::RayHit viaCppMasked = PhysicsSystem::Raycast(registry, glm::vec3(0.0f, 6.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 50.0f, probe, false, ~4u);
    const PhysicsSystem::RayHit viaCppTriggers = PhysicsSystem::Raycast(registry, glm::vec3(0.0f, 6.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 50.0f, probe, true, 0xFFFFFFFFu);
    CHECK_MSG(viaCpp.hit && viaCpp.entity == crate && viaCppMasked.hit && viaCppMasked.entity == floor && viaCppTriggers.hit && viaCppTriggers.entity == zone,
              "the premise: the C++ queries see the crate, then the floor under a mask, then the trigger first");
    CHECK_MSG(seen.oldHit == 1 && seen.oldEntity == ScriptEngine::TokenOf(registry, crate), "raycast hits the crate, as it always did");
    CHECK_MSG(seen.allHit == 1 && seen.allEntity == seen.oldEntity, "raycastEx with every layer and no triggers is raycast");
    CHECK_MSG(seen.maskedHit == 1 && seen.maskedEntity == ScriptEngine::TokenOf(registry, floor), "a mask that excludes the crate's layer sees the floor behind it");
    CHECK_MSG(seen.noneHit == 0, "a mask of 0 matches nothing");
    CHECK_MSG(seen.triggerHit == 1 && seen.triggerEntity == ScriptEngine::TokenOf(registry, zone) && std::fabs(seen.triggerDistance - viaCppTriggers.distance) < 1e-5f,
              "includeTriggers 1 hits the volume first, at the distance the C++ query says");

    CHECK_MSG(seen.hitNormal[0] == viaCppTriggers.normal.x && seen.hitNormal[1] == viaCppTriggers.normal.y && seen.hitNormal[2] == viaCppTriggers.normal.z && seen.hitNormal[1] == 1.0f,
              "the ray's normal is the C++ query's (the zone's top face, straight up)");
    CHECK_MSG(seen.nullOriginHit == 0 && seen.nullDirectionHit == 0 && seen.nullPositionGrounded == 0, "a null origin, direction or position is a miss and not a crash");
    CHECK_MSG(seen.pastTheEnd == 0 && seen.negativeIndex == 0 && seen.noEntity == 0 && seen.staleEntity == 0, "contactAtEx answers 0 for an index past the events, a negative one, the token 0 and a stale token");

    // isGrounded: a solid box 0.1 below the feet is ground; the mask that leaves it out is not; 0 matches nothing.
    CHECK_MSG(seen.oldGrounded == 1 && seen.oldGrounded == (PhysicsSystem::IsGrounded(registry, glm::vec3(0.0f, 3.6f, 0.0f), 0.3f, probe) ? 1 : 0), "isGrounded sees the crate");
    CHECK_MSG(seen.maskedGrounded == (PhysicsSystem::IsGrounded(registry, glm::vec3(0.0f, 3.6f, 0.0f), 0.3f, probe, ~4u) ? 1 : 0) && seen.maskedGrounded == 0,
              "isGroundedEx with a mask that leaves the crate out is not grounded, as the C++ query says");
    CHECK_MSG(seen.noneGrounded == 0, "and a mask of 0 is never grounded");

    // layerMask.
    CHECK_MSG(seen.player == 2u && seen.enemy == 8u, "layerMask finds a layer by the name the scene gave it: Player is layer 1 (2), Enemy layer 3 (8)");
    CHECK_MSG(seen.unknown == 0u && seen.unknownAgain == 0u && seen.empty == 0u && seen.nullName == 0u, "an unknown, empty or null name is the mask 0, every time");

    // ignoreCollision.
    CHECK_MSG(seen.ignoredLive == 1 && PhysicsSystem::IsCollisionIgnored(registry, liveA, liveB), "two live entities are ignored: 1");
    CHECK_MSG(seen.ignoredSelf == 0 && seen.ignoredNone == 0 && seen.ignoredStale == 0, "an entity with itself, the token 0 and a stale token are refused: 0");
    CHECK_MSG(seen.lifted == 1 && seen.liftedAgain == 1 && !PhysicsSystem::IsCollisionIgnored(registry, liveB, liveC), "ignore = 0 lifts a pair (and lifting it again is still 1)");
    const auto* held = registry.ctx().find<CollisionExceptions>();
    CHECK_MSG(held != nullptr && held->pairs.size() == 1, "and the refused calls changed nothing: exactly one exception");
}

// ---- the two review cases of 14.5: the world's ground plane under isGroundedEx, and layerMask's warning ------------------------------------------------------------

struct GroundProbeSeen {
    int everyLayer{-1};
    int oneLayer{-1};
    int noLayer{-1};
    int farAbove{-1};
};
GroundProbeSeen g_ground;

void groundProbe(SupersonicScriptContext* ctx) {
    const SupersonicScriptPhysics* physics = ctx->physics;
    const float feet[3] = {0.0f, 0.1f, 0.0f};
    const float high[3] = {0.0f, 5.0f, 0.0f};
    g_ground.everyLayer = physics->isGroundedEx(physics->opaque, feet, 0.3f, ctx->entityId, 0xFFFFFFFFu);
    g_ground.oneLayer = physics->isGroundedEx(physics->opaque, feet, 0.3f, ctx->entityId, 4u);
    g_ground.noLayer = physics->isGroundedEx(physics->opaque, feet, 0.3f, ctx->entityId, 0u);
    g_ground.farAbove = physics->isGroundedEx(physics->opaque, high, 0.3f, ctx->entityId, 0xFFFFFFFFu);
}

// The header said a mask of 0 matches nothing "so never grounded"; the world's ground plane has no layer and no mask selects it (the review's probe). The slot answers what
// the C++ query does, and the header says so now: with a plane, grounded under EVERY mask; without one, only a collider the mask names.
static void testIsGroundedExCountsTheWorldGroundPlaneUnderEveryMask() {
    ScriptRegistry::Get().Register("GroundProbe", groundProbe, ScriptRegistry::Origin::Plugin);
    for (const bool plane : {true, false}) {
        entt::registry registry;
        EntityIds::Attach(registry);
        PhysicsSettings settings;
        settings.hasGroundPlane = plane;
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
        const auto probe = registry.create();
        registry.emplace<TransformComponent>(probe).position = glm::vec3(50.0f, 20.0f, 0.0f);
        auto& scripted = registry.emplace<ScriptComponent>(probe);
        scripted.scriptName = "GroundProbe";
        scripted.isEnabled = true;
        EntityIds::Assign(registry, probe);
        g_ground = GroundProbeSeen{};
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        if (plane) {
            CHECK_MSG(g_ground.everyLayer == 1 && g_ground.oneLayer == 1 && g_ground.noLayer == 1,
                      "with a ground plane, feet just above it are grounded under every mask, 0 included (the plane is no collider and has no layer)");
        } else {
            CHECK_MSG(g_ground.everyLayer == 0 && g_ground.oneLayer == 0 && g_ground.noLayer == 0, "without one, and with no collider, nothing is ground");
        }
        CHECK_MSG(g_ground.farAbove == 0, "and feet far above the plane are not");
    }
    ScriptRegistry::Get().UnregisterPluginScripts();
}

std::vector<std::string> g_namesToAsk;

void layerMaskAsker(SupersonicScriptContext* ctx) {
    const SupersonicScriptPhysics* physics = ctx->physics;
    for (const std::string& name : g_namesToAsk) physics->layerMask(physics->opaque, name.c_str());
}

// UPGRADING says layerMask "logs ONE warning per distinct unknown name (at most 64 names are remembered)", and nothing held it: a warning on every call, none at all, and a
// bound of a hundred thousand each passed every suite (the review's mutants). A script asks every tick, so the line is said once per name; a script that builds names from a
// counter must not grow the set without limit, so past 64 names nothing more is said.
static void testLayerMaskWarnsOncePerUnknownNameAndRemembersAtMost64() {
    ScriptRegistry::Get().Register("LayerMaskAsker", layerMaskAsker, ScriptRegistry::Origin::Plugin);
    entt::registry registry;
    EntityIds::Attach(registry);
    PhysicsSettings settings;
    settings.layerNames = {"Default", "Player"};
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
    const auto asker = registry.create();
    registry.emplace<TransformComponent>(asker);
    auto& scripted = registry.emplace<ScriptComponent>(asker);
    scripted.scriptName = "LayerMaskAsker";
    scripted.isEnabled = true;
    EntityIds::Assign(registry, asker);

    const auto warnings = [] {
        std::vector<std::string> said;
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.category == "ScriptEngine" && entry.message.find("layerMask: no collision layer is called '") != std::string::npos) said.push_back(entry.message);
        }
        return said;
    };

    // One unknown name, asked on three ticks and twice a tick: one line. A known name says nothing.
    Log::Clear();
    g_namesToAsk = {"ReviewNobodyOne", "ReviewNobodyOne", "Player"};
    for (int tick = 0; tick < 3; ++tick) ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(warnings().size() == 1 && warnings().front().find("'ReviewNobodyOne'") != std::string::npos,
              "an unknown name asked six times is said once, and a layer the scene has says nothing: " + std::to_string(warnings().size()));

    // A hundred distinct unknown names, twice each: each is said at most once, and the set stops growing at 64 (this process has said some already, so the first batch
    // fills what is left of it and a second batch of new names says nothing at all).
    Log::Clear();
    g_namesToAsk.clear();
    for (int i = 0; i < 100; ++i) {
        g_namesToAsk.push_back("ReviewBatchOne" + std::to_string(i));
        g_namesToAsk.push_back("ReviewBatchOne" + std::to_string(i));
    }
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    const std::vector<std::string> firstBatch = warnings();
    std::vector<std::string> sorted = firstBatch;
    std::sort(sorted.begin(), sorted.end());
    CHECK_MSG(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end(), "no name is said twice");
    CHECK_MSG(firstBatch.size() >= 60 && firstBatch.size() <= 63, "the set remembers 64 names in all, a few already taken by the line above and the ABI case: " + std::to_string(firstBatch.size()));
    Log::Clear();
    g_namesToAsk.clear();
    for (int i = 0; i < 100; ++i) g_namesToAsk.push_back("ReviewBatchTwo" + std::to_string(i));
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(warnings().empty(), "and once it holds 64 names, new ones are not said: " + std::to_string(warnings().size()));

    g_namesToAsk.clear();
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// ---- S2: the character block, and the rule that keeps a script's own entity coherent -------------------------------------------------------------------------------

namespace {

// What a probe script is asked to do and what it saw, reset by each case. One script function, switched by `action`, so the cases read as scenes and not as a dozen near-identical callbacks.
enum CharacterAction { MoveOwn = 0, TeleportThenMoveOwn = 1, MoveOther = 2, MoveKinematicOwn = 3, ImpulseOther = 4, ImpulseAtPointOther = 5, SetHeightOwn = 6, BadCalls = 7, TeleportThenMoveKinematicOwn = 8,
                       TurnThenMoveOwn = 9, GrowThenMoveOwn = 10, TeleportThenSetHeightOwn = 11 };
struct CharacterPlan {
    int action{MoveOwn};
    float velocity[3]{3.0f, -1.0f, 0.0f};
    float target[3]{0.0f, 0.0f, 0.0f};
    float impulse[3]{0.0f, 0.0f, 0.0f};
    float height{1.2f};
    int result{-1};
    SupersonicCharacterState state{};
    float seenX{0.0f}, seenY{0.0f}, seenZ{0.0f};   // ctx->position after the call, as the script itself reads it
    int bad[8]{};
};
CharacterPlan g_plan;

void characterProbe(SupersonicScriptContext* ctx) {
    const SupersonicScriptCharacter* c = ctx->character;
    const SupersonicEntity self = ctx->entityId;
    const SupersonicEntity other = ctx->lookup->findByName(ctx->lookup->opaque, "Other");
    switch (g_plan.action) {
    case MoveOwn: g_plan.result = c->move(c->opaque, self, g_plan.velocity, ctx->deltaTime, &g_plan.state); break;
    case TeleportThenMoveOwn:
        ctx->position[0] = 10.0f;
        ctx->position[2] = 0.0f;
        g_plan.result = c->move(c->opaque, self, g_plan.velocity, ctx->deltaTime, &g_plan.state);
        break;
    case MoveOther: g_plan.result = c->move(c->opaque, other, g_plan.velocity, ctx->deltaTime, &g_plan.state); break;
    case MoveKinematicOwn: g_plan.result = c->moveKinematic(c->opaque, self, g_plan.target, ctx->deltaTime); break;
    case ImpulseOther: g_plan.result = c->addImpulse(c->opaque, other, g_plan.impulse); break;
    case ImpulseAtPointOther: g_plan.result = c->addImpulseAtPoint(c->opaque, other, g_plan.impulse, g_plan.target); break;
    case SetHeightOwn: g_plan.result = c->trySetHeight(c->opaque, self, g_plan.height); break;
    case TeleportThenMoveKinematicOwn:
        ctx->position[0] = 5.0f;
        g_plan.result = c->moveKinematic(c->opaque, self, g_plan.target, ctx->deltaTime);
        break;
    case TurnThenMoveOwn:   // a quarter turn about z lays a standing capsule on its side
        ctx->rotation[2] = 1.5707964f;
        g_plan.result = c->move(c->opaque, self, g_plan.velocity, ctx->deltaTime, &g_plan.state);
        break;
    case GrowThenMoveOwn:   // half as big again, which a floor under it has to be told of
        ctx->scale[0] = ctx->scale[1] = ctx->scale[2] = 1.5f;
        g_plan.result = c->move(c->opaque, self, g_plan.velocity, ctx->deltaTime, &g_plan.state);
        break;
    case TeleportThenSetHeightOwn:
        ctx->position[0] = 10.0f;
        g_plan.result = c->trySetHeight(c->opaque, self, g_plan.height);
        break;
    case BadCalls: {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float bad[3] = {nan, 0.0f, 0.0f};
        const float fine[3] = {1.0f, 0.0f, 0.0f};
        g_plan.bad[0] = c->move(c->opaque, 0u, fine, ctx->deltaTime, nullptr);                        // no entity
        g_plan.bad[1] = c->move(c->opaque, self, bad, ctx->deltaTime, nullptr);                       // a NaN velocity
        g_plan.bad[2] = c->move(c->opaque, self, fine, nan, nullptr);                                 // a NaN tick
        g_plan.bad[3] = c->move(c->opaque, self, nullptr, ctx->deltaTime, nullptr);                   // no velocity
        g_plan.bad[4] = c->addImpulse(c->opaque, self, fine);                                         // the character is kinematic
        g_plan.bad[5] = c->addImpulse(c->opaque, other, bad);                                         // a NaN impulse
        g_plan.bad[6] = c->moveKinematic(c->opaque, other, fine, ctx->deltaTime);                     // a dynamic body
        g_plan.bad[7] = c->trySetHeight(c->opaque, self, nan);
        break;
    }
    }
    g_plan.seenX = ctx->position[0];
    g_plan.seenY = ctx->position[1];
    g_plan.seenZ = ctx->position[2];
}

entt::entity scriptedCharacter(entt::registry& registry, const glm::vec3& position, const char* script) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    registry.emplace<RigidBodyComponent>(entity).isKinematic = true;
    auto& capsule = registry.emplace<CapsuleColliderComponent>(entity);
    capsule.radius = 0.4f;
    capsule.height = 1.8f;
    registry.emplace<CharacterControllerComponent>(entity);
    if (script != nullptr) registry.emplace<ScriptComponent>(entity).scriptName = script;
    return entity;
}

entt::entity theFloor(entt::registry& registry) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = glm::vec3(0.0f, -0.5f, 0.0f);
    registry.emplace<BoxColliderComponent>(entity).size = glm::vec3(100.0f, 1.0f, 100.0f);
    return entity;
}

void withProbeRegistered(const std::function<void()>& body) {
    ScriptRegistry::Get().Register("CharacterProbe", &characterProbe, ScriptRegistry::Origin::Plugin);
    body();
    ScriptRegistry::Get().UnregisterPluginScripts();
}

} // namespace

// A script that calls character->move on ITS OWN entity changes the entity's transform as seen after ScriptEngine::Update: the engine copies the transform into the context before the call and
// writes the context back over it after the LAST script of the pass, so without the own-entity sync (push the context in, pull the transform out) the stale position overwrites the move. A
// script that first edits ctx->position (a teleport) has the controller start from the edited position; one that moves ANOTHER entity writes the registry directly; and what the script itself
// reads of ctx->position after the call is the moved value.
static void testAScriptMovesItsOwnEntityThroughTheCharacterBlock() {
    withProbeRegistered([] {
        // 1. Its own entity.
        entt::registry registry;
        const entt::entity floorEntity = theFloor(registry);
        const entt::entity hero = scriptedCharacter(registry, glm::vec3(0.0f, 0.92f, 0.0f), "CharacterProbe");
        g_plan = CharacterPlan{};
        g_plan.velocity[0] = 3.0f; g_plan.velocity[1] = -1.0f; g_plan.velocity[2] = 0.0f;
        const float x0 = registry.get<TransformComponent>(hero).position.x;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_MSG(g_plan.result == 1, "the move was accepted");
        CHECK_NEAR(registry.get<TransformComponent>(hero).position.x, x0 + 3.0f / 60.0f);
        CHECK_MSG(registry.get<TransformComponent>(hero).position.x > x0 + 0.04f, "the transform after the pass holds the move: the stale context did not overwrite it");
        CHECK_NEAR(g_plan.seenX, registry.get<TransformComponent>(hero).position.x);
        CHECK_MSG(g_plan.state.grounded == 1 && g_plan.state.onWall == 0, "and the state came back: standing on the floor");
        CHECK_MSG(g_plan.state.floorNormal[1] > 0.99f, "with its normal");
        CHECK_MSG(g_plan.state.floorEntity != 0u && g_plan.state.floorEntity == ScriptEngine::TokenOf(registry, floorEntity), "and the floor it stands on, as a token");
        CHECK_MSG(g_plan.state.velocity[0] > 2.9f && g_plan.state.velocity[1] > -0.5f, "and the velocity to carry (the walk kept, the fall taken out by the floor)");
        CHECK_NEAR(registry.get<RigidBodyComponent>(hero).velocity.x, 3.0f);

        // 2. A teleport the script made before the call is where the controller starts.
        g_plan.action = TeleportThenMoveOwn;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_NEAR(registry.get<TransformComponent>(hero).position.x, 10.0f + 3.0f / 60.0f);
        CHECK_NEAR(g_plan.seenX, 10.0f + 3.0f / 60.0f);

        // 3. ANOTHER entity is written directly (and a script on it would copy its transform in at its own turn).
        const entt::entity other = scriptedCharacter(registry, glm::vec3(30.0f, 0.92f, 0.0f), nullptr);
        registry.emplace<TagComponent>(other, "Other");
        g_plan.action = MoveOther;
        const float ownBefore = registry.get<TransformComponent>(hero).position.x;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_MSG(g_plan.result == 1, "another entity can be moved");
        CHECK_NEAR(registry.get<TransformComponent>(other).position.x, 30.0f + 3.0f / 60.0f);
        CHECK_NEAR(registry.get<TransformComponent>(hero).position.x, ownBefore);
    });
}

// The own-entity rule for what is not the position: the rotation and the scale a script set before the call are what the controller moves the collider by (a character turned on its side
// is shorter and wider; one made half as big again is under the floor), a crouch on a teleported character is at the place it was teleported to, and every field of the state the call
// gives back is what the controller's own state says.
static void testTheCharacterCallsSeeWhatTheScriptJustSetAndTheStateIsWhole() {
    withProbeRegistered([] {
        // A quarter turn about z: the capsule lies along x, reaches 0.9 either side instead of 0.4, and meets the wall at x = 1.2 at 0.28 and not at 0.78.
        entt::registry registry;
        theFloor(registry);
        const entt::entity wall = registry.create();
        registry.emplace<TransformComponent>(wall).position = glm::vec3(1.7f, 2.0f, 0.0f);
        registry.emplace<BoxColliderComponent>(wall).size = glm::vec3(1.0f, 4.0f, 10.0f);
        const entt::entity hero = scriptedCharacter(registry, glm::vec3(0.0f, 0.92f, 0.0f), "CharacterProbe");
        g_plan = CharacterPlan{};
        g_plan.action = TurnThenMoveOwn;
        g_plan.velocity[0] = 3.0f; g_plan.velocity[1] = 0.0f; g_plan.velocity[2] = 0.0f;
        ScriptEngine::Update(registry, 1.0f);
        CHECK_MSG(g_plan.result == 1 && std::fabs(registry.get<TransformComponent>(hero).position.x - (1.2f - 0.9f - 0.02f)) < 5.0e-3f, "turned on its side before the call it stops 0.9 short of the wall: x " + std::to_string(registry.get<TransformComponent>(hero).position.x));
        CHECK_NEAR(registry.get<TransformComponent>(hero).rotation.z, 1.5707964f);
        registry.destroy(hero);

        // Half as big again: a capsule 2.7 tall under a floor it was 0.92 above is pushed up out of it, to 1.35 and a skin.
        const entt::entity grown = scriptedCharacter(registry, glm::vec3(0.0f, 0.92f, 4.0f), "CharacterProbe");
        g_plan.action = GrowThenMoveOwn;
        g_plan.velocity[0] = 0.0f;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_MSG(g_plan.result == 1 && std::fabs(registry.get<TransformComponent>(grown).position.y - (1.35f + 0.02f)) < 5.0e-3f, "made half as big again before the call, the collider is the bigger one: y " + std::to_string(registry.get<TransformComponent>(grown).position.y));
        CHECK_NEAR(registry.get<TransformComponent>(grown).scale.y, 1.5f);
        registry.destroy(grown);

        // A teleport and then a crouch: the feet stay where the teleport put them.
        const entt::entity crouched = scriptedCharacter(registry, glm::vec3(0.0f, 0.92f, 8.0f), "CharacterProbe");
        g_plan.action = TeleportThenSetHeightOwn;
        g_plan.height = 1.0f;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_MSG(g_plan.result == 1 && std::fabs(registry.get<TransformComponent>(crouched).position.x - 10.0f) < 1.0e-5f && std::fabs(registry.get<TransformComponent>(crouched).position.y - 0.52f) < 1.0e-4f,
                  "a crouch after a teleport is made where the script was: " + std::to_string(registry.get<TransformComponent>(crouched).position.x) + ", " + std::to_string(registry.get<TransformComponent>(crouched).position.y));
        registry.destroy(crouched);
    });

    // The whole state: against a wall, in the air, under a ceiling, on a platform that moves.
    withProbeRegistered([] {
        const auto run = [](entt::registry& registry, entt::entity hero, int ticks, const std::function<void(int)>& beforeTick) {
            for (int i = 0; i < ticks; ++i) {
                beforeTick(i);
                ScriptEngine::Update(registry, 1.0f / 60.0f);
            }
            const auto& state = registry.get<CharacterControllerComponent>(hero).state;
            CHECK_MSG(g_plan.state.grounded == (state.grounded ? 1 : 0) && g_plan.state.onWall == (state.onWall ? 1 : 0) && g_plan.state.onCeiling == (state.onCeiling ? 1 : 0), "the three flags are the controller's");
            CHECK_MSG(g_plan.state.ticksSinceGrounded == state.ticksSinceGrounded, "ticksSinceGrounded is the controller's");
            for (int k = 0; k < 3; ++k) {
                CHECK_MSG(g_plan.state.floorNormal[k] == state.floorNormal[k] && g_plan.state.wallNormal[k] == state.wallNormal[k] && g_plan.state.floorVelocity[k] == state.floorVelocity[k], "and so are the two normals and the floor's velocity");
            }
        };
        {   // against a wall on a floor
            entt::registry registry;
            theFloor(registry);
            const entt::entity wall = registry.create();
            registry.emplace<TransformComponent>(wall).position = glm::vec3(3.5f, 2.0f, 0.0f);
            registry.emplace<BoxColliderComponent>(wall).size = glm::vec3(1.0f, 4.0f, 10.0f);
            const entt::entity hero = scriptedCharacter(registry, glm::vec3(2.0f, 0.92f, 0.0f), "CharacterProbe");
            g_plan = CharacterPlan{};
            g_plan.velocity[0] = 3.0f; g_plan.velocity[1] = -1.0f; g_plan.velocity[2] = 0.0f;
            run(registry, hero, 90, [](int) {});
            CHECK_MSG(g_plan.state.onWall == 1 && g_plan.state.wallNormal[0] < -0.99f && g_plan.state.grounded == 1, "against the wall: onWall, its normal -x, and still on the floor");
            (void)hero;
        }
        {   // in the air, no floor
            entt::registry registry;
            const entt::entity hero = scriptedCharacter(registry, glm::vec3(0.0f, 50.0f, 0.0f), "CharacterProbe");
            g_plan = CharacterPlan{};
            g_plan.velocity[0] = 0.0f; g_plan.velocity[1] = -1.0f; g_plan.velocity[2] = 0.0f;
            run(registry, hero, 5, [](int) {});
            CHECK_MSG(g_plan.state.grounded == 0 && g_plan.state.ticksSinceGrounded == 5u, "five ticks in the air: not grounded, ticksSinceGrounded 5 (" + std::to_string(g_plan.state.ticksSinceGrounded) + ")");
        }
        {   // under a ceiling
            entt::registry registry;
            theFloor(registry);
            const entt::entity ceiling = registry.create();
            registry.emplace<TransformComponent>(ceiling).position = glm::vec3(0.0f, 2.4f, 0.0f);
            registry.emplace<BoxColliderComponent>(ceiling).size = glm::vec3(10.0f, 1.0f, 10.0f);   // its underside at 1.9
            const entt::entity hero = scriptedCharacter(registry, glm::vec3(0.0f, 0.92f, 0.0f), "CharacterProbe");
            g_plan = CharacterPlan{};
            g_plan.velocity[0] = 0.0f; g_plan.velocity[1] = 6.0f; g_plan.velocity[2] = 0.0f;
            run(registry, hero, 10, [](int) {});
            CHECK_MSG(g_plan.state.onCeiling == 1, "head against a ceiling: onCeiling");
        }
        {   // on a platform that moves 2 m/s along x
            entt::registry registry;
            const entt::entity lift = registry.create();
            registry.emplace<TransformComponent>(lift).position = glm::vec3(0.0f, -0.5f, 0.0f);
            registry.emplace<BoxColliderComponent>(lift).size = glm::vec3(100.0f, 1.0f, 100.0f);
            registry.emplace<RigidBodyComponent>(lift).isKinematic = true;
            const entt::entity hero = scriptedCharacter(registry, glm::vec3(0.0f, 0.92f, 0.0f), "CharacterProbe");
            g_plan = CharacterPlan{};
            g_plan.velocity[0] = 0.0f; g_plan.velocity[1] = -1.0f; g_plan.velocity[2] = 0.0f;
            run(registry, hero, 20, [&](int) {
                const glm::vec3 now = registry.get<TransformComponent>(lift).position;
                PhysicsSystem::MoveKinematic(registry, lift, now + glm::vec3(2.0f / 60.0f, 0.0f, 0.0f), 1.0f / 60.0f);
            });
            CHECK_MSG(g_plan.state.grounded == 1 && std::fabs(g_plan.state.floorVelocity[0] - 2.0f) < 0.05f, "on a platform moving 2 m/s along x: floorVelocity.x is 2 (" + std::to_string(g_plan.state.floorVelocity[0]) + ")");
        }
    });
}

// The other calls of the block: moveKinematic on the script's own platform (the same coherence rule), the two impulses on a body, a crouch, and what each refuses.
static void testTheCharacterBlocksOtherCallsAndTheirRefusals() {
    withProbeRegistered([] {
        entt::registry registry;
        theFloor(registry);
        // A scripted platform: moveKinematic on its own entity moves it, gives it the velocity that did it, and the context follows.
        const entt::entity platform = registry.create();
        registry.emplace<TransformComponent>(platform).position = glm::vec3(0.0f, 5.0f, 0.0f);
        registry.emplace<BoxColliderComponent>(platform);
        registry.emplace<RigidBodyComponent>(platform).isKinematic = true;
        registry.emplace<ScriptComponent>(platform).scriptName = "CharacterProbe";
        g_plan = CharacterPlan{};
        g_plan.action = MoveKinematicOwn;
        g_plan.target[0] = 2.0f; g_plan.target[1] = 5.0f; g_plan.target[2] = 0.0f;
        ScriptEngine::Update(registry, 1.0f / 20.0f);
        CHECK_MSG(g_plan.result == 1, "moveKinematic on a kinematic body is accepted");
        CHECK_NEAR(registry.get<TransformComponent>(platform).position.x, 2.0f);
        CHECK_NEAR(g_plan.seenX, 2.0f);
        CHECK_NEAR(registry.get<RigidBodyComponent>(platform).velocity.x, 2.0f / (1.0f / 20.0f));
        // A teleport the script made before the call is where the move starts from: the velocity is (target - the edited position) / dt.
        g_plan.action = TeleportThenMoveKinematicOwn;
        g_plan.target[0] = 7.0f;
        ScriptEngine::Update(registry, 1.0f / 20.0f);
        CHECK_NEAR(registry.get<RigidBodyComponent>(platform).velocity.x, 2.0f / (1.0f / 20.0f));
        CHECK_NEAR(registry.get<TransformComponent>(platform).position.x, 7.0f);
        registry.destroy(platform);

        // Impulses on another body: dv = J / m, and the spin of an off-centre one.
        const entt::entity prober = registry.create();
        registry.emplace<TransformComponent>(prober).position = glm::vec3(0.0f, 20.0f, 0.0f);
        registry.emplace<ScriptComponent>(prober).scriptName = "CharacterProbe";
        const entt::entity crate = registry.create();
        registry.emplace<TransformComponent>(crate).position = glm::vec3(5.0f, 20.0f, 0.0f);
        registry.emplace<BoxColliderComponent>(crate);
        registry.emplace<RigidBodyComponent>(crate).mass = 2.0f;
        registry.emplace<TagComponent>(crate, "Other");
        g_plan = CharacterPlan{};
        g_plan.action = ImpulseOther;
        g_plan.impulse[0] = 4.0f;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_MSG(g_plan.result == 1 && registry.get<RigidBodyComponent>(crate).velocity.x == 2.0f, "addImpulse: dv = J / m");
        g_plan.action = ImpulseAtPointOther;
        g_plan.impulse[0] = 0.0f; g_plan.impulse[2] = 1.0f;
        g_plan.target[0] = 6.0f; g_plan.target[1] = 20.0f; g_plan.target[2] = 0.0f;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_MSG(g_plan.result == 1 && registry.get<RigidBodyComponent>(crate).velocity.z == 0.5f, "addImpulseAtPoint: the push");
        CHECK_MSG(std::fabs(registry.get<RigidBodyComponent>(crate).angularVelocity.y + 3.0f) < 1.0e-3f, "and the spin of the arm: I^-1 (r x J) = (0, -3, 0)");
        registry.destroy(prober);
        registry.destroy(crate);

        // A crouch on its own entity.
        const entt::entity hero = scriptedCharacter(registry, glm::vec3(0.0f, 0.92f, 0.0f), "CharacterProbe");
        g_plan = CharacterPlan{};
        g_plan.action = SetHeightOwn;
        g_plan.height = 1.0f;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_MSG(g_plan.result == 1 && std::fabs(registry.get<CapsuleColliderComponent>(hero).height - 1.0f) < 1.0e-6f, "trySetHeight shrinks the capsule");
        CHECK_NEAR(registry.get<TransformComponent>(hero).position.y, 0.52f);
        CHECK_NEAR(g_plan.seenY, 0.52f);

        // Refusals: every one answers 0 and changes nothing.
        registry.emplace<TagComponent>(hero, "Hero");
        const entt::entity dynamicOther = registry.create();
        registry.emplace<TransformComponent>(dynamicOther).position = glm::vec3(40.0f, 5.0f, 0.0f);
        registry.emplace<RigidBodyComponent>(dynamicOther);
        registry.emplace<BoxColliderComponent>(dynamicOther);
        registry.emplace<TagComponent>(dynamicOther, "Other");
        g_plan = CharacterPlan{};
        g_plan.action = BadCalls;
        const glm::vec3 before = registry.get<TransformComponent>(hero).position;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        for (int i = 0; i < 8; ++i) CHECK_MSG(g_plan.bad[i] == 0, "bad call " + std::to_string(i) + " is refused");
        CHECK_MSG(registry.get<TransformComponent>(hero).position == before, "and nothing moved");
        CHECK_MSG(registry.get<RigidBodyComponent>(dynamicOther).velocity == glm::vec3(0.0f, 0.0f, 0.0f), "nor was a body pushed by a refused impulse");
    });
}

// The block is wired for a script of any entity and unwired (every call 0) when a test builds the blocks with no binding.
static void testTheCharacterBlockWithNoBindingAnswersNothing() {
    entt::registry registry;
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const float v[3] = {1.0f, 0.0f, 0.0f};
    SupersonicCharacterState state{};
    CHECK_MSG(blocks.character.opaque == nullptr, "no binding, no opaque");
    CHECK_MSG(blocks.character.move(blocks.character.opaque, 1u, v, 0.016f, &state) == 0, "move answers 0");
    CHECK_MSG(blocks.character.moveKinematic(blocks.character.opaque, 1u, v, 0.016f) == 0, "moveKinematic answers 0");
    CHECK_MSG(blocks.character.addImpulse(blocks.character.opaque, 1u, v) == 0, "addImpulse answers 0");
    CHECK_MSG(blocks.character.addImpulseAtPoint(blocks.character.opaque, 1u, v, v) == 0, "addImpulseAtPoint answers 0");
    CHECK_MSG(blocks.character.trySetHeight(blocks.character.opaque, 1u, 1.0f) == 0, "trySetHeight answers 0");
}

#ifdef SUPERSONIC_TEST_SAMPLE_PLUGIN
// THE HARNESS THAT REALLY LOADS THE SAMPLE PLUGIN (no test did before: test_hotreload loads a stub with none of the entry points). GameScripts is built beside the suite and loaded in place
// (HotReloadEngine::LoadInPlace, which writes nothing: WatchPlugin would put a `.loaded` copy beside it); its PlatformerCharacter script is run through ScriptEngine::Update over a scene of a
// floor and a character, fed scripted input through Input::BeginReplayedTick as test_replay does: MoveX held, then Jump pressed. It walks and it jumps, and its coyote and buffer counters
// are in the script's per-entity state, which the state hash reads.
static void testTheSamplePluginLoadsAndItsCharacterScriptMovesACharacter() {
    HotReloadEngine plugin;
    CHECK_MSG(plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN), "the sample plugin loads at the current ABI version");
    CHECK_MSG(plugin.IsLoaded(), "and is loaded");
    if (!plugin.IsLoaded()) return;
    CHECK_MSG(ScriptRegistry::Get().Find("PlatformerCharacter") != nullptr, "it registers PlatformerCharacter");
    if (ScriptRegistry::Get().Find("PlatformerCharacter") == nullptr) return;

    entt::registry registry;
    theFloor(registry);
    const entt::entity hero = scriptedCharacter(registry, glm::vec3(0.0f, 0.92f, 0.0f), "PlatformerCharacter");
    RigidBodyComponent::LockToPlane(registry.get<RigidBodyComponent>(hero));
    const auto tick = [&](float moveX, bool jumpPressed, bool jumpHeld) {
        Input::TickInput input;
        input.axes = {{"MoveX", moveX}};
        if (jumpHeld) input.down = {"Jump"};
        if (jumpPressed) input.pressed = {"Jump"};
        Input::BeginReplayedTick(input);
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        Input::EndReplayedTick();
    };
    for (int i = 0; i < 20; ++i) tick(0.0f, false, false);
    const glm::vec3 settled = registry.get<TransformComponent>(hero).position;
    CHECK_MSG(registry.get<CharacterControllerComponent>(hero).state.grounded, "it stands on the floor");
    for (int i = 0; i < 60; ++i) tick(1.0f, false, false);
    const float walked = registry.get<TransformComponent>(hero).position.x - settled.x;
    CHECK_MSG(walked > 3.0f, "holding MoveX it walks (" + std::to_string(walked) + " m in a second)");
    CHECK_MSG(registry.get<TransformComponent>(hero).position.z == 0.0f, "and stays in its plane");
    float apex = 0.0f;
    tick(1.0f, true, true);
    for (int i = 0; i < 40; ++i) {
        apex = std::max(apex, registry.get<TransformComponent>(hero).position.y - settled.y);
        tick(1.0f, false, true);
    }
    CHECK_MSG(apex > 1.0f, "pressing Jump it jumps (apex " + std::to_string(apex) + " m)");
    for (int i = 0; i < 90; ++i) tick(0.0f, false, false);
    CHECK_MSG(registry.get<CharacterControllerComponent>(hero).state.grounded && std::fabs(registry.get<TransformComponent>(hero).position.y - settled.y) < 5.0e-3f, "and lands");
    const auto* script = registry.try_get<ScriptComponent>(hero);
    CHECK_MSG(script != nullptr && std::any_of(script->state.begin(), script->state.end(), [](const auto& entry) { return entry.first == "vy"; }), "its vertical speed is in the script's per-entity state, which the hash reads");
    // A tap cuts the jump short (variable height): the same jump with Jump released at once is lower.
    const float x1 = registry.get<TransformComponent>(hero).position.y;
    float tapApex = 0.0f;
    tick(0.0f, true, true);
    for (int i = 0; i < 40; ++i) {
        tapApex = std::max(tapApex, registry.get<TransformComponent>(hero).position.y - x1);
        Input::TickInput released;
        released.released = {"Jump"};
        Input::BeginReplayedTick(released);
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        Input::EndReplayedTick();
    }
    CHECK_MSG(tapApex > 0.1f && tapApex < apex * 0.7f, "a tap is a lower jump than a held press (tap " + std::to_string(tapApex) + ", held " + std::to_string(apex) + ")");
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// HP13: the sample GraphCharacterScript drives the graph in tests/smoke/graph_character.animgraph on a simulated animator: the stick's length is the
// parameter `speed`, Jump the trigger `jump`, and it reads both back. The order is the tick's: the animation step, then the scripts.
static void testTheSampleGraphScriptDrivesItsGraph() {
    HotReloadEngine plugin;
    CHECK_MSG(plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN), "the sample plugin loads");
    CHECK_MSG(ScriptRegistry::Get().Find("GraphCharacterScript") != nullptr, "it registers GraphCharacterScript");
    if (ScriptRegistry::Get().Find("GraphCharacterScript") == nullptr) return;

    AnimationLibrary library;
    entt::registry registry;
    registry.ctx().insert_or_assign<AnimationLibrary*>(&library);
    const entt::entity hero = registry.create();
    registry.emplace<TransformComponent>(hero);
    registry.emplace<MeshComponent>(hero).filePath = "assets/models/bender.gltf";
    registry.emplace<SkinnedMeshComponent>(hero).skeletonID = library.Acquire("assets/models/bender.gltf");
    registry.emplace<AnimatorComponent>(hero).simulated = true;
    registry.emplace<AnimationGraphComponent>(hero).graphPath = "tests/smoke/graph_character.animgraph";
    registry.emplace<ScriptComponent>(hero).scriptName = "GraphCharacterScript";
    registry.get<ScriptComponent>(hero).parameters.emplace_back("topSpeed", 2.0f);
    const auto tick = [&](float moveX, float moveY, bool jump) {
        Input::TickInput input;
        input.axes = {{"MoveX", moveX}, {"MoveY", moveY}};
        if (jump) { input.pressed = {"Jump"}; input.down = {"Jump"}; }
        Input::BeginReplayedTick(input);
        SimAnimationSystem::Tick(registry, 1.0f / 60.0f);
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        Input::EndReplayedTick();
    };
    const auto state = [&](const char* name) {
        for (const auto& [key, value] : registry.get<ScriptComponent>(hero).state) {
            if (key == name) return value;
        }
        return -1.0f;
    };
    const auto layer = [&]() -> std::string {
        const auto& layers = registry.get<AnimationGraphComponent>(hero).layers;
        return layers.empty() ? std::string("none") : layers[0].state;
    };
    for (int i = 0; i < 10; ++i) tick(0.0f, 0.0f, false);
    CHECK_MSG(layer() == "Idle" && state("speed") == 0.0f && state("jumping") == 0.0f, layer() + " at rest");
    for (int i = 0; i < 30; ++i) tick(1.0f, 1.0f, false);
    CHECK_MSG(state("speed") == 2.0f, "the stick's length, at most 1, times topSpeed: " + std::to_string(state("speed")));
    CHECK_MSG(layer() == "Walk", layer() + " moving");
    tick(1.0f, 0.0f, true);
    for (int i = 0; i < 3; ++i) tick(1.0f, 0.0f, false);
    CHECK_MSG(layer() == "Jump" && state("jumping") == 1.0f, layer() + " after Jump");
    for (int i = 0; i < 300; ++i) tick(0.0f, 0.0f, false);
    CHECK_MSG(layer() == "Idle" && state("jumping") == 0.0f && state("speed") == 0.0f, layer() + " once it has landed and stopped");
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// The default of `cut` (0.5) and what it does: Jump released while rising multiplies the upward speed by it. The tap case above releases on EVERY tick (which cuts again each tick) and asserts
// only "under 0.7 of the held apex", which a default of 0.6 passes (a mutant of the review pass); this releases ONCE, the tick after the press, and holds the default to the explicit 0.5.
static void testTheDefaultCutOfAReleasedJumpIsHalf() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("PlatformerCharacter") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the character script");
        return;
    }
    constexpr float kTick = 1.0f / 60.0f;
    const auto apexWith = [&](float cut) {
        entt::registry registry;
        SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
        theFloor(registry);
        const entt::entity hero = scriptedCharacter(registry, glm::vec3(0.0f, 0.92f, 0.0f), "PlatformerCharacter");
        RigidBodyComponent::LockToPlane(registry.get<RigidBodyComponent>(hero));
        if (cut >= 0.0f) registry.get<ScriptComponent>(hero).parameters.emplace_back("cut", cut);
        float apex = 0.0f;
        float rest = 0.0f;
        for (int t = 0; t < 80; ++t) {
            clock.tick = static_cast<uint64_t>(t);
            Input::TickInput input;
            if (t == 20) { input.pressed = {"Jump"}; input.down = {"Jump"}; }
            if (t == 21) input.released = {"Jump"};
            Input::BeginReplayedTick(input);
            ScriptEngine::Update(registry, kTick);
            Input::EndReplayedTick();
            if (t == 19) rest = registry.get<TransformComponent>(hero).position.y;
            if (t >= 20) apex = std::max(apex, registry.get<TransformComponent>(hero).position.y - rest);
        }
        return apex;
    };
    const float byDefault = apexWith(-1.0f);
    CHECK_MSG(byDefault == apexWith(0.5f), "the default cut is the explicit 0.5, to the bit (" + std::to_string(byDefault) + ")");
    CHECK_MSG(apexWith(0.25f) < byDefault - 0.1f && apexWith(1.0f) > byDefault + 0.8f, "a smaller cut is a lower hop and none at all the full jump (" + std::to_string(apexWith(0.25f)) + ", " + std::to_string(byDefault) + ", " + std::to_string(apexWith(1.0f)) + ")");
    ScriptRegistry::Get().UnregisterPluginScripts();
}

static float scriptStateOf(entt::registry& registry, entt::entity entity, const char* name) {
    const auto* script = registry.try_get<ScriptComponent>(entity);
    if (script == nullptr) return 0.0f;
    for (const auto& entry : script->state) {
        if (entry.first == name) return entry.second;
    }
    return 0.0f;
}

// What the two sample scripts promise that the case above does not reach (found by deleting their statements one at a time, docs/planning/2026-12-06-s2-mutants): COYOTE TIME (a jump is
// still allowed for coyoteTicks ticks after the ledge, and not after, and not twice), JUMP BUFFERING (a press up to bufferTicks before landing jumps on landing, and a press before that
// does not, and a short hop is one hop), the fall limit, and the lift that moves itself by moveKinematic from where the scene put it.
static void testTheSamplePluginsCoyoteBufferFallLimitAndLift() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("PlatformerCharacter") == nullptr || ScriptRegistry::Get().Find("PlatformLiftScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with both scripts");
        return;
    }
    constexpr float kTick = 1.0f / 60.0f;

    // ---- Coyote: a ledge at x = 2 and a void beyond it, a character that walks off it at 6 m/s. Jump is pressed in the Nth tick after the one that left the floor.
    struct Outcome {
        bool jumped{false};
        float apexAbovePress{0.0f};
        float fallSpeedState{0.0f};
        int takeoffs{0};
    };
    const auto ledge = [&](const std::vector<int>& presses, int totalTicks) {
        entt::registry registry;
        SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
        const entt::entity slab = registry.create();
        registry.emplace<TransformComponent>(slab).position = glm::vec3(-24.0f, -0.5f, 0.0f);
        registry.emplace<BoxColliderComponent>(slab).size = glm::vec3(52.0f, 1.0f, 10.0f);   // its top at y = 0, from x = -50 to x = 2
        const entt::entity hero = scriptedCharacter(registry, glm::vec3(0.0f, 0.92f, 0.0f), "PlatformerCharacter");
        RigidBodyComponent::LockToPlane(registry.get<RigidBodyComponent>(hero));
        Outcome outcome;
        int airTicks = -1;   // -1 on the floor; ticks completed since the one that left it otherwise
        float pressY = 0.0f;
        int firstPress = -1;
        float best = -1.0e9f;
        for (int t = 0; t < totalTicks; ++t) {
            clock.tick = static_cast<uint64_t>(t);
            Input::TickInput input;
            input.axes = {{"MoveX", 1.0f}};
            for (const int at : presses) {
                if (airTicks >= 0 && airTicks + 1 == at) {
                    input.pressed = {"Jump"};
                    input.down = {"Jump"};
                    if (firstPress < 0) { firstPress = t; pressY = registry.get<TransformComponent>(hero).position.y; }
                }
            }
            Input::BeginReplayedTick(input);
            ScriptEngine::Update(registry, kTick);
            Input::EndReplayedTick();
            if (airTicks < 0) {
                if (!registry.get<CharacterControllerComponent>(hero).state.grounded) airTicks = 0;
            } else {
                ++airTicks;
            }
            if (firstPress >= 0 && t >= firstPress) best = std::max(best, registry.get<TransformComponent>(hero).position.y);
        }
        outcome.apexAbovePress = firstPress >= 0 ? best - pressY : -1.0e9f;
        outcome.jumped = firstPress >= 0 && outcome.apexAbovePress > 0.3f;
        outcome.fallSpeedState = scriptStateOf(registry, hero, "vy");
        return outcome;
    };
    CHECK_MSG(ledge({3}, 40).jumped, "coyote: three ticks after the ledge Jump still jumps");
    CHECK_MSG(ledge({5}, 40).jumped, "coyote: and so does the fifth (six ticks of grace, the first of them the one that left)");
    CHECK_MSG(!ledge({6}, 40).jumped, "coyote: the sixth does not");
    CHECK_MSG(!ledge({12}, 40).jumped, "coyote: nor the twelfth (the window is not left open)");
    const Outcome once = ledge({2}, 50);
    const Outcome twice = ledge({2, 5}, 50);
    CHECK_MSG(once.jumped && twice.jumped && std::fabs(twice.apexAbovePress - once.apexAbovePress) < 0.05f, "a jump uses the window up: a second press three ticks later does not jump again (apexes " + std::to_string(once.apexAbovePress) + " and " + std::to_string(twice.apexAbovePress) + ")");
    CHECK_MSG(once.apexAbovePress > 1.7f && once.apexAbovePress < 2.1f, "and the jump is jumpSpeed 11 under gravity 30: 2.0 m up (" + std::to_string(once.apexAbovePress) + ")");
    const Outcome falling = ledge({}, 150);
    CHECK_MSG(std::fabs(falling.fallSpeedState + 24.0f) < 0.01f, "a long fall is held at maxFall 24 m/s (" + std::to_string(falling.fallSpeedState) + ")");

    // ---- Buffer: a character dropped 1.5 m onto a floor, Jump pressed some ticks before it lands.
    struct Dropped {
        bool jumped{false};
        int landed{-1};
        int takeoffs{0};
    };
    const auto drop = [&](int pressAt, int landedAt, float jumpSpeed) {
        entt::registry registry;
        SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
        const entt::entity slab = registry.create();
        registry.emplace<TransformComponent>(slab).position = glm::vec3(0.0f, -0.5f, 0.0f);
        registry.emplace<BoxColliderComponent>(slab).size = glm::vec3(60.0f, 1.0f, 10.0f);
        const entt::entity hero = scriptedCharacter(registry, glm::vec3(0.0f, 0.92f + 1.5f, 0.0f), "PlatformerCharacter");
        RigidBodyComponent::LockToPlane(registry.get<RigidBodyComponent>(hero));
        if (jumpSpeed > 0.0f) registry.get<ScriptComponent>(hero).parameters.emplace_back("jumpSpeed", jumpSpeed);
        Dropped dropped;
        float highest = 0.0f;
        bool wasGrounded = false;
        for (int t = 0; t < 70; ++t) {
            clock.tick = static_cast<uint64_t>(t);
            Input::TickInput input;
            if (t == pressAt) { input.pressed = {"Jump"}; input.down = {"Jump"}; }
            Input::BeginReplayedTick(input);
            ScriptEngine::Update(registry, kTick);
            Input::EndReplayedTick();
            const bool grounded = registry.get<CharacterControllerComponent>(hero).state.grounded;
            if (grounded && dropped.landed < 0) dropped.landed = t;
            if (wasGrounded && !grounded) ++dropped.takeoffs;
            wasGrounded = grounded;
            if (landedAt >= 0 && t > landedAt) highest = std::max(highest, registry.get<TransformComponent>(hero).position.y);
        }
        dropped.jumped = highest > 1.4f;   // standing it is at 0.92; a jump of 11 m/s goes past 2.5
        return dropped;
    };
    const int landing = drop(-1, -1, 0.0f).landed;
    CHECK_MSG(landing > 8 && landing < 40, "the dry drop lands (tick " + std::to_string(landing) + ")");
    CHECK_MSG(drop(landing - 3, landing, 0.0f).jumped, "buffer: pressed three ticks before landing, it jumps on landing");
    CHECK_MSG(drop(landing - 4, landing, 0.0f).jumped, "buffer: and four ticks before");
    CHECK_MSG(!drop(landing - 5, landing, 0.0f).jumped, "buffer: five before is too early (six ticks of buffer, the press itself the first)");
    CHECK_MSG(!drop(landing - 9, landing, 0.0f).jumped, "buffer: and nine is far too early (a press in the air is not remembered for ever)");
    const int hopLanding = drop(30, 30, 1.0f).landed;
    CHECK_MSG(hopLanding >= 0, "the dry hop lands");
    const Dropped hop = drop(hopLanding + 10, hopLanding, 1.0f);
    CHECK_MSG(hop.takeoffs == 1, "a hop shorter than the buffer is one hop, not a run of them: a press is used up by the jump it makes (takeoffs " + std::to_string(hop.takeoffs) + ")");

    // ---- The lift: moved by moveKinematic from where the scene put it, a triangle wave of 3 m at 1.2 m/s along y.
    entt::registry registry;
    SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
    const entt::entity lift = registry.create();
    registry.emplace<TransformComponent>(lift).position = glm::vec3(3.0f, 5.0f, -2.0f);
    registry.emplace<BoxColliderComponent>(lift);
    registry.emplace<RigidBodyComponent>(lift).isKinematic = true;
    registry.emplace<ScriptComponent>(lift).scriptName = "PlatformLiftScript";
    const entt::entity sideways = registry.create();
    registry.emplace<TransformComponent>(sideways).position = glm::vec3(-4.0f, 7.0f, 1.0f);
    registry.emplace<BoxColliderComponent>(sideways);
    registry.emplace<RigidBodyComponent>(sideways).isKinematic = true;
    registry.emplace<ScriptComponent>(sideways).scriptName = "PlatformLiftScript";
    registry.get<ScriptComponent>(sideways).parameters = {{"axis", 0.0f}, {"amplitude", 2.0f}, {"speed", 2.0f}};
    float peak = -1.0e9f, atOneSecond = 0.0f, velocityAtOneSecond = 0.0f, sidewaysPeak = -1.0e9f;
    bool offTheLine = false;
    for (int t = 0; t <= 300; ++t) {
        clock.tick = static_cast<uint64_t>(t);
        ScriptEngine::Update(registry, kTick);
        const glm::vec3 at = registry.get<TransformComponent>(lift).position;
        peak = std::max(peak, at.y);
        if (t == 60) { atOneSecond = at.y; velocityAtOneSecond = registry.get<RigidBodyComponent>(lift).velocity.y; }
        offTheLine = offTheLine || at.x != 3.0f || at.z != -2.0f;
        const glm::vec3 side = registry.get<TransformComponent>(sideways).position;
        sidewaysPeak = std::max(sidewaysPeak, side.x);
        offTheLine = offTheLine || side.y != 7.0f || side.z != 1.0f;
    }
    CHECK_MSG(std::fabs(atOneSecond - (5.0f + 1.2f)) < 0.05f && std::fabs(velocityAtOneSecond - 1.2f) < 0.05f, "the lift rises from where the scene put it, 1.2 m in the first second at 1.2 m/s (y " + std::to_string(atOneSecond) + ", " + std::to_string(velocityAtOneSecond) + " m/s)");
    CHECK_MSG(std::fabs(peak - 8.0f) < 0.05f, "to the top of its triangle, 3 m up (peak " + std::to_string(peak) + ")");
    CHECK_MSG(std::fabs(registry.get<TransformComponent>(lift).position.y - 5.0f) < 0.05f, "and back where it started after 5 s (y " + std::to_string(registry.get<TransformComponent>(lift).position.y) + ")");
    CHECK_MSG(!offTheLine, "the other two axes are never touched (the scene's x and z, to the bit)");
    CHECK_MSG(std::fabs(sidewaysPeak - (-4.0f + 2.0f)) < 0.05f, "a lift told axis 0, amplitude 2 and speed 2 moves along x by 2 m (peak x " + std::to_string(sidewaysPeak) + ")");
    ScriptRegistry::Get().UnregisterPluginScripts();
}
// THE ORDER OF TWO SCRIPTS DECIDES WHETHER A RIDER LAGS, with the real plugin: a scripted lift (PlatformLiftScript, moveKinematic on its own entity) under a scripted character
// (PlatformerCharacter). ScriptEngine::Update walks view<ScriptComponent> and EnTT walks a view NEWEST FIRST, so the script whose component was added LATER runs first. Lift first: the
// character's Move reads the floor where it already is and carries exactly (its height above the lift is constant to a millimetre, the turnarounds included). Character first: it reads the lift
// where it was a tick ago and follows one move of the lift late (0.02 m at 1.2 m/s: it sinks 2 cm into the rising lift and floats 2 cm above the falling one). The convention was written
// the other way round in four places, and the shipped demo scene had its lift first in the file, which is the lagging order.
static void testTheLaterScriptRunsFirstAndASelfMovingLiftCarriesItsRiderExactlyOnlyWhenItRunsFirst() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("PlatformerCharacter") == nullptr || ScriptRegistry::Get().Find("PlatformLiftScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with both scripts");
        return;
    }
    constexpr float kTick = 1.0f / 60.0f;
    for (const bool liftAddedLast : {true, false}) {
        entt::registry registry;
        SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
        const entt::entity lift = registry.create();
        registry.emplace<TransformComponent>(lift).position = glm::vec3(0.0f, 5.0f, 0.0f);
        registry.emplace<BoxColliderComponent>(lift).size = glm::vec3(4.0f, 0.5f, 4.0f);
        registry.emplace<RigidBodyComponent>(lift).isKinematic = true;
        const entt::entity rider = scriptedCharacter(registry, glm::vec3(0.0f, 5.0f + 0.25f + 0.9f + 0.02f, 0.0f), nullptr);
        RigidBodyComponent::LockToPlane(registry.get<RigidBodyComponent>(rider));
        if (liftAddedLast) {
            registry.emplace<ScriptComponent>(rider).scriptName = "PlatformerCharacter";
            registry.emplace<ScriptComponent>(lift).scriptName = "PlatformLiftScript";
        } else {
            registry.emplace<ScriptComponent>(lift).scriptName = "PlatformLiftScript";
            registry.emplace<ScriptComponent>(rider).scriptName = "PlatformerCharacter";
        }
        const std::string name = liftAddedLast ? "the lift's script added last" : "the character's script added last";
        std::vector<entt::entity> order;
        for (const entt::entity entity : registry.view<ScriptComponent>()) order.push_back(entity);
        CHECK_MSG(order.size() == 2 && order[0] == (liftAddedLast ? lift : rider), name + ": the script added last is walked first");
        float lowest = 1.0e9f, highest = -1.0e9f;
        for (int t = 0; t < 420; ++t) {   // up 3 m in 2.5 s, the turnaround, and most of the way down
            clock.tick = static_cast<uint64_t>(t);
            Input::TickInput idle;
            Input::BeginReplayedTick(idle);
            ScriptEngine::Update(registry, kTick);
            Input::EndReplayedTick();
            if (t >= 20) {
                const float above = registry.get<TransformComponent>(rider).position.y - registry.get<TransformComponent>(lift).position.y;
                lowest = std::min(lowest, above);
                highest = std::max(highest, above);
            }
        }
        CHECK_MSG(registry.get<CharacterControllerComponent>(rider).state.grounded, name + ": the rider is still on the lift");
        if (liftAddedLast) {
            CHECK_MSG(highest - lowest < 1.0e-3f, name + ": the rider's height above the lift does not move (" + std::to_string(lowest) + " to " + std::to_string(highest) + ")");
        } else {
            CHECK_MSG(highest - lowest > 0.02f && highest - lowest < 0.045f, name + ": the rider lags by one move of the lift, a tick of 1.2 m/s each way (" + std::to_string(lowest) + " to " + std::to_string(highest) + ")");
        }
    }
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// THE SAMPLE PLUGIN'S AUDIO SCRIPT (S11, ABI 14.9): AudioDemoScript plays a one-shot from where its entity stands on a timer (`interval` ticks, 90 by default), and from the AUDIO
// LEDGER'S answer alone decides what to do next: it counts the tick on which each sound is reported finished, and starts the next only once none is. The clip is made known to the ledger
// (a length of 1600 frames at 48 kHz is two ticks of 1/60 s), so the run needs neither the file nor a device, and it is the same run on every machine.
static float stateOf(entt::registry& registry, entt::entity entity, const char* name) {
    for (const auto& [key, value] : registry.get<ScriptComponent>(entity).state) {
        if (key == name) return value;
    }
    return -1.0f;
}

static void testTheSamplePluginsAudioScriptPlaysThroughTheLedgerAndCountsWhatEnded() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("AudioDemoScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the audio script");
        ScriptRegistry::Get().UnregisterPluginScripts();
        return;
    }
    AudioClipInfo::Clear();
    AudioClipInfo::Remember("assets/audio/ambient.wav", AudioClipInfo::Info{1600, 48000, 1});
    constexpr float kTick = 1.0f / 60.0f;

    struct Result { float started, finished; AudioHandle next; };
    const auto run = [&](int ticks, float interval, std::vector<AudioLedger::Command>* commands) {
        entt::registry registry;
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity).position = glm::vec3(4.0f, 5.0f, 6.0f);
        auto& script = registry.emplace<ScriptComponent>(entity);
        script.scriptName = "AudioDemoScript";
        if (interval != 0.0f) script.parameters.emplace_back("interval", interval);
        AudioLedger::For(registry).SetEngineAttached(true);   // so that the engine's half keeps what the script asked of it
        for (int t = 0; t < ticks; ++t) {
            ScriptEngine::Update(registry, kTick);
            AudioLedger::Tick(registry, kTick);
        }
        if (commands) *commands = AudioLedger::For(registry).TakeCommands();
        return Result{stateOf(registry, entity, "started"), stateOf(registry, entity, "finished"), AudioLedger::For(registry).NextHandle()};
    };

    // Every third tick a sound is started, if none is playing: ticks 0, 3 and 6 start one (the clip is two ticks long, so each is over by the next start), and the edge is seen at ticks 2, 5 and 8.
    std::vector<AudioLedger::Command> commands;
    const Result nine = run(9, 3.0f, &commands);
    CHECK_EQ(nine.started, 3.0f);
    CHECK_EQ(nine.finished, 3.0f);
    CHECK_EQ(nine.next, 4u);   // three handles were minted, from 1
    CHECK_EQ(commands.size(), size_t{3});
    for (const AudioLedger::Command& c : commands) {
        CHECK(c.kind == AudioLedger::Command::Kind::Play);
        CHECK(c.path == "assets/audio/ambient.wav");
        CHECK(c.positional);   // from where the entity stands
        CHECK(c.position == glm::vec3(4.0f, 5.0f, 6.0f));
    }
    // Eight ticks: the third sound has been started and has not been seen to end.
    const Result eight = run(8, 3.0f, nullptr);
    CHECK_EQ(eight.started, 3.0f);
    CHECK_EQ(eight.finished, 2.0f);
    // The default interval is 90 ticks: one sound in the first 90 ticks, the second at the tick 90.
    CHECK_EQ(run(90, 0.0f, nullptr).started, 1.0f);
    CHECK_EQ(run(91, 0.0f, nullptr).started, 2.0f);
    // And an interval that is none (below 1) plays nothing at all, which a script that divided by it would not survive.
    CHECK_EQ(run(10, -1.0f, nullptr).started, 0.0f);
}

// The sample plugin's PadPresenceScript (S12, ABI 14.10): a plugin-built script reading padConnected through the real table, and shaking pad 0 on the Interact action, on the real
// engine's input. The count and the mask are per-entity state, which is hashed.
static void testTheSamplePluginsPadPresenceScriptCountsThePadsAndShakesOnInteract() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("PadPresenceScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with PadPresenceScript");
        return;
    }
    Input::LoadDefaultBindings();          // Interact is the E key and the X button
    Input::IgnoreLiveDevices(false);
    Input::SetWindowFocused(true);
    RawInputState idle;
    idle.pads[0].connected = true;
    idle.pads[0].canRumble = true;
    idle.pads[2].connected = true;
    Input::Update(RawInputState{});
    Input::StopRumble(-1);
    RumbleCommand sink[Pad::kMaxPads];
    Input::AdvanceRumble(50000.0, sink);   // forget any earlier suite's commands
    Input::Update(idle);
    Input::BeginTickInput();

    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& script = registry.emplace<ScriptComponent>(entity);
    script.scriptName = "PadPresenceScript";
    script.isEnabled = true;

    // A tick with nobody pressing anything: the pads are counted, and nothing shakes.
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_EQ(scriptStateOf(registry, entity, "padMask"), 5.0f);       // slots 0 and 2
    CHECK_EQ(scriptStateOf(registry, entity, "pads"), 2.0f);
    CHECK_EQ(Input::AdvanceRumble(50000.25, sink), 0u);

    // Interact goes down in one frame and the next tick owns the edge: pad 0 is asked to shake, the script's defaults (0.8 heavy, 0.4 light).
    RawInputState pressed = idle;
    pressed.keys[Key::E] = true;
    Input::Update(pressed);
    Input::BeginTickInput();
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_EQ(Input::AdvanceRumble(50000.5, sink), 0b1u);
    CHECK_EQ(sink[0].low, 0.8f);
    CHECK_EQ(sink[0].high, 0.4f);

    // The pads going away changes what the next tick counts.
    Input::Update(RawInputState{});
    Input::BeginTickInput();
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_EQ(scriptStateOf(registry, entity, "pads"), 0.0f);

    Input::StopRumble(-1);
    Input::AdvanceRumble(50001.0, sink);
}

// The sample SettingsMenuScript (S14), loaded for real: it finds three widgets by name, turns navigation on and focuses the volume slider on its first tick, and hears each edit on the
// tick that has it, keeping what it heard in its own state. The edits are made the way the pointer's pass makes them (a latched write, then the tick's latch), and a tick
// with no edit hears nothing. The widgets it enables and the scale it sets are the registry's, which this reads back.
static void testTheSampleSettingsMenuHearsItsWidgetsOnTheTicksThatHaveTheEdit() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("SettingsMenuScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the settings menu script");
        return;
    }

    entt::registry registry;
    const auto menu = registry.create();
    registry.emplace<TransformComponent>(menu);
    registry.emplace<TagComponent>(menu, "Menu");
    auto& script = registry.emplace<ScriptComponent>(menu);
    script.scriptName = "SettingsMenuScript";
    script.isEnabled = true;
    const auto volume = registry.create();
    registry.emplace<TagComponent>(volume, "MusicVolume");
    {
        auto& slider = registry.emplace<UISliderComponent>(volume);
        slider.value = 0.5f;
    }
    const auto muted = registry.create();
    registry.emplace<TagComponent>(muted, "Muted");
    registry.emplace<UIToggleComponent>(muted);
    const auto scale = registry.create();
    registry.emplace<TagComponent>(scale, "MenuScale");
    {
        auto& slider = registry.emplace<UISliderComponent>(scale);
        slider.minValue = 0.75f;
        slider.maxValue = 1.5f;
        slider.step = 0.25f;
        slider.value = 1.0f;
    }

    const auto stateOf = [&](const char* name, float fallback) {
        const auto& state = registry.get<ScriptComponent>(menu).state;
        const auto found = std::find_if(state.begin(), state.end(), [&](const auto& entry) { return entry.first == name; });
        return found == state.end() ? fallback : found->second;
    };
    const auto tick = [&] {
        UIInput::BeginTickClicks(registry);
        ScriptEngine::Update(registry, 1.0f / 60.0f);
    };

    tick();
    const auto* navigation = registry.ctx().find<UICanvas::UINavigationSettings>();
    CHECK_MSG(navigation != nullptr && navigation->enabled, "the first tick turns focus navigation on");
    const auto* focus = registry.ctx().find<UICanvas::UINavigationState>();
    CHECK_MSG(focus != nullptr && focus->focused == volume && !focus->ringVisible, "and focuses the volume slider without showing the ring");
    CHECK_MSG(stateOf("volume", -1.0f) == 0.5f && stateOf("muted", -1.0f) == 0.0f && stateOf("scale", -1.0f) == 1.0f, "and takes the values it starts with");
    CHECK_MSG(stateOf("changes", 0.0f) == 0.0f, "no edit yet");

    // A drag of the volume slider, as the pointer pass makes it: a latched write, then the tick's latch.
    UIInput::SetSliderValue(registry, volume, 0.25f, true);
    tick();
    CHECK_MSG(stateOf("volume", -1.0f) == 0.25f && stateOf("changes", 0.0f) == 1.0f, "the tick with the edit hears it and keeps the value");
    tick();
    CHECK_MSG(stateOf("changes", 0.0f) == 1.0f, "the next tick, with none, hears nothing");

    // Moving the slider with no latch (a write the game made, or a drag in progress this frame) is not an edit.
    UIInput::SetSliderValue(registry, volume, 0.9f, false);
    tick();
    CHECK_MSG(stateOf("volume", -1.0f) == 0.25f && stateOf("changes", 0.0f) == 1.0f, "an unlatched write is not heard");
    UIInput::SetSliderValue(registry, volume, 0.25f, false);

    // The mute toggle greys the slider out, and un-muting gives it back.
    UIInput::ActivateToggle(registry, muted);
    tick();
    CHECK_MSG(stateOf("muted", -1.0f) == 1.0f && stateOf("changes", 0.0f) == 2.0f, "checking Muted is heard");
    CHECK_MSG(!registry.get<UISliderComponent>(volume).enabled, "and the volume slider is disabled by the script");
    CHECK_MSG(!registry.get<UISliderComponent>(volume).changedThisTick && !registry.get<UISliderComponent>(volume).changedPending, "which is not a change of the slider's value");
    UIInput::ActivateToggle(registry, muted);
    tick();
    CHECK_MSG(stateOf("muted", -1.0f) == 0.0f && registry.get<UISliderComponent>(volume).enabled, "unchecking it enables the slider again");

    // The scale slider sets the player's interface scale.
    CHECK_MSG(registry.ctx().find<UICanvas::UIScaleSettings>() == nullptr, "no scale settings before the player picks one");
    UIInput::SetSliderValue(registry, scale, 1.5f, true);
    tick();
    const auto* settings = registry.ctx().find<UICanvas::UIScaleSettings>();
    CHECK_MSG(stateOf("scale", -1.0f) == 1.5f && settings != nullptr && settings->userScale == 1.5f, "the scale slider sets UIScaleSettings::userScale");
    CHECK_MSG(stateOf("changes", 0.0f) == 4.0f, "and every edit was counted once");

    // Two edits on one tick are two changes, heard together.
    UIInput::SetSliderValue(registry, volume, 0.75f, true);
    UIInput::SetSliderValue(registry, scale, 1.0f, true);
    tick();
    CHECK_MSG(stateOf("volume", -1.0f) == 0.75f && stateOf("scale", -1.0f) == 1.0f && stateOf("changes", 0.0f) == 6.0f && settings->userScale == 1.0f, "two edits on one tick are both heard");
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// The same script handed a context an older engine would give it (no widgets block, no lookup, no data: ctx->widgets is null before 14.11): it returns and does nothing,
// where the guard's absence is a null dereference. (The first sweep of S14's statements found nothing holding the guard.)
static void testTheSampleSettingsMenuDoesNothingWithAContextThatHasNoWidgets() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("SettingsMenuScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the settings menu script");
        return;
    }
    const auto* entry = ScriptRegistry::Get().Find("SettingsMenuScript");
    SupersonicScriptContext ctx{};
    entry->update(&ctx);
    CHECK_MSG(ctx.widgets == nullptr && ctx.lookup == nullptr && ctx.data == nullptr, "a context with no widgets, no lookup and no data is returned from without a crash, and left as it was given");
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// The sample AnimationDemoScript (S18, ABI 14.12), loaded for real and run through the tick's own order (the flipbook events, the flipbooks, the tweens, then the scripts): it
// starts four tweens on a prop and one on itself, restarts the prop's spin each tick after it finished, counts the flipbook's authored events by query and restarts the flipbook
// each time it finished. Two runs of it agree to the hash, which is what the replay pin of tools/check.sh holds against the app.
namespace {

struct AnimationDemoWorld {
    entt::registry registry;
    entt::entity prop{entt::null};
    entt::entity strip{entt::null};
    entt::entity conductor{entt::null};

    AnimationDemoWorld() {
        prop = registry.create();
        registry.emplace<TransformComponent>(prop).position = glm::vec3(-3.0f, 0.5f, 0.0f);
        registry.emplace<TagComponent>(prop, "TweenProp");
        registry.emplace<MaterialComponent>(prop);

        strip = registry.create();
        registry.emplace<TransformComponent>(strip);
        registry.emplace<TagComponent>(strip, "SpriteStrip");
        auto& sprite = registry.emplace<SpriteAnimationComponent>(strip);
        sprite.columns = 4;
        sprite.rows = 1;
        sprite.framesPerSecond = 6.0f;
        sprite.loop = false;
        registry.emplace<SpriteEventsComponent>(strip).events = {{1, "step"}, {3, "land"}};

        conductor = registry.create();
        registry.emplace<TransformComponent>(conductor);
        registry.emplace<TagComponent>(conductor, "Conductor");
        auto& script = registry.emplace<ScriptComponent>(conductor);
        script.scriptName = "AnimationDemoScript";
        script.isEnabled = true;
        script.parameters = {{"duration", 2.0f}, {"easing", 23.0f}};
    }

    // The engine's tick, in the order of its `sprites` and `scripts` steps.
    void tick() {
        const float step = 1.0f / 60.0f;
        SpriteEvents::Collect(registry, step);
        SpriteAnimationSystem::Update(registry, step);
        TweenSystem::Update(registry, step);
        ScriptEngine::Update(registry, step);
        ScriptEngine::ApplyPendingCommands(registry);
    }

    float stateOf(const char* name, float fallback = -1.0f) const {
        const auto& state = registry.get<ScriptComponent>(conductor).state;
        const auto found = std::find_if(state.begin(), state.end(), [&](const auto& entry) { return entry.first == name; });
        return found == state.end() ? fallback : found->second;
    }
};

}  // namespace

static void testTheSampleAnimationDemoStartsTweensAndCountsTheFlipbooksEvents() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("AnimationDemoScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the animation demo script");
        return;
    }
    AnimationDemoWorld world;

    world.tick();
    const auto* propTweens = world.registry.try_get<TweenComponent>(world.prop);
    CHECK_MSG(propTweens != nullptr && propTweens->tweens.size() == 4u, "the first tick started a position, a scale, a tint and a rotation tween on the prop");
    const auto* ownTweens = world.registry.try_get<TweenComponent>(world.conductor);
    CHECK_MSG(ownTweens != nullptr && ownTweens->tweens.size() == 1u && ownTweens->tweens[0].target == TweenTarget::StateValue && ownTweens->tweens[0].name == "phase",
              "and a state tween on its own `phase`");
    CHECK_MSG(world.stateOf("started") == 1.0f && world.stateOf("spin") == 4.0f, "and remembered that it started and the id of the spin (the fourth tween of the prop)");
    CHECK_MSG(world.registry.get<TransformComponent>(world.prop).position.x == -3.0f, "the first value of the position tween is where the prop already stood");
    if (propTweens == nullptr || propTweens->tweens.empty()) {   // nothing started: the rest would read what is not there
        ScriptRegistry::Get().UnregisterPluginScripts();
        return;
    }

    // A second of simulation time in: the position tween is OutBack of one half of its two seconds, the phase is half way round.
    for (int i = 0; i < 59; ++i) world.tick();
    const auto* running = world.registry.try_get<TweenComponent>(world.prop);
    const float elapsed = (running && !running->tweens.empty()) ? running->tweens[0].elapsed : -1.0f;
    CHECK_MSG(elapsed > 0.98f && elapsed < 1.02f, "a second of ticks is a second of tween time");
    const float eased = Easing::Evaluate(23, elapsed / 2.0f);
    CHECK_NEAR(world.registry.get<TransformComponent>(world.prop).position.x, -3.0f * (1.0f - eased) + 3.0f * eased);
    CHECK_NEAR(world.stateOf("phase"), elapsed / 2.0f);
    CHECK_MSG(world.stateOf("steps", 0.0f) >= 1.0f && world.stateOf("lands", 0.0f) >= 1.0f, "and the flipbook's step and land events were counted on the ticks that entered them");

    // The turn completes (a Once tween of two seconds) and the next begins: the finish is read for one tick and counted once.
    for (int i = 0; i < 70; ++i) world.tick();
    CHECK_EQ(world.stateOf("spins", 0.0f), 1.0f);
    for (int i = 0; i < 120; ++i) world.tick();
    CHECK_EQ(world.stateOf("spins", 0.0f), 2.0f);
    const float finishes = world.stateOf("finishes", 0.0f);
    const float steps = world.stateOf("steps", 0.0f);
    const float lands = world.stateOf("lands", 0.0f);
    CHECK_MSG(finishes >= 4.0f, "the flipbook ran out and was restarted by the script at least four times in three seconds and a bit");
    CHECK_MSG(steps >= finishes && steps <= finishes + 1.0f && lands >= finishes && lands <= finishes + 1.0f, "one step event and one land event per run, the last run perhaps unfinished");

    // The prop's position ping-pongs: after four seconds it is back at the start.
    // (checked with the replay pin as well: tools/check.sh replay holds the checkpoints of this scene.)
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// Two runs of the same world agree to the hash on every tick: the script's state, the tweens and the flipbook's clock are all in it.
static void testTheSampleAnimationDemoRunsTheSameTwiceToTheHash() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("AnimationDemoScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the animation demo script");
        return;
    }
    AnimationDemoWorld first;
    AnimationDemoWorld second;
    bool agreed = true;
    uint64_t firstHash = 0;
    uint64_t emptyHash = StateHash::Compute(first.registry);
    for (int i = 0; i < 200; ++i) {
        first.tick();
        second.tick();
        firstHash = StateHash::Compute(first.registry);
        if (firstHash != StateHash::Compute(second.registry)) agreed = false;
    }
    CHECK_MSG(agreed, "two runs of the same world hash the same on every tick");
    CHECK_MSG(firstHash != emptyHash, "and the hash moved: tweens, flipbook and script state are in it");
    // A tween that is not running is not in the hash: stop them all and the prop's tween component goes.
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(first.registry);
    blocks.animationEx.tweenStop(blocks.animationEx.opaque, ScriptEngine::TokenOf(first.registry, first.prop), 0);
    CHECK_MSG(first.registry.try_get<TweenComponent>(first.prop) == nullptr, "stopping the last tween removes the component");
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// A context an older engine would give it (no animation block): it returns and does nothing.
static void testTheSampleAnimationDemoDoesNothingWithAContextThatHasNoAnimationBlock() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("AnimationDemoScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the animation demo script");
        return;
    }
    const auto* entry = ScriptRegistry::Get().Find("AnimationDemoScript");
    SupersonicScriptContext ctx{};
    entry->update(&ctx);
    CHECK_MSG(ctx.animationEx == nullptr && ctx.lookup == nullptr && ctx.data == nullptr, "a context with no animation block, no lookup and no data is returned from without a crash, and left as it was given");
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// What the mutation pass found alive in the sample (docs/planning/2026-12-18-s18-mutants/): the prop's position TURNS BACK (a ping-pong: at two and a half seconds of a two second
// sweep it is three quarters of the way, not a quarter), and the script counts the events of ITS flipbook and not of every flipbook that has a track of the same names.
static void testTheSampleAnimationDemoTurnsBackAndCountsOnlyItsOwnFlipbook() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("AnimationDemoScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the animation demo script");
        return;
    }
    AnimationDemoWorld alone;
    AnimationDemoWorld crowded;
    // A second flipbook with the same track, run the same way, that the script must not count: it enters the same cells on the same ticks and finishes on the same one.
    const entt::entity decoy = crowded.registry.create();
    crowded.registry.emplace<TransformComponent>(decoy);
    crowded.registry.emplace<TagComponent>(decoy, "Decoy");
    auto& sprite = crowded.registry.emplace<SpriteAnimationComponent>(decoy);
    sprite.columns = 4;
    sprite.rows = 1;
    sprite.framesPerSecond = 6.0f;
    sprite.loop = false;
    crowded.registry.emplace<SpriteEventsComponent>(decoy).events = {{1, "step"}, {3, "land"}};

    for (int i = 0; i < 150; ++i) alone.tick();
    const auto* tweens = alone.registry.try_get<TweenComponent>(alone.prop);
    const float elapsed = (tweens && !tweens->tweens.empty()) ? tweens->tweens[0].elapsed : -1.0f;
    CHECK_MSG(elapsed > 2.4f && elapsed < 2.6f, "the position tween has run two and a half seconds and has not wrapped: " + std::to_string(elapsed));
    const float back = Easing::Evaluate(23, (4.0f - elapsed) / 2.0f);
    CHECK_NEAR(alone.registry.get<TransformComponent>(alone.prop).position.x, -3.0f * (1.0f - back) + 3.0f * back);

    for (int i = 0; i < 100; ++i) alone.tick();
    for (int i = 0; i < 250; ++i) crowded.tick();
    CHECK_MSG(alone.stateOf("finishes", 0.0f) >= 4.0f, "(the flipbook ran out several times)");
    CHECK_EQ(crowded.stateOf("steps", 0.0f), alone.stateOf("steps", 0.0f));
    CHECK_EQ(crowded.stateOf("lands", 0.0f), alone.stateOf("lands", 0.0f));
    CHECK_EQ(crowded.stateOf("finishes", 0.0f), alone.stateOf("finishes", 0.0f));
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// The sample CameraDemoScript (S16, ABI 14.14), loaded for real, run with the rig as the tick runs them (the script pass, then CameraFollowSystem::Update): the runner paces right, and
// at the end it reached the camera is shaken (trauma) and asked for the near height (the rig's zoomTarget), the runner faces back (scale.x), and at tick 130 it jumps home and the
// camera is cut onto it in the same tick, exactly, where the rig's smoothing had it a long way behind.
static void testTheSampleCameraDemoScriptShakesZoomsAndCutsThroughTheCameraBlock() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("CameraDemoScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the camera demo script");
        return;
    }

    entt::registry registry;
    EntityIds::Attach(registry);
    const auto runner = registry.create();
    registry.emplace<TransformComponent>(runner);
    EntityIds::Assign(registry, runner);
    auto& script = registry.emplace<ScriptComponent>(runner);
    script.scriptName = "CameraDemoScript";
    script.isEnabled = true;
    const auto camera = registry.create();
    {
        auto& view = registry.emplace<CameraComponent>(camera);
        view.projection = CameraComponent::Projection::Orthographic;
        view.orthoHeight = 10.0f;
        view.isPrimary = true;
        auto& rig = registry.emplace<CameraFollowComponent>(camera);
        rig.target.id = EntityIds::Of(registry, runner);
        rig.model = CameraFollowComponent::Model::Damped;
        rig.smoothTime = 0.5f;
        rig.traumaDecay = 0.0f;
        rig.minOrthoHeight = 4.0f;
        rig.maxOrthoHeight = 12.0f;
    }

    const auto stateOf = [&](const char* name, float fallback) {
        const auto& state = registry.get<ScriptComponent>(runner).state;
        const auto found = std::find_if(state.begin(), state.end(), [&](const auto& entry) { return entry.first == name; });
        return found == state.end() ? fallback : found->second;
    };

    int turnTick = -1;
    float cameraBeforeCut = 0.0f;
    float cameraAtCut = -1.0f;
    float runnerAtCut = -1.0f;
    for (int tick = 1; tick <= 140; ++tick) {
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        if (tick == 129) cameraBeforeCut = registry.get<CameraComponent>(camera).position.x;
        CameraFollowSystem::Update(registry, 1.0f / 60.0f);
        if (turnTick < 0 && stateOf("turns", 0.0f) >= 1.0f) {
            turnTick = tick;
            const auto& rig = registry.get<CameraFollowComponent>(camera);
            CHECK_MSG(rig.trauma > 0.3f && rig.trauma <= 0.35f, "the turn shook the camera by the 0.35 the script asked: trauma " + std::to_string(rig.trauma));
            CHECK_EQ(rig.zoomTarget, 6.0f);
            CHECK_MSG(registry.get<TransformComponent>(runner).scale.x < 0.0f, "and the runner faces back, which is what a look-ahead that reads the facing follows");
            CHECK_MSG(registry.get<TransformComponent>(runner).position.x == 8.0f, "it was put on the end it reached");
        }
        if (tick == 130) {
            cameraAtCut = registry.get<CameraComponent>(camera).position.x;
            runnerAtCut = registry.get<TransformComponent>(runner).position.x;
        }
    }
    CHECK_MSG(turnTick >= 79 && turnTick <= 82, "the runner turned about 80 ticks in (8 units at 6 a second): " + std::to_string(turnTick));
    CHECK_MSG(runnerAtCut == 0.0f, "at tick 130 the runner jumped home: " + std::to_string(runnerAtCut));
    CHECK_MSG(cameraBeforeCut > 1.0f, "where the damped camera was still a long way behind: " + std::to_string(cameraBeforeCut));
    CHECK_MSG(cameraAtCut == 0.0f, "and the cut put the camera exactly on it in the same tick: " + std::to_string(cameraAtCut));
    CHECK_MSG(stateOf("dir", 0.0f) == 1.0f, "which sends it back the way it first went");
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// The sample EmitterDemoScript (X6, ABI 14.13), loaded for real: it plays its own entity's emitter on its first tick, asks for a burst every `interval` ticks, pauses and plays again at
// the ticks it is told, and stops and clears at the last. The frame's particle update is run beside it (as the app does after the ticks), which is what spends the bursts: the script only
// asks, and what it reads back is its own state.
static void testTheSampleEmitterDemoDrivesAnEmitterThroughTheEmitterBlock() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("EmitterDemoScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the emitter demo script");
        return;
    }

    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& emitter = registry.emplace<ParticleEmitterComponent>(entity);
    emitter.maxParticles = 256;
    emitter.emitRate = 0.0f;   // the only particles are the script's bursts
    emitter.particleLifetime = 1000.0f;
    emitter.playOnAwake = false;
    auto& script = registry.emplace<ScriptComponent>(entity);
    script.scriptName = "EmitterDemoScript";
    script.isEnabled = true;
    script.parameters.emplace_back("interval", 10.0f);
    script.parameters.emplace_back("count", 5.0f);
    script.parameters.emplace_back("pauseAt", 15.0f);
    script.parameters.emplace_back("resumeAt", 20.0f);
    script.parameters.emplace_back("stopAt", 25.0f);

    const auto stateOf = [&](const char* name, float fallback) {
        const auto& state = registry.get<ScriptComponent>(entity).state;
        const auto found = std::find_if(state.begin(), state.end(), [&](const auto& entry) { return entry.first == name; });
        return found == state.end() ? fallback : found->second;
    };
    const auto live = [&] {
        size_t count = 0;
        for (const Particle& particle : emitter.particles) count += particle.active ? 1u : 0u;
        return count;
    };
    const auto tick = [&] {
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        ParticleSystem::Update(registry, 1.0f / 60.0f);
    };

    CHECK_MSG(emitter.playState == EmitterPlayState::Idle, "the premise: an emitter with playOnAwake off waits");
    tick();   // ticks 0
    CHECK_MSG(emitter.playState == EmitterPlayState::Playing, "the first tick plays the emitter");
    for (int i = 1; i <= 9; ++i) tick();   // ticks 1 to 9
    CHECK_MSG(live() == 0u && stateOf("bursts", 0.0f) == 0.0f, "and nothing is thrown before the first interval has passed");
    tick();   // ticks 10: the first burst, spent by the frame's update that follows it
    CHECK_MSG(stateOf("bursts", 0.0f) == 1.0f && live() == 5u, "the tick that is the interval asks for five and the frame's update throws them");
    for (int i = 11; i <= 14; ++i) tick();
    tick();   // ticks 15: pauses
    CHECK_MSG(emitter.playState == EmitterPlayState::Paused && live() == 5u, "at pauseAt it pauses, and the five particles are still there");
    for (int i = 16; i <= 19; ++i) tick();
    tick();   // ticks 20: a burst (interval) is asked of the paused emitter, and play resumes it in the same tick
    CHECK_MSG(emitter.playState == EmitterPlayState::Playing, "at resumeAt it plays again");
    CHECK_MSG(stateOf("bursts", 0.0f) == 2.0f && live() == 10u, "and the burst the paused emitter had been waiting for is thrown");
    for (int i = 21; i <= 24; ++i) tick();
    tick();   // ticks 25: stops and clears
    CHECK_MSG(emitter.playState == EmitterPlayState::Stopped && live() == 0u, "at stopAt it stops and clears");
    CHECK_MSG(stateOf("ticks", 0.0f) == 26.0f, "and it has run twenty-six ticks");
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// The sample's `count` is a float parameter and `burst` takes an int: a count past what an int holds, or one that is not a number, was converted without a check (undefined
// behaviour; on x86 it came out as INT_MIN, which the block refuses, and on an ARM CPU as INT_MAX), in the sample plugin games copy. It is clamped before the
// conversion now: a huge count is a burst as large as the pool, and a count that is not a number, or is negative, asks for nothing.
static void testTheSampleEmitterDemosCountIsClampedBeforeItBecomesAnInt() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("EmitterDemoScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the emitter demo script");
        return;
    }
    struct Row {
        float count;
        size_t want;
        const char* name;
    };
    const Row rows[] = {
        {12.0f, 12u, "an ordinary count"},
        {1.0e10f, 256u, "a count past an int is as large as the pool"},
        {std::numeric_limits<float>::infinity(), 256u, "an infinite count too"},
        {-5.0f, 0u, "a negative count asks for nothing"},
        {std::nanf(""), 0u, "a count that is not a number asks for nothing"},
    };
    for (const Row& row : rows) {
        entt::registry registry;
        const auto entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        auto& emitter = registry.emplace<ParticleEmitterComponent>(entity);
        emitter.maxParticles = 256;
        emitter.emitRate = 0.0f;
        emitter.particleLifetime = 1000.0f;
        emitter.playOnAwake = false;
        auto& script = registry.emplace<ScriptComponent>(entity);
        script.scriptName = "EmitterDemoScript";
        script.isEnabled = true;
        script.parameters.emplace_back("interval", 1.0f);
        script.parameters.emplace_back("count", row.count);
        for (int i = 0; i < 2; ++i) {   // tick 0 plays, tick 1 is the first burst
            ScriptEngine::Update(registry, 1.0f / 60.0f);
            ParticleSystem::Update(registry, 1.0f / 60.0f);
        }
        size_t live = 0;
        for (const Particle& particle : emitter.particles) live += particle.active ? 1u : 0u;
        CHECK_MSG(live == row.want, std::string(row.name) + ": " + std::to_string(row.want) + " particles, got " + std::to_string(live));
    }
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// A context an older engine would give it (no emitter block, no data): the script returns and does nothing, where the guard's absence is a null dereference.
static void testTheSampleEmitterDemoDoesNothingWithAContextThatHasNoEmitterBlock() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("EmitterDemoScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the emitter demo script");
        return;
    }
    const auto* entry = ScriptRegistry::Get().Find("EmitterDemoScript");
    SupersonicScriptContext ctx{};
    entry->update(&ctx);
    CHECK_MSG(ctx.emitter == nullptr && ctx.data == nullptr, "a context with no emitter block and no data is returned from without a crash, and left as it was given");
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// The sample EffectDemoScript (S27, ABI 14.15), loaded for real: it plays assets/prefabs/SparkBurst.prefab at its own position through the effects block, with a colour, a count and a
// lifetime from its parameters, and stops what it finds by name at `stopAt`. The effect is made at the END of the tick that asked, and ends on a tick of the lifetime script's own count.
static void testTheSampleEffectDemoPlaysAndStopsEffectsThroughTheEffectsBlock() {
    ScriptEngine::RegisterBuiltInScripts();   // the prefab's own TimedDestroyScript; the suite's registry-state cases have all run by now
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("EffectDemoScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the effect demo script");
        return;
    }
    const auto sparks = [](entt::registry& registry) {
        std::vector<entt::entity> found;
        for (const auto entity : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(entity).tag == "SparkBurst") found.push_back(entity);
        }
        return found;
    };
    const auto tick = [](entt::registry& registry) {
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        ScriptEngine::ApplyPendingCommands(registry);
    };
    const auto makeDemo = [](entt::registry& registry, std::initializer_list<std::pair<const char*, float>> parameters) {
        EntityIds::Attach(registry);
        const auto entity = registry.create();
        registry.emplace<TagComponent>(entity, "Demo");
        auto& transform = registry.emplace<TransformComponent>(entity);
        transform.position = glm::vec3(1.0f, 2.0f, 3.0f);
        EntityIds::Assign(registry, entity);
        auto& script = registry.emplace<ScriptComponent>(entity);
        script.scriptName = "EffectDemoScript";
        script.isEnabled = true;
        for (const auto& [name, value] : parameters) script.parameters.emplace_back(name, value);
        return entity;
    };
    const auto stateOf = [](entt::registry& registry, entt::entity entity, const char* name) {
        const auto& state = registry.get<ScriptComponent>(entity).state;
        const auto found = std::find_if(state.begin(), state.end(), [&](const auto& entry) { return entry.first == name; });
        return found == state.end() ? -1.0f : found->second;
    };

    // Played with the parameters it was given: one effect, where the script stands, as 0.5 of the counts, in the tint, living a quarter of a second.
    {
        entt::registry registry;
        const auto demo = makeDemo(registry, {{"interval", 1000.0f}, {"scale", 0.5f}, {"life", 0.25f}, {"red", 0.25f}, {"green", 0.5f}, {"blue", 0.75f}, {"alpha", 0.5f}});
        CHECK_MSG(sparks(registry).empty(), "the premise: nothing is playing");
        tick(registry);
        const auto found = sparks(registry);
        CHECK_MSG(found.size() == 1u, "the first tick plays one effect, made at the end of that tick");
        if (found.size() != 1u) {
            ScriptRegistry::Get().UnregisterPluginScripts();
            return;
        }
        const entt::entity effect = found.front();
        CHECK_MSG(registry.get<TransformComponent>(effect).position == glm::vec3(1.0f, 2.0f, 3.0f), "at the script's own position");
        const auto& emitter = registry.get<ParticleEmitterComponent>(effect);
        CHECK_MSG(emitter.maxParticles == 32u && emitter.bursts.size() == 1u && emitter.bursts[0].count == 12u, "with half the prefab's 64 particles and its burst of 24 halved");
        CHECK_MSG(emitter.startColor == glm::vec4(0.25f, 0.5f, 0.75f, 0.5f) && emitter.endColor == glm::vec4(0.25f, 0.5f, 0.75f, 0.0f), "in the tint, the alphas scaled by the half");
        const auto& life = registry.get<ScriptComponent>(effect);
        CHECK_MSG(life.scriptName == "TimedDestroyScript" && life.parameters.size() == 1u && life.parameters[0].second == 0.25f, "and the lifetime it was given in place of the prefab's second");
        CHECK_MSG(stateOf(registry, demo, "played") == 1.0f, "the script counted the one it asked for");
        int gone = 0;
        for (int t = 1; t <= 60 && gone == 0; ++t) {
            tick(registry);
            if (!registry.valid(effect)) gone = t;
        }
        CHECK_MSG(gone == 15, "it ends on the fifteenth tick after it was made: " + std::to_string(gone));
    }

    // Played as authored (no parameter changes the prefab), and stopped at tick 5 by name: the emitters stop at once and the effect ends 36 ticks (0.6 s) after the stop.
    {
        entt::registry registry;
        makeDemo(registry, {{"interval", 1000.0f}, {"stopAt", 5.0f}});
        tick(registry);   // tick 0
        const auto found = sparks(registry);
        CHECK_MSG(found.size() == 1u, "one effect");
        if (found.size() != 1u) {
            ScriptRegistry::Get().UnregisterPluginScripts();
            return;
        }
        const entt::entity effect = found.front();
        CHECK_MSG(registry.get<ParticleEmitterComponent>(effect).maxParticles == 64u && registry.get<ScriptComponent>(effect).parameters[0].second == 1.0f,
                  "with no parameter set it is the prefab as authored");
        for (int t = 1; t <= 4; ++t) tick(registry);
        CHECK_MSG(registry.get<ParticleEmitterComponent>(effect).playState != EmitterPlayState::Stopped, "still emitting before stopAt");
        tick(registry);   // tick 5: asks to stop
        CHECK_MSG(registry.get<ParticleEmitterComponent>(effect).playState == EmitterPlayState::Stopped, "stopped by the end of tick 5");
        int t = 6;
        for (; t < 40; ++t) tick(registry);
        CHECK_MSG(registry.valid(effect), "alive while its last particles finish");
        tick(registry);   // tick 40
        const bool aliveAt40 = registry.valid(effect);
        tick(registry);   // tick 41
        CHECK_MSG(aliveAt40 && !registry.valid(effect), "and gone on tick 41, five ticks run plus the thirty-six of its longest particle");
    }
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// A context an older engine would give it (no effects block, no data): the script returns and does nothing.
static void testTheSampleEffectDemoDoesNothingWithAContextThatHasNoEffectsBlock() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("EffectDemoScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the effect demo script");
        return;
    }
    const auto* entry = ScriptRegistry::Get().Find("EffectDemoScript");
    SupersonicScriptContext ctx{};
    entry->update(&ctx);
    CHECK_MSG(ctx.effects == nullptr && ctx.data == nullptr, "a context with no effects block and no data is returned from without a crash, and left as it was given");
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// The sample LevelSwitchScript (S19, ABI 14.16), loaded for real over the two sample scenes: a level's script counts its visit and writes which level it was into the globals, adds to the
// score every tick, and at tick 45 asks for assets/scenes/LevelSwitchNext.scene. As a Replace (mode 0) the whole world goes, the player with it; as a Switch (mode 1) the player, which
// the scene tags PersistOnLoad, stays. In both the globals are what the first level left them, and the second level's script READS them on its first tick: that is a number carried across
// a load by the engine and not by a static of the script's own.
static void testTheSampleLevelSwitchScriptCarriesItsGlobalsAcrossAReplaceAndASwitch() {
    ScriptEngine::RegisterBuiltInScripts();   // the player's BobScript; the suite's registry-state cases have all run by now
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("LevelSwitchScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the level switch script");
        return;
    }
    const auto find = [](entt::registry& registry, const char* name) {
        for (const entt::entity entity : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(entity).tag == name) return entity;
        }
        return entt::entity{entt::null};
    };
    // One frame of one tick, as the driver runs it: the scripts, the commands, and the frame's end where a requested load is applied.
    const auto frame = [](entt::registry& registry, SceneManager& scenes) {
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        ScriptEngine::ApplyPendingCommands(registry);
        SerializationResult result{};
        return scenes.ApplyPending(registry, result) && result.ok;
    };
    struct Run {
        bool loadedFirst{false};
        bool loadHappened{false};
        int loadFrame{-1};
        float visitsAtLoad{-1.0f};
        float scoreAtLoad{-1.0f};
        std::string lastAtLoad;
        bool playerAtLoad{false}, floor1AtLoad{false}, floor2AtLoad{false}, markerAtLoad{false};
        LoadMode modeAtLoad{LoadMode::Replace};
        float visitsAfter{-1.0f};
        float scoreAfter{-1.0f};
        std::string lastAfter;
        bool failedFlag{true};
        uint64_t hashAtLoad{0};
        uint64_t hashAfter{0};
        uint64_t hashAfterWithoutGlobals{0};
    };
    const auto run = [&](const char* first) {
        Run out;
        entt::registry registry;
        EntityIds::Attach(registry);
        SceneManager scenes;
        registry.ctx().emplace<SceneManager*>(&scenes);
        scenes.RequestLoad(first);
        SerializationResult loaded{};
        out.loadedFirst = scenes.ApplyPending(registry, loaded) && loaded.ok;
        if (!out.loadedFirst) return out;
        for (int f = 0; f < 120 && !out.loadHappened; ++f) {
            if (frame(registry, scenes)) {
                out.loadHappened = true;
                out.loadFrame = f;
            }
        }
        if (!out.loadHappened) return out;
        const GlobalState* store = GlobalState::Find(static_cast<const entt::registry&>(registry));
        if (store == nullptr) return out;
        out.visitsAtLoad = store->GetFloat("visits", -1.0f);
        out.scoreAtLoad = store->GetFloat("score", -1.0f);
        out.lastAtLoad = store->GetString("last");
        out.playerAtLoad = find(registry, "Player") != entt::null;
        out.floor1AtLoad = find(registry, "Level 1 Floor") != entt::null;
        out.floor2AtLoad = find(registry, "Level 2 Floor") != entt::null;
        out.markerAtLoad = find(registry, "Marker") != entt::null;
        if (const auto* info = registry.ctx().find<const SceneLoadInfo>()) out.modeAtLoad = info->mode;
        out.hashAtLoad = StateHash::Compute(registry);
        frame(registry, scenes);   // the next level's first tick
        out.visitsAfter = store->GetFloat("visits", -1.0f);
        out.scoreAfter = store->GetFloat("score", -1.0f);
        out.lastAfter = store->GetString("last");
        out.failedFlag = store->HasFloat("loadFailed");
        out.hashAfter = StateHash::Compute(registry);
        GlobalState::Find(registry)->Clear();
        out.hashAfterWithoutGlobals = StateHash::Compute(registry);
        return out;
    };

    // A Replace: the whole world goes.
    {
        const Run a = run("assets/scenes/LevelSwitchReplace.scene");
        CHECK_MSG(a.loadedFirst && a.loadHappened, "the first level loads from the repository root and its script asks for the next");
        CHECK_MSG(a.loadFrame == 45, "the request is made on the script's tick 45 and applied at the end of that frame: " + std::to_string(a.loadFrame));
        CHECK_MSG(a.modeAtLoad == LoadMode::Replace && !a.playerAtLoad && !a.floor1AtLoad && a.floor2AtLoad && a.markerAtLoad, "mode 0 replaced the world: the player and the first floor went, the second level's came");
        CHECK_MSG(a.visitsAtLoad == 1.0f && a.scoreAtLoad == 23.0f && a.lastAtLoad == "level1", "the globals are what the first level left them, across the load (46 ticks at half a point)");
        CHECK_MSG(a.visitsAfter == 2.0f && a.scoreAfter == 23.5f && a.lastAfter == "level2", "and the second level's first tick READS them: the second visit, the score carried on, the string of the second level");
        CHECK_MSG(!a.failedFlag, "no load failed");
        CHECK_MSG(a.hashAfter != a.hashAfterWithoutGlobals, "and they are in the hash");
        const Run b = run("assets/scenes/LevelSwitchReplace.scene");
        CHECK_MSG(a.hashAtLoad == b.hashAtLoad && a.hashAfter == b.hashAfter, "a second run of it is the same, to the hash, at the load and a tick after");
    }
    // A Switch: the tagged player stays and the second level's entities arrive around it.
    {
        const Run a = run("assets/scenes/LevelSwitchSwitch.scene");
        CHECK_MSG(a.loadedFirst && a.loadHappened && a.loadFrame == 45, "the same level with the player tagged asks at the same tick");
        CHECK_MSG(a.modeAtLoad == LoadMode::Switch && a.playerAtLoad && !a.floor1AtLoad && a.floor2AtLoad && a.markerAtLoad, "mode 1 switched: the player stayed, the first floor went, the second level's came");
        CHECK_MSG(a.visitsAtLoad == 1.0f && a.scoreAtLoad == 23.0f && a.lastAtLoad == "level1" && a.visitsAfter == 2.0f && a.scoreAfter == 23.5f && a.lastAfter == "level2",
                  "and the globals are carried the same");
        const Run replaced = run("assets/scenes/LevelSwitchReplace.scene");
        CHECK_MSG(a.hashAtLoad != replaced.hashAtLoad, "a world that kept its player is not the world that did not, to the hash");
    }
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// A context an older engine would give it (no globals block, no data): the script returns and does nothing.
static void testTheSampleLevelSwitchScriptDoesNothingWithAContextThatHasNoGlobalsBlock() {
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("LevelSwitchScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the level switch script");
        return;
    }
    const auto* entry = ScriptRegistry::Get().Find("LevelSwitchScript");
    SupersonicScriptContext ctx{};
    entry->update(&ctx);
    CHECK_MSG(ctx.globals == nullptr && ctx.data == nullptr, "a context with no globals block and no data is returned from without a crash, and left as it was given");
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// The sample ToolboxScript (ABI 14.19), loaded for real: an aiming shooter fires one projectile at a box in front of it, the shot stops there, leaves a decal on the box and adds its damage to the
// globals, the shot and the blast are drawn into the tick's debug layer, and a context with no blocks at all is returned from.
static void testTheSampleToolboxShootsABoxAndMarksIt() {
    ScriptEngine::RegisterBuiltInScripts();
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("ToolboxScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the toolbox script");
        return;
    }
    entt::registry registry;
    EntityIds::Attach(registry);
    registry.ctx().emplace<DebugTickLayer>();   // as the windowed app publishes it
    const entt::entity shooter = registry.create();
    registry.emplace<TagComponent>(shooter, "Shooter");
    registry.emplace<TransformComponent>(shooter);
    registry.emplace<PlayerAimComponent>(shooter);
    EntityIds::Assign(registry, shooter);
    ScriptComponent& script = registry.emplace<ScriptComponent>(shooter);
    script.scriptName = "ToolboxScript";
    script.isEnabled = true;
    script.parameters = {{"interval", 1000.0f}, {"spread", 0.0f}, {"speed", 30.0f}, {"blastAt", 2.0f}, {"radius", 3.0f}};

    glm::vec3 direction(0.0f);
    CHECK(PlayerAimSystem::Direction(registry, shooter, direction));
    const entt::entity box = registry.create();
    registry.emplace<TagComponent>(box, "Box");
    registry.emplace<TransformComponent>(box).position = glm::vec3(0.0f, 1.6f, 0.0f) + direction * 5.0f;
    registry.emplace<BoxColliderComponent>(box).size = glm::vec3(2.0f);
    EntityIds::Assign(registry, box);
    TransformSystem::UpdateWorldTransforms(registry);

    size_t lines = 0;
    bool blastDrawn = false;
    for (int t = 0; t < 30; ++t) {
        ProjectileSystem::Update(registry, 1.0f / 60.0f);
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        const size_t drawn = registry.ctx().get<DebugTickLayer>().shapes.OverlayVertices().size();
        lines += t == 0 ? drawn : 0;
        blastDrawn = blastDrawn || (t == 2 && drawn > 2);
        ScriptEngine::ApplyPendingCommands(registry);
    }
    const auto state = [&](const char* name) {
        for (const auto& [key, value] : registry.get<ScriptComponent>(shooter).state) {
            if (key == name) return value;
        }
        return 0.0f;
    };
    CHECK_EQ(state("ticks"), 30.0f);
    CHECK_EQ(state("shots"), 1.0f);
    CHECK_EQ(state("marks"), 1.0f);
    int decals = 0;
    for (const entt::entity decal : registry.view<DecalComponent>()) {
        (void)decal;
        ++decals;
    }
    CHECK_EQ(decals, 1);
    const GlobalState* store = GlobalState::Find(registry);
    CHECK(store != nullptr && store->GetFloat("damage", 0.0f) == 1.0f);
    CHECK_MSG(lines == 2 && blastDrawn, "the shot is a line on its tick and the blast a sphere on its tick");

    const auto* entry = ScriptRegistry::Get().Find("ToolboxScript");
    SupersonicScriptContext empty{};
    entry->update(&empty);
    CHECK_MSG(empty.data == nullptr, "a context with no blocks is returned from without a crash");
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// The sample ToolboxScript against a character with hit zones: the shot it fires meets the zone, not the capsule around the character, is worth that zone's multiplier, leaves no mark on the skinned
// surface and drops the character into a ragdoll. A projectile meets zones only when its prefab says so, so the sample's prefab has to.
static void testTheSampleToolboxShootsACharactersZoneAndDropsIt() {
    ScriptEngine::RegisterBuiltInScripts();
    HotReloadEngine plugin;
    if (!plugin.LoadInPlace(SUPERSONIC_TEST_SAMPLE_PLUGIN) || ScriptRegistry::Get().Find("ToolboxScript") == nullptr) {
        CHECK_MSG(false, "the sample plugin loads with the toolbox script");
        return;
    }
    AnimationLibrary library;
    entt::registry registry;
    EntityIds::Attach(registry);
    registry.ctx().insert_or_assign<AnimationLibrary*>(&library);
    const entt::entity shooter = registry.create();
    registry.emplace<TagComponent>(shooter, "Shooter");
    registry.emplace<TransformComponent>(shooter);
    registry.emplace<PlayerAimComponent>(shooter);
    EntityIds::Assign(registry, shooter);
    ScriptComponent& script = registry.emplace<ScriptComponent>(shooter);
    script.scriptName = "ToolboxScript";
    script.isEnabled = true;
    script.parameters = {{"interval", 1000.0f}, {"spread", 0.0f}, {"speed", 30.0f}};

    // The bender rig stands 2 m, its "Upper" joint a metre up: at y 0.6 that joint is at the eye's height, 5 m down the aim.
    glm::vec3 direction(0.0f);
    CHECK(PlayerAimSystem::Direction(registry, shooter, direction));
    const entt::entity hero = registry.create();
    registry.emplace<TagComponent>(hero, "Hero");
    registry.emplace<TransformComponent>(hero).position = glm::vec3(0.0f, 0.6f, 0.0f) + direction * 5.0f;
    registry.emplace<MeshComponent>(hero).filePath = "assets/models/bender.gltf";
    registry.emplace<SkinnedMeshComponent>(hero).skeletonID = library.Acquire("assets/models/bender.gltf");
    AnimatorComponent& animator = registry.emplace<AnimatorComponent>(hero);
    animator.simulated = true;
    animator.playing = false;
    BoxColliderComponent& box = registry.emplace<BoxColliderComponent>(hero);
    box.size = glm::vec3(0.7f, 2.0f, 0.7f);
    box.center = glm::vec3(0.0f, 1.0f, 0.0f);
    Hitbox chest;
    chest.joint = "Upper";
    chest.shape = HitboxShape::Sphere;
    chest.radius = 0.5f;
    chest.group = 2;
    chest.damage = 4.0f;
    registry.emplace<HitboxSetComponent>(hero).hitboxes = {chest};
    EntityIds::Assign(registry, hero);
    TransformSystem::UpdateWorldTransforms(registry);

    bool limp = false;
    for (int t = 0; t < 30; ++t) {
        ProjectileSystem::Update(registry, 1.0f / 60.0f);
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        ScriptEngine::ApplyPendingCommands(registry);
        limp = limp || RagdollSystem::IsRagdoll(registry, hero);
    }
    const auto state = [&](const char* name) {
        for (const auto& [key, value] : registry.get<ScriptComponent>(shooter).state) {
            if (key == name) return value;
        }
        return 0.0f;
    };
    const GlobalState* store = GlobalState::Find(registry);
    CHECK_EQ(state("shots"), 1.0f);
    CHECK_MSG(store != nullptr && store->GetFloat("damage", 0.0f) == 4.0f, "the shot is worth the zone it met: " + std::to_string(store != nullptr ? store->GetFloat("damage", 0.0f) : -1.0f));
    CHECK_MSG(store != nullptr && store->GetFloat("zoneDamage", 0.0f) == 4.0f, "and so is the instant ray");
    CHECK_EQ(state("drops"), 1.0f);
    CHECK_MSG(limp, "the character met in a zone goes into a ragdoll");
    int decals = 0;
    for (const entt::entity decal : registry.view<DecalComponent>()) {
        (void)decal;
        ++decals;
    }
    CHECK_MSG(decals == 0, "a skinned character takes no mark");
    ScriptRegistry::Get().UnregisterPluginScripts();
}

#else
static void testTheSamplePluginsAudioScriptPlaysThroughTheLedgerAndCountsWhatEnded() {}
static void testTheSamplePluginLoadsAndItsCharacterScriptMovesACharacter() {
    ::test::notChecked("test_scripts's sample-plugin case needs GameScripts (SUPERSONIC_TEST_SAMPLE_PLUGIN: a build with SUPERSONIC_BUILD_SCRIPT_PLUGIN=OFF, or a game's subproject, has none)");
}
static void testTheSamplePluginsCoyoteBufferFallLimitAndLift() {}
static void testTheLaterScriptRunsFirstAndASelfMovingLiftCarriesItsRiderExactlyOnlyWhenItRunsFirst() {}
static void testTheDefaultCutOfAReleasedJumpIsHalf() {}
static void testTheSamplePluginsPadPresenceScriptCountsThePadsAndShakesOnInteract() {}
static void testTheSampleSettingsMenuHearsItsWidgetsOnTheTicksThatHaveTheEdit() {}
static void testTheSampleSettingsMenuDoesNothingWithAContextThatHasNoWidgets() {}
static void testTheSampleAnimationDemoStartsTweensAndCountsTheFlipbooksEvents() {}
static void testTheSampleAnimationDemoRunsTheSameTwiceToTheHash() {}
static void testTheSampleAnimationDemoDoesNothingWithAContextThatHasNoAnimationBlock() {}
static void testTheSampleAnimationDemoTurnsBackAndCountsOnlyItsOwnFlipbook() {}
static void testTheSampleEmitterDemoDrivesAnEmitterThroughTheEmitterBlock() {}
static void testTheSampleEmitterDemosCountIsClampedBeforeItBecomesAnInt() {}
static void testTheSampleEmitterDemoDoesNothingWithAContextThatHasNoEmitterBlock() {}
static void testTheSampleCameraDemoScriptShakesZoomsAndCutsThroughTheCameraBlock() {}
static void testTheSampleEffectDemoPlaysAndStopsEffectsThroughTheEffectsBlock() {}
static void testTheSampleEffectDemoDoesNothingWithAContextThatHasNoEffectsBlock() {}
static void testTheSampleToolboxShootsABoxAndMarksIt() {}
static void testTheSampleToolboxShootsACharactersZoneAndDropsIt() {}
static void testTheSampleLevelSwitchScriptCarriesItsGlobalsAcrossAReplaceAndASwitch() {}
static void testTheSampleLevelSwitchScriptDoesNothingWithAContextThatHasNoGlobalsBlock() {}
#endif

// ---- S12: the pad calls of the input block, through the engine's own table ------------------------------------------------------------------------------------------

namespace {
struct PadProbe {
    int connected[6]{-9, -9, -9, -9, -9, -9};   // slots 0 to 3, then -1 and 4
    bool hadBlock{false};
} g_padProbe;

void padOutputProbe(SupersonicScriptContext* ctx) {
    g_padProbe.hadBlock = ctx->input != nullptr && ctx->input->padConnected != nullptr && ctx->input->rumble != nullptr && ctx->input->vibrate != nullptr;
    if (!g_padProbe.hadBlock) return;
    const SupersonicScriptInput* in = ctx->input;
    const int slots[6] = {0, 1, 2, 3, -1, 4};
    for (int i = 0; i < 6; ++i) g_padProbe.connected[i] = in->padConnected(in->opaque, slots[i]);
    in->rumble(in->opaque, 0, 0.7f, 0.3f, 2.0f);        // pad 0: heavy 0.7, light 0.3, two seconds
    in->vibrate(in->opaque, 0.5f, 0.25f);               // half a second at a quarter strength
}
} // namespace

// The three pad calls as the ENGINE'S table delivers them (S12, ABI 14.10), by a script registered in this suite and not by the sample plugin: padConnected answers per slot and nothing for a
// slot that is not one, rumble reaches the pad it names with its heavy and light strengths the right way round, and vibrate hands the phone its SECONDS first and its STRENGTH second.
static void testTheEnginesPadCallsReachTheInputWithTheirArgumentsInOrder() {
    ScriptRegistry::Get().Register("PadOutputProbe", &padOutputProbe, ScriptRegistry::Origin::Plugin);
    Input::LoadDefaultBindings();
    Input::IgnoreLiveDevices(false);
    Input::SetWindowFocused(true);
    Input::Update(RawInputState{});
    Input::StopRumble(-1);
    RumbleCommand sink[Pad::kMaxPads];
    Input::AdvanceRumble(60000.0, sink);
    float seconds = 0.0f, strength = 0.0f;
    while (Input::TakeVibrate(seconds, strength)) {}
    RawInputState raw;
    raw.pads[0].connected = true;
    raw.pads[0].canRumble = true;
    raw.pads[2].connected = true;
    Input::Update(raw);
    Input::BeginTickInput();

    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& script = registry.emplace<ScriptComponent>(entity);
    script.scriptName = "PadOutputProbe";
    script.isEnabled = true;
    g_padProbe = PadProbe{};
    ScriptEngine::Update(registry, 1.0f / 60.0f);

    CHECK_MSG(g_padProbe.hadBlock, "the context carries the three pad calls");
    CHECK_MSG(g_padProbe.connected[0] == 1 && g_padProbe.connected[1] == 0 && g_padProbe.connected[2] == 1 && g_padProbe.connected[3] == 0, "padConnected answers per slot");
    CHECK_MSG(g_padProbe.connected[4] == 0 && g_padProbe.connected[5] == 0, "and says no to a slot that is not one");

    CHECK_EQ(Input::AdvanceRumble(60000.5, sink), 0b1u);
    CHECK_EQ(sink[0].low, 0.7f);
    CHECK_EQ(sink[0].high, 0.3f);
    CHECK_MSG(Input::TakeVibrate(seconds, strength), "vibrate reached the phone's motor");
    CHECK_EQ(seconds, 0.5f);
    CHECK_EQ(strength, 0.25f);
    CHECK_MSG(!Input::TakeVibrate(seconds, strength), "once");

    Input::StopRumble(-1);
    Input::AdvanceRumble(60001.0, sink);
    ScriptRegistry::Get().UnregisterPluginScripts();
}

static void runTests() {
    testTheEnginesPadCallsReachTheInputWithTheirArgumentsInOrder();
    testTheLaterScriptRunsFirstAndASelfMovingLiftCarriesItsRiderExactlyOnlyWhenItRunsFirst();
    testAScriptMovesItsOwnEntityThroughTheCharacterBlock();
    testTheCharacterBlocksOtherCallsAndTheirRefusals();
    testTheCharacterCallsSeeWhatTheScriptJustSetAndTheStateIsWhole();
    testTheCharacterBlockWithNoBindingAnswersNothing();
    testTheSamplePluginLoadsAndItsCharacterScriptMovesACharacter();
    testTheSamplePluginsCoyoteBufferFallLimitAndLift();
    testTheSampleGraphScriptDrivesItsGraph();
    testTheDefaultCutOfAReleasedJumpIsHalf();
    testTheSamplePluginsAudioScriptPlaysThroughTheLedgerAndCountsWhatEnded();
    testTheSamplePluginsPadPresenceScriptCountsThePadsAndShakesOnInteract();
    testTheSampleSettingsMenuHearsItsWidgetsOnTheTicksThatHaveTheEdit();
    testTheSampleSettingsMenuDoesNothingWithAContextThatHasNoWidgets();
    testTheSampleAnimationDemoStartsTweensAndCountsTheFlipbooksEvents();
    testTheSampleAnimationDemoRunsTheSameTwiceToTheHash();
    testTheSampleAnimationDemoDoesNothingWithAContextThatHasNoAnimationBlock();
    testTheSampleAnimationDemoTurnsBackAndCountsOnlyItsOwnFlipbook();
    testTheSampleEmitterDemoDrivesAnEmitterThroughTheEmitterBlock();
    testTheSampleEmitterDemosCountIsClampedBeforeItBecomesAnInt();
    testTheSampleEmitterDemoDoesNothingWithAContextThatHasNoEmitterBlock();
    testTheSampleCameraDemoScriptShakesZoomsAndCutsThroughTheCameraBlock();
    testParametersAreAuthoredPerEntityAndStateSurvives();
    testParametersRoundTripAndStateDoesNot();
    testRegisterAndFind();
    testRejectsInvalidRegistrations();
    testScriptIsInvokable();
    testUnloadRemovesOnlyPluginScripts();
    testAnEngineThatOpenedNoModuleUnregistersNothingWhenItGoes();
    testReRegistrationReplacesPointer();
    testNamesAreSorted();
    testApiVersionIsPinned();
    testAScriptSetsTheTimeScaleAndRequestsAHitStopAndAHold();
    testAScriptDrawsThroughTheAbiAndTheHashSeesIt();
    testAScriptCanAskForAnotherScene();
    testARegisteredScriptHidesEveryKindOfElementAndReadsItsOwnWidgetWrite();
    testAScriptCanAskForTheConfinedPointer();
    testAScriptReadsContactDetailAndFiltersRays();
    testIsGroundedExCountsTheWorldGroundPlaneUnderEveryMask();
    testLayerMaskWarnsOncePerUnknownNameAndRemembersAtMost64();
    testLoadSceneWithoutAManagerIsHarmless();
    // Last: it registers the built-in scripts for the rest of the process, which the registry-state cases above count.
    testTheSampleEffectDemoDoesNothingWithAContextThatHasNoEffectsBlock();
    testTheSampleToolboxShootsABoxAndMarksIt();
    testTheSampleToolboxShootsACharactersZoneAndDropsIt();
    testTheSampleEffectDemoPlaysAndStopsEffectsThroughTheEffectsBlock();
    testTheSampleLevelSwitchScriptDoesNothingWithAContextThatHasNoGlobalsBlock();
    testTheSampleLevelSwitchScriptCarriesItsGlobalsAcrossAReplaceAndASwitch();
}

// THE FLOOR FOLLOWS WHAT CAN RUN. With GameScripts beside the suite its sample-plugin cases run (388 checks, measured at S19 step 5 with S19's two level-switch cases included; 375 at S27 step 3: S11's audio script, S12's pad script, S14's settings-menu cases, S18's animation demo cases, X6's emitter demo cases, S16's camera demo case and S27's effect demo cases included; 358 at the Wave 3 merge); a tree with tests ON and the plugin OFF (SUPERSONIC_BUILD_SCRIPT_PLUGIN=OFF, a
// game's subproject) has no SUPERSONIC_TEST_SAMPLE_PLUGIN, those cases say NOT CHECKED and the rest is 234 checks, measured at S27 step 3 and again at S19 step 5 (its two cases are plugin cases; the API-minor pin changed a value and added no check) by compiling the suite without the plugin's path (232 at the Wave 3 merge, plus S27's two size pins) (230 at S18's review pass; 228 measured at the Wave 2 merge in a tree with SUPERSONIC_BUILD_SCRIPT_PLUGIN=OFF, plus S18's two layout pins, which this build measured by compiling the suite without the plugin's path; with the plugin it is 375, and the floor is that count): a floor of 220 for both ended that tree in a FAILURE ("the suite skipped
// work") before the Skipped (77) that its CMake comment, UPGRADING.md and the card promise could be reached. The plugin-less floor is the base's 125 plus what the character block's own
// cases added, and still catches a wholesale skip.
// S26's review pass added one case that needs no plugin (an engine that opened no module unregisters nothing when it goes: six checks): 394 with GameScripts beside the suite and 240 without
// (both measured at that pass, the second by compiling the suite without the plugin's path), and each floor is the count of its own tree.
#ifdef SUPERSONIC_TEST_SAMPLE_PLUGIN
TEST_MAIN("test_scripts", 400)
#else
TEST_MAIN("test_scripts", 240)
#endif
