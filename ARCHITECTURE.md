# Supersonic Engine — Architecture

## Manifesto

> Game state lives in flat EnTT components. Logic lives in systems that operate
> over those components. Vulkan memory is allocated exclusively through VMA.

Where the code departs from that, the departure is written down below rather
than left as an aspiration the code quietly contradicts.

---

## Core Principles

### 1. Data-Oriented Design & ECS

- **Entities** are 32-bit identifiers (`entt::entity`) with no behaviour.
- **Components** are flat data structs. A few carry small helper methods
  (`TransformComponent::getModelMatrix`, `CameraComponent::getViewMatrix`) —
  a deliberate exception, noted under *Known departures* below.
- **Systems** are stateless free functions over registry views. Per-entity state
  belongs in the component, not in a file-static: `ScriptComponent` owns its own
  clock and `ParticleEmitterComponent` owns its own particles precisely so two
  entities cannot interfere with each other.

### 2. Vulkan Rendering

- **API**: Vulkan 1.2 via `vulkan/vulkan.hpp`. Nothing in the renderer or its
  shaders uses more than 1.0 core (on Apple one image view chains a 1.1 struct,
  `VulkanImage.cpp`; MoltenVK offers 1.1 and newer): a game may take older drivers
  (`GameManifest::minimumVulkanMinor`), a system whose loader speaks only 1.0 is
  asked for a 1.0 instance. A GPU short of the scene layout's storage buffers
  gets a compact layout (no clustered lights, no sky; the fragment shader built
  without the lit surface) where the game says every draw is unlit, and one
  below 1.1 that can take neither is refused (`renderer/SceneLimits.hpp`). Every
  pipeline's layout includes the scene set's, so all of them, the screen overlay's
  two among them (`ScreenOverlayPipelineOptions` takes the choice with no default),
  are built with the device's choice, and `VulkanRenderer` throws naming the
  pipeline when one is not: a layout built the other way is invisible on a GPU that
  allows many storage buffers, and the GPU that would show it is a phone.
- **Memory**: all GPU allocation goes through VMA. There are no raw
  `vkAllocateMemory` calls.
- **Windowing**: GLFW with `GLFW_NO_API`.
- **Validation layers**: requested on Debug builds by default
  (`SUPERSONIC_ENABLE_VALIDATION=AUTO`; `ON` requests them in every
  configuration, as CI's Release validation leg does). If the layer is missing the
  engine prints a prominent, unmissable warning and continues — see
  *Validation layers* below, because this matters more than it sounds.

### 3. Frame structure

`SupersonicApp::Run` owns the frame. The order is deliberate and load-bearing:

```
apply window requests             <- fullscreen, windowed size; before the poll
poll events
apply pending viewport resize     <- before ImGui::NewFrame; see below
ImGui::NewFrame                   <- computes WantCaptureMouse/Keyboard
camera input                      <- gated on those flags
fixed-step physics, audio, scripts, particles   <- only while PLAYING
resolve world transforms          <- so the gizmo and picking see current data
editor BuildUI                    <- mutates ECS, records desired viewport size
ImGui::Render
resolve world transforms again    <- so rendering reflects that edit
mesh and texture uploads
renderer.DrawFrame                <- shadow pass, scene pass, ImGui pass
```

**Which statements of this order are the driver's** (HU17 C3 and C4, `core/SimulationDriver.hpp`). Run is still the one function with the
window, and it still owns the order, but every phase of the frame that needs no window, device, audio or editor is a call of a
`SimulationDriver`, made at the statement where the phase stood: `PreSimulate` (the input discard, `SyncScene`, the paused flag's clear),
`Simulate` (the tick), `Interpolate`, `UpdateLayers` (the layers' `OnUpdate`), `ResolveWorldTransforms` (both passes),
`ApplyPendingSceneLoad` and `CloseFrameInput` (the click discard and the tracker's republish). What stays in Run is what writes the app's own
members or reads the editor: the gates (`ShouldSimulate() || stepping`, not rewinding), audio, animation and particles, the time-travel record,
the editor wiring and `BuildUI`, the edit-mode clears and `ImGui::Render`. `SimulationDriver::RunFrame(deltaTime)` is the same order written once more for a
caller with no window (the headless composite): the devices fed a snapshot of nothing, `PreSimulate`, `Simulate`, `Interpolate`, `UpdateLayers`, the first
transform pass, the virtual view where `BuildUI` would publish the real one (`PublishVirtualViewport`: the camera's aspect and `ViewportInfo`), the load,
`CloseFrameInput(true)` and the second pass, in virtual time (no wall clock on the pacer; a delta that is NaN, infinite or negative is a frame of 0 seconds, logged
once, because a host has no clamp to catch it); camera input, audio, animation, particles, the time-travel record, material sync, the sprite uv apply, the UI input
pass and the edit-mode clears are omitted, and a source-text case in `tests/test_simdriver.cpp` requires Run's phase calls and RunFrame's equal modulo exactly
those omissions, and reads the brace depth of each call (three inside the editor's two gates, five outside them). Run hands each phase the values it had in hand as plain arguments
(the discard bool is Run's own expression, evaluated where the old discard stood; `CloseFrameInput` gets the play state read after the UI,
because the editor can press Stop there), so a phase never reads the editor's state; the editor's reaction to a scene load is the one hook the
app gives the driver, a lambda that reads the editor layer when it is called.

**How a world is started** (HU17 C5, `core/StartupWorld.hpp`, `core/ScriptPluginPath.hpp`, `SimulationDriver::PublishContext`). The constructor's startup is three pieces that
a host with no window needs too, moved out of it word for word and called from it in the order it had them: `ScriptPluginPath()` (beside the executable, then
`build/Release/` and `build/Debug/` under the working directory, then the bare name), `SimulationDriver::PublishContext()` (the contact tracker and the scene manager,
published as pointers at the place the first of them was published, so neither appears at a moment it did not; `CloseFrameInput` republishes the tracker alone, every
frame, and never the manager), and `LoadStartupWorld(registry, sceneManager, playMode, startupScene, hasSceneOrIsGame)` (the scene load, its log lines, the manager adopting
the scene, and `PlayMode::Play`, which numbers whatever has no id and takes the snapshot Stop restores). The order of the constructor around them is a determinism
property: `EntityIds::Attach` comes BEFORE the load, because for a scene file that carries no ids (MainScene, which is version 2, and the `tests/smoke` scenes) it decides how the load
numbers entities and how the state hash seeds them, so swapping the two moves checkpoint 0 of those (a file that carries ids, as TimeStutter, RandomWalk and
SignalDemo do with their `NextEntityId`, puts the registry in use by itself, and their pins do not see the swap); the recording session is set up AFTER the load, because it reads the world the load left. `LoadStartupWorld` returns what the load and Play returned
and the app ignores it, as it always did (it logs "Falling back to the built-in scene." and carries on); a host that cannot sit in a world that did not load refuses.

**The headless run** (HU17 C6, `core/SimulationHost.hpp`, `core/HeadlessRun.hpp`, `src/headless_main.cpp`). `--headless` runs the simulation with no window, device or audio, in virtual time, and ends in one
verdict line and an exit status. `SimulationHost` owns what the app owns of the simulation (a registry, a layer stack, a scene manager, a contact tracker, a pacer, a recording session, a `PlayMode`) and a `SimulationDriver`
declared last; its constructor is `SupersonicApp`'s statement for statement and in the app's order minus what needs a window: the options' warnings, the manifest, the asset root of a game, the default bindings, the built-in
scripts and the plugin loaded IN PLACE (`HotReloadEngine::LoadInPlace`: from its own path, through the same ABI gate, writing and deleting nothing and never watched, so two processes beside one plugin share no file and a read-only
plugin folder loads), the devices answered as a hidden window answers them (`Input::IgnoreLiveDevices(true)`, the window unfocused), `PublishContext`, `EntityIds::Attach` BEFORE the load, the asset scan,
`LoadStartupWorld` (a start the app only logs, a scene that did not load, `Play` that failed, an enabled script nobody registered (the app is silent about a disabled one), a replay that is missing or holds no tick, a recording that cannot be written, a fixed step that is not in (0, 1] when the options skipped the parser, is a
`HeadlessRefusal`: exit 2), and the recording session last. It starts no job system (`Dispatch` runs inline; the one dispatch a tick reaches, a hull collider's tangents, writes only its own vertex and the collider reads positions alone, so the hash cannot see a tangent; that a pool changes no tangent byte is `test_meshgen`'s multi-group case, and the corpus's hull line and `testTheHullColliderLoadsTheSameHeadless` hold only that a hull loaded inside a tick works with no pool, their model being one dispatch group, which runs inline whatever the pool), builds no demo scene,
opens no audio, keeps no material library (it does publish an animation library, which only the animators marked `simulated` read, on the tick, HP5; the frame's animation system never runs), no `SimCounts`, no time-travel recorder and no asset watcher, and publishes no ctx pointer the window or the renderer owns, so a layer must `find<>` them. The script
ABI's animation block therefore reads as absent for a skinned mesh whose scene wrote no `Animator` (`play` does nothing, `isPlaying` answers 0: that one is made by the per-frame animation system), and `StateHash` folds no frame-clocked animator (one marked `simulated` runs on the tick here too and is folded, HP5), so a script that
branches on it and writes hashed state drifts here only; the same is true of any presentation-derived state fed back into a hash. `RunHeadless(options, manifest, attach, streams)` is the verb (both mains and a game's own
`main` call it) and its loop is `while (!QuitRequested()) { frames given and frame >= frames: stop; no --frames and the replay has no tick for the clock's tick: stop; ++frame; RunFrame(step); }` with the exhaustion test at
the TOP, because the frame after the recording's last tick would restore the interpolation's previous pose, abandon the tick and draw the current pose where the recorded final checkpoint hashed the pose before the last tick;
`RecordingSession::ReplayExhausted` is the one site of that rule, `Step` asks it too. The status is 0 (it ran, and a replay reproduced; a `--frames` prefix counts and says on stderr which ticks it did not run), 1 (a replay
diverged, stalled or ended SHORT: a quit by the game before the frames asked for or the recording's last tick), 2 (it never ran or died, and a refused command line with `--headless` among its arguments:
`LaunchOptions::UsageErrorExit`); the `[Headless] scene=... result=...` line is printed exactly when the run reached its end. `SupersonicHeadless` is a second executable because `SupersonicEngine` names a `SupersonicApp` and so
needs the Vulkan loader before `main` runs; the app's constructor refuses `--headless` by throwing as its first statement (`LaunchOptions::AppRefusal`). Held by `test_simdriver` (the four pins, both corrupted-checkpoint
controls, the top of the loop, the interpolated worlds and H7, every refusal, the context contract, the virtual view, sequential reuse, the bindings rule for a second live host (shared for the same bindings, refused before `Input` is touched for others), peers fed by queues, a host refused or failed beside a live one, exceptions including a layer's `OnDetach`, `short` and `stalled`, the animation block, a hull
collider loaded with and without a job pool, the plugin written beside nothing; the plugin cases end the suite Skipped where no plugin is beside the test binary), by `test_hotreload` (Skipped as root: one of its cases needs a process that cannot write into a read-only folder) and `test_launchoptions`. THE STANDING GATES THAT RUN THE REAL BINARY (HU17, C7): `tools/check.sh headless`, which needs no display, runs `tools/verify-replay.sh --headless` through `SupersonicHeadless` over the four pinned scenes (plain and as a packaged game) and through `sim_trace_headless` over the corpus's K9 to K12, with both corrupted-checkpoint controls; two processes started together beside one plugin (both exit 0 with one hash, no `*.loaded*` file at any poll); every row of the exit-code table read off real processes, the mains' status and stderr line included (`tools/verify-headless-exit-table.sh`); and the link check (`tools/verify-headless-link.sh`: no Vulkan loader, ALSA, window or `ImGui::` symbol in the headless programs, four sub-checks with a control each on `SupersonicEngine`). The comparison of a windowed run with a headless one is `tools/check.sh corpus` (`tools/verify-sim-corpus.sh modes`): every line of the corpus run by the windowed trace host and by `sim_trace_headless` (the corpus's observer on a `SimulationHost`) on one tree, every trace column equal except the viewport and the camera's aspect (a window publishes them from its panels and the host from `--window`; compared apart, and equal at equal `--window`, which Linux holds), the windowed-only anchors (K17, K19a to c, K20) refused by the headless host as designed, and every recording replayed by the other mode in both directions with a corrupted checkpoint required to fail at its tick; its windowed half needs a display and is NOT CHECKED without one.
TWO HOSTS IN ONE PROCESS (S26, step 1; it was "one live host at a time, temporarily" until then). `Input` is process-global (`core/Input.cpp`'s statics: 42 of them, read at 309 sites), so a second host cannot have an `Input` of its own, and the guard is now a rule about the BINDINGS: the first live host sets up `Input`'s bindings (the defaults and the manifest's `InputMap`), a second built from the same bindings (the same `InputMap`, the same game-or-editor mode and title) shares them and sets up nothing, and one that asks for others throws `std::logic_error` naming bindings, before it touches `Input` (`SimulationHost::LiveHost::ClaimBindings`; the claim is dropped when the last host is gone). Two peers then take turns by FRAME, each tick fed by its own provider (8e) and the devices ignored, which is what makes the hash trail of each the one it has when run alone (`test_simdriver`: 120 ticks of MainScene, three interleavings, a swap control that must differ). Its two measured limits are the process's: the `Application` quit latch (a quit stops every host's `RunFrames` until it is cleared) and the `ScriptRegistry`, which has one plugin's scripts for the whole process: the host that LOADED the plugin owns them and unregisters them when it goes, a peer built beside it uses what is registered and loads nothing, and a host that was refused or failed (a throwing constructor, `RunHeadless` for other bindings or a missing scene) took nothing of them and takes nothing away. So peers of a world that runs plugin scripts end together or in build order (the loading host last), and one that must outlive the loading host is a PROCESS, S26's round 3. A tick the provider REFUSES (a queue that has not been handed it) has already latched the frame's pending edges and clicks, so what happened before the refusal is spent (`core/TickInputProvider.hpp` says what a round-2 sender must do about it; `test_simdriver` measures it). Per-registry `Input` (about 309 sites over 42 statics, a week by the card's count) is not built; S12's per-player input does not need it.

Two constraints are easy to break and expensive when broken:

1. **The offscreen viewport target may only be recreated at the top of the
   frame.** Recreating it destroys its framebuffer, images and ImGui descriptor
   set. Doing that while a command buffer has already recorded a render pass
   against them is a use-after-free that `vkDeviceWaitIdle` does not save you
   from, because the offending buffer has not been submitted yet.
2. **The resize must land before `ImGui::NewFrame`, not after `ImGui::Render`.**
   Once `ImGui::Image` has recorded the viewport texture into the frame's draw
   data, freeing that descriptor set leaves the draw call pointing at released
   memory.

### 3b. Transform hierarchy

`TransformComponent` is **local to the parent**. `HierarchyComponent` holds the
parent link, and `TransformSystem` resolves the graph into
`WorldTransformComponent` once per frame.

Everything downstream — the scene pass, the shadow pass, viewport picking and the
gizmo — reads the **world** matrix. That is what makes parenting work everywhere
at once instead of in one place. `TransformSystem::UpdateWorldTransforms` runs
twice per frame (`SimulationDriver::ResolveWorldTransforms`, called by Run): before
the editor, so the gizmo and picking see current matrices, and after it, so rendering
reflects the edit just made. A scene loaded in the frame has a cache by the end of it
only because the second pass is after the load.

**The pass remembers what it computed (S17).** Every entity with a transform also carries a `TransformMemoComponent`
(`core/TransformMemo.hpp`; runtime only, in no scene, snapshot, hash or recording): the nine floats of its local transform, the
matrix they were multiplied into (the parent's finished matrix, for a child) and the result. A call whose inputs are equal byte
for byte takes the stored result instead of calling `getModelMatrix`, so the second pass of a frame, and every pass over a world
that did not move, costs a compare and a copy per entity. It changes no bit: `WorldTransformComponent::matrix` is written on a hit
exactly as on a miss (a socket's or a parallax layer's write to it between two passes is still overwritten, as it always was), a
hit still counts as resolved (`transformPasses` and `transformsResolved`, and so the speed gate's rows, did not move), and a root
and a composed step are remembered apart because `I * M` is not always `M` (a -0.0 entry comes out +0.0 through the product).
`tests/test_hierarchy.cpp` holds it to a verbatim copy of the old pass (`tests/LegacyTransform.hpp`) over 720 rounds of random
hierarchies, matrix by matrix, bit for bit, with one finding written into the test: two compilations of the same product do not
agree on the SIGN of a quiet NaN (0xffc00000 against 0x7fc00000, from the compiler's operand order), so the oracle compares a NaN
as any NaN and everything else exactly, and the memo is held exactly, NaN included, to the shipped pass with the memo cleared.
Every finite value, infinity, signed zero and subnormal is the old pass's bit for bit on GCC 13.3 and, by a reviewer's harness (not
re-run here), Clang 18; a NaN lane's sign and payload belong to the compiler and the translation unit, and under Clang 18 they
differ between the old and the new pass even compiled alike, so a NaN world matrix that reached a parented collider would hash
differently there (nothing in the repository makes one; UPGRADING, S17 step 2).
`tools/bench/transform_bench.cpp` (a benchmark, not a suite) measures it: a world nothing moved resolves about 1.7 to 2.9 times faster, the
second pass of a frame about 1.5 to 3.4 times faster at every share moved (1.9 to 3.4 on a quiet box, less with another build
running), and the first pass after EVERYTHING moved is 6 to 21 percent slower (the memo is written and never read); per frame,
which is two passes, it is about 1.1 to 1.4 times faster at 100 percent moved. The timings move with the machine's load and gate
nothing; the 18 checksums are the only hard gate (UPGRADING, S17 step 2, and the card's "As built" for the numbers, and for the decision rule read per frame).

Two invariants:

- **Reparenting preserves world placement.** `SetParent` recomputes the local
  transform under the new parent, so attaching something in the hierarchy does
  not teleport it. It also refuses to parent an entity under its own descendant.
- **Destroying a parent promotes its children to the root first.** Leaving a
  child pointing at a released handle is not merely stale: EnTT recycles
  handles, so it would later resolve to a completely different entity.

Parent links are serialized as an **array index**, never a raw `entt::entity`,
for the same recycling reason. That is still true in scene format 3, which adds
the stable id below next to it and leaves the index alone.

**Stable entity ids** (`core/EntityIds.hpp`). A handle's index is reused (build
A, B, C, destroy B, create D: D sits in B's slot), so anything that has to name
an entity across a save, a rollback or a replay made in another process needs a
number that belongs to the entity and not to the slot. `IdComponent` carries an
unsigned 64-bit id, at most 2^53 - 1 so a JSON number holds it exactly, taken
from a counter in the registry context that is saved with the scene. While the
scene stays loaded the counter does not reissue an id, destroyed entity or not;
a **load puts it back where the file had it**, so undo, Stop and a scene change
do reissue (undo a creation and the next entity made takes the undone one's
number), and an id names an entity within one load of one scene plus whatever a
save carries across. The feature is **opt-in per registry**:
a registry is "in use" once `EntityIds::Attach` has run on it (`SupersonicApp`
does that for its own) or a scene file that carries ids is loaded into it. In an
in-use registry every engine-side creation path (a scene load, a prefab, a queued
spawn, the editor) gives the entity an id; in any other registry nothing changes,
byte for byte: no ids, no new keys in its files, no change to its hash. A scene
file carries a per-entity `Id` and a header `NextEntityId`; a load refuses an id
that is zero, fractional, past 2^53 - 1 or repeated before it touches the open
scene, and mints ids in file order (from the file's counter) for an in-use
registry's entities that came without one. An `IdComponent` a game puts on an
entity by hand is that entity's id when it is an integer from 1 to 2^53 - 1 that
no other entity holds (`Attach` indexes the ones already there, `Assign` and
`AssignAll` the ones added later, and the counter moves past them); a value that
is no id is replaced by a fresh one, and the writer never writes an `Id` the
loader would refuse, so a registry cannot save a file its own loader rejects.
`EditHistory` and `PlayMode::Play` call `AssignAll` before they snapshot, and the
history's "has the scene changed" comparison leaves the counter's line out, so an
entity created and destroyed between two checks is not an undo step. The
id-to-entity map is for lookup only and is never iterated to produce output.
`SceneGeneration`, also in the context, counts successful scene loads and is in
no hash and no file.

### 3c. Edit / Play / Paused

`PlayMode` snapshots the scene to an in-memory string on Play and restores it on
Stop, reusing the scene serializer — so the restore path is the same code as
loading a file, and the snapshot format cannot drift from the save format.

Gameplay systems (physics, scripts, particles, audio, the time-travel recorder)
run **only** while playing. The editor used to simulate permanently, which is
why the demo's physics cube had already fallen before you could look at it.

### 3d. Subtrees, tree prefabs and activation

An entity SUBTREE is a first-class thing: something to save, to copy, to destroy and to switch off.

**One codec for the links between entities** (`core/EntityListCodec.*`). The component set has exactly two entity-valued
fields, `HierarchyComponent::parent` and `JointComponent::connectedBody`, and a handle means nothing in a file, so both are
written as the INDEX of the other entity in the array they are written with. `WriteArray`, `Validate`, `ValidateTree`, `ReadArray`
and `CloneSubtree` are the one place a scene, a tree prefab and the editor's duplicate do that; a link whose other end is outside
the list writes nothing (a child of an unsaved parent is a root in the copy; a joint to an unsaved body hangs from its world
anchor). The scene's own member, the stable `Id`, plugs in through a callback on the writer and the reader and a per-element
check on the validator, so a scene is written, refused and read byte for byte as before (`test_serialize` holds a literal
captured from the unmodified writer). A tree prefab is validated BEFORE anything is created (index ranges, element 0 has no
`Parent`, every other element reaches it, no cycle, at most 16384 elements): a malformed file leaves the registry untouched. A key called `Entities` that is not an array is refused the same way (it is a damaged tree, not a flat prefab). What the engine WRITES meets the same rules: `SavePrefab` refuses a subtree of more than 16384 entities, or one whose root hangs from something inside it (a Parent ring), before it touches the file, so nothing is saved that cannot be instantiated, and `CloneSubtree` refuses the size too.

**Subtree primitives** (`TransformSystem`): `CollectSubtree(s)` lists each root and then its descendants, parents before
children, the children of a parent in the order `view<HierarchyComponent>` yields them. That order is registry state and
nothing an unordered container decides, which is the property that matters: `StateHash` seeds an entity that has no stable id by
its INDEX and EnTT hands a freed index to the next entity made, so the order things are taken apart in decides what the next
spawn is called, and two runs agree on the indices only if both agree on that order. `DestroySubtree(s)` destroys in the reverse
of the collected order (children first, the root last, so the root's index is the first one handed out again), each entity once,
however the roots are listed; a root already taken by an ancestor is skipped. Both take ONE pass over the hierarchy for all the
roots of a call (a stable sort of (parent, child) pairs and a binary search) and return the roots at once when nothing has a
parent, which is what keeps a tick that destroys fifty bullets at what it cost. `OnParentDestroyed` and `OnParentsDestroyed`
remain the primitives behind "Delete (keep children)". The walk has NO depth bound (each entity is listed once, which is what ends a Parent ring), so a chain of any depth is collected, destroyed, saved and cloned to its tip; a bound that stopped at 4096 left the rest of a deep chain alive with a parent that named a destroyed handle. A call with no roots builds nothing, and `Activation::SetActive` pays for a walk only when it switched something on.

**Activation** (`core/Activation.*`). `InactiveComponent` is an empty authored tag: this entity is switched off, and so is
everything under it. `Activation::IsActive` (activeInHierarchy) is a pure function of the tag and the parent links - the entity
or any ancestor carrying it makes the answer false, with the 4096-step guard `IsDescendantOf` has - and there is no cached copy and
no resolve pass, so it is right after `SetParent`, a codec read, a scene load, the editor's direct writes to `HierarchyComponent`
and the promotion of a deleted parent's children. The consequence, meant: reparenting an entity under an inactive parent makes it
inactive, and promoting a child out of a deleted inactive parent makes it active. `Any()` is two pointer reads, tested ONCE by a
system before its loop, so a scene that never switches anything off pays one branch per system. Nothing writes the tag while a
system's loop runs (the editor, a layer outside the other systems' loops, and the script ABI's queued `setActive`, applied in the
tick's `commands` step, after the scripts' pass), which is what makes "once per loop" sound. The tag is written as `"Active": false` only when set, hashed (a
domain word and one byte) only when set, and undone and snapshotted like any component. THE RULE FOR A NEW SYSTEM: anything that
simulates or draws entities tests `Activation::IsActive`; CONTRIBUTING.md says so beside the Serialization rule.

What each system does with an inactive entity - it is the audit of card S5, every `view` and `each` of `src/` outside the editor:

| | Systems | Why |
|---|---|---|
| **Skip** | the physics integrate loop, the solver's collider gather and the query gather (a ray, `RaycastAll`, an overlap, a point query, a shape cast, a grounding check: one walk, `forEachShape`), the wake-by-joint pass, joint building; the draw gather, the shadow casters, the scene bounds, `SyncResources`, the particle draw, the viewport pick (both passes of `Raycast::PickEntity`, the collider-only one included); `ParticleSystem`, the skeletal animation sync, clock and poses, `GatherPalettes`, `SpriteAnimationSystem` (clock and write), `ScriptEngine::Update`, `SelectLights`, `GatherLights2D`, `NavSystem::StampColliders`, `TilemapSystem::Sync`, the debug draw | absent: a deleted entity does none of it. A body's contacts end and `ContactTracker` reports Exit on the next tick (in an unordered container's order, which differs between standard libraries and which a replay cannot see, unless `PhysicsSettings::sortedContactExits` is set: a game that reads contact events by index while it deactivates bodies that touch something should set it; that opt-in is the existing one, not a new hazard). A flipbook's clock is hashed state and stops, resuming where it was; a script's clock keeps running as for `isEnabled == false` |
| **Either end** | a joint | ignored when its own entity OR its `connectedBody` is inactive, as the existing "destroyed partner" branch ignores one: a body hung from an inactive partner falls |
| **React** | the editor's collider tool | the outline of an inactive selection is drawn dimmed (Brand::TextDim) and its handles still work: the entity stays selectable in the hierarchy and an author may be placing a collider on something that is not switched on yet (card S22b) |
| **React** | audio | an inactive source is treated as not playing (`AudioSystem::ShouldSound`), so the branch that already stops a voice and forgets it runs; a plain skip would leave it sounding |
| **Seed** | the UI, `VulkanRenderer::claimProbeSlots` | `layoutStacksImpl` puts every inactive entity and all its descendants into the hidden set both passes already test, before its early return (and a switched-off child of a stack takes no row); an inactive probe takes the branch of a probe over the cap and sets its slot to -1, because a plain `continue` would leave the slot it held |
| **Choose** | `FindPrimaryCamera`, `FindAmbientLight`, the audio listener | only active entities are candidates; a scene whose only camera or only sun is off is a scene without one (a camera whose own `enabled` is off is not a candidate either, 5f) |
| **Slots** | `MaterialSystem::GatherUvTransforms`, `AnimationSystem::GatherPalettes` | a material nothing draws (an inactive entity, or a renderable with `isVisible == false`, which every pass already skips) spends no UV slot and has its slot reset to 0, so a hidden pooled quad no longer holds one of the 4095; an inactive skin spends none of the palette |
| **Not touched** | the transform pass, `StateHash`'s walk, the scene writer, the asset repointer, material sync, the audio unload walk, the time-travel debugger, the warm-up and asset-watch registrations, the by-name and by-group lookups, `InterpolationSystem` | they must see inactive entities (an inactive entity keeps a world matrix, so the gizmo and reactivation work; a script finds a pooled entity in order to switch it on) |
| **Read and left alone** | `UIInput::AnyTextFieldFocused`, the size reserve in `RenderSystem::GatherParticleDraws`, the editor-demo self-check in `SupersonicApp`, `PhysicsShape::OfEntity` and `QueryFilter::ForMover` | `OfEntity` and `ForMover` read ONE named entity's own collider and layers, not a gather: a switched-off entity still yields its shape (a pooled bullet's spawn point can be cast before it is switched on; `test_activation` holds it). The first reads the field's own `focused` flag and asks nothing about activation: the next UI update clears `focused` on a field in the hidden set (a switched-off one included), so the keyboard is released one frame after, as for `visible = false` (`test_activation` holds it); the second sums the pools of every emitter, a switched-off one's too, which only over-reserves (capacity, nothing drawn); the third is the engine's own `--frames` run marking the first materials of whatever scene it was given transparent and emissive to drive both pipelines, and may pick a switched-off one: it exercises code, not content, and a packaged game never runs it |

**Interpolation keeps running for an inactive entity, and the reason is determinism.** `TransformComponent` holds the DRAWN value
between ticks (`Apply` writes the lerp every frame) and the simulated one only while a tick runs (`BeginTick` puts it back, before
the tick and before the state hash read it). If an inactive entity were skipped by `BeginTick` it would carry the drawn value, which
depends on the frame rate, into the hash, and every way an entity can become inactive (per-frame code, a reparent under an inactive
parent, a scene load) would have to remember to repair that. Left running, it repairs itself on every tick. The cost is a rule that
already held for an active entity: a write to an interpolated entity's `TransformComponent` OUTSIDE a tick is draw-only and the next
`BeginTick` puts it back, a write INSIDE a tick is simulation state. To place a pooled entity from per-frame code, write the
transform and then call `SetActive(true)` in the same step, while it is off: the switch-on clears `captured` on what it switched on (a member that stays off keeps its history), the next `BeginTick` does not
restore, and `EndTick` snaps the previous value to the current one, so the entity appears where it was put. From a script,
`setPosition` and then `setActive` (queued, applied in that order). A `SetActive(true)` on an entity that is already on changes nothing, so per-frame code may call it to make sure (were it to clear `captured`, the next tick would read the DRAWN value, which depends on the frame's alpha). Pooling needs no engine type beyond that: activation plus a
free list of the game's own, which is what both games do. A `PrefabPool` was measured (`tools/bench/spawn_bench.cpp`) and not
built: re-applying a prefab's document to a reused instance is 1.21x faster than instantiating and destroying one, and the plan's
gate for building a pool is 2x.

**Interpolation is authored, can be cut, and can be switched on for every dynamic body (S17).** Until S17 the component was added by
a game's code and nothing could say "this one jumped". Now:

- **Authored.** A scene key `"Interpolated": { "TeleportDistance": d }` opts an entity in (an object, whatever it holds, or the
  literal `true` is the opt-in; `false`, `null`, a number, a text and an array are not, the last three with a warning; the
  distance is written only when it is not 0; the pose, `captured` and a pending snap are runtime state and never saved, because a
  saved half-finished slide would restore a motion between two ticks that no longer exist). Read, it makes a FRESH component with
  `automatic` off, and a distance that is not a finite positive number (negative, text, 1e999) is read as 0, the rule `EndTick`
  applies. The inspector has an "Interpolated" section (Teleport Distance for an authored one; for an engine-made one a note that it is
  not saved and that Add Component, in edit mode, is how one entity is made interpolated whatever the switch says), an Add
  Component entry and the usual one-step undo; removing the component first gives the authoritative value back over the drawn one.
- **Cut.** `InterpolationSystem::Snap(registry, entity)` and `SnapAll(registry)` ask for the next tick's move to be a cut, not a
  slide: a REQUEST (`snapPending`), made by the next `EndTick` once the tick has said where the entity ended up, so nothing the
  simulation can see is written and a run with Snap calls hashes like the run without them. `teleportDistance` (per component,
  0 = off, appended after every existing field) makes the same cut by itself when one tick moved the position strictly further
  than it; a NaN or negative limit never cuts. A camera cuts on its pose's position by the same rules.
- **The switch.** `PhysicsSettings::interpolateDynamicBodies` (default OFF; the scene key `"InterpolateDynamicBodies": true`, written
  only when on) makes `InterpolationSystem::BeginTick` give every eligible body a component marked `automatic`, and take those back
  (after restoring the authoritative pose) when the switch goes off or the body stops being eligible. Eligible: a non-kinematic
  body with a transform, no parent and no children. A parent is excluded because a child reads its parent's WORLD matrix from the
  previous frame's resolve, which for an interpolated parent holds the DRAWN pose (H1 x H3, K12); a body with children is left to be
  authored by hand, where that is somebody's decision. A hand-made or authored component is never touched, and an automatic one is
  never saved (the switch is what is saved). **With the switch on the simulation reads the world and never the picture**: a number of
  the transform that no longer equals what `Apply` last drew (compared bit for bit, `-0.0` and NaN included) is a WRITE, made by
  a gizmo or a layer or a reparent or a rewind, and is adopted at the next tick or at the next frame that runs none, number by
  number; the others are put back; and at the first tick after a frame was drawn the body's cached `WorldTransformComponent::matrix`
  is made what the world's pose resolves to, because `SetParent`, `SetWorldMatrix` and a layer reading it in `OnFixedUpdate` take
  the cache and the child they place is hashed. A hand-made or authored component keeps the old rule. The time-travel debugger
  records the drawn pose, so a rewind of a switched body lands on the pose that was drawn. The switch is presentation: it is not in
  `StateHash` and in no recording, so a run hashes the same with it on or off at every PERIODIC checkpoint and in what a tick
  reads. **The FINAL checkpoint is the exception, and it changes with the switch even at one frame cadence** (it hashes the drawn
  pose, H3; measured on MainScene: 1/60 `a325a94796efdb26` off, `99c6e16f0c5aecc7` on): the repair is step 5, held below.

**What the picture checks.** Most of the render sites above need a renderer to reach (the draw gather, the shadow casters, the
bounds, the probe slots, the primary camera), so `tools/verify-activation.sh` renders `tests/smoke/activation_inactive.scene` (a
lit scene whose subtree root carries `"Active": false`) and `activation_deleted.scene` (the same scene with the subtree not there)
as a packaged game and requires byte-equal PNGs, the same scene twice to agree, and the control with the subtree switched ON to
differ; `tools/check.sh frames` runs it. Two more triples of the same shape hold what the first cannot reach: a second sun that casts a
shadow and has a strong sky of its own (an inactive sun must not be the ambient light), and a UI panel with a label and a button under it,
compared through `--screenshot-ui` because the HUD is not in `--screenshot` at all.

### 4. Ownership

```
SupersonicApp
├── AudioEngine        (XAudio2 on Windows, ALSA on Linux, CoreAudio on macOS and iOS, AAudio on Android, no-op elsewhere)
├── HotReloadEngine    (watches the script plugin)
├── Window
├── VulkanContext      (instance, debug messenger)
├── VulkanDevice       (physical/logical device, queues, VMA allocator)
├── VulkanSwapchain
├── VulkanRenderer     (render passes, pipelines, MeshRegistry, TextureRegistry,
│                        ShadowMap, ImGui backend)
└── EditorLayer        (panels + the offscreen viewport target)
```

`EditorLayer` is owned by `SupersonicApp`, **not** by `VulkanRenderer`. It used to be
a by-value member of the renderer whose UI was built from inside `DrawFrame`,
which is what allowed the editor to destroy renderer resources mid-recording.
The renderer now receives the offscreen target and finished ImGui draw data as
parameters and knows nothing about the editor.

Teardown order is load-bearing: `EditorLayer` must be destroyed before
`VulkanRenderer`, because it frees an ImGui descriptor set that
`ImGui_ImplVulkan_Shutdown` invalidates.

### 4b. Assets

| Kind | Loader | Notes |
|---|---|---|
| Meshes | `MeshRegistry` | Cube/Sphere/Plane/Terrain primitives, OBJ, and glTF |
| glTF/GLB | `GltfLoader` (tinygltf) | Bakes each node's transform chain into its primitives |
| Textures | `TextureRegistry` (stb_image) | Cached by path; one material descriptor set per triple of maps, given back to a freeable pool of 1024 when a texture is dropped |
| Audio | `AudioClip` | RIFF/WAVE (8, 16, 24 and 32-bit, with `smpl` loop points); Ogg Vorbis (stb_vorbis, with `LOOPSTART`/`LOOPLENGTH` tags); FLAC (dr_flac); MP3 (dr_mp3). All decoded whole to PCM, by the same code on every platform |

Both registries cache failures so a missing or broken asset is not reopened
every frame, and both fall back to something visible (unit cube, checkerboard)
rather than dropping the draw.

`AssetWatcher` stats every path a scene names and invalidates whatever cached it.
Deliberately a poll, and since S31 a poll with a cost model: each path is looked at
ONCE PER INTERVAL (0.25 s) at a place in the interval of its own (path n starts at
`frac(n * 0.618...)` of it, so 1,000 paths are 61 to 64 stats a frame at 64 frames
a second and not 1,000, and a hitch does not put them all on one frame again: the
next look is the next point of the path's own lattice after now), a poll scans the table (an O(N) walk of one clock comparison a path: 5 microseconds at 1,000 paths, 95 at 10,000) and stats only the paths whose time has come, a path that
cannot be stat'ed (a texture KEY that is not a file) is looked at after twice as
long each time up to four seconds, a change that does not settle after eight looks is looked at at the interval (still moving) or by that back-off (held, or empty), and a changed file is reported when two looks a
tenth of a second apart saw the same write time and size (a file still being
written, or of no bytes, is not). The clock and the stat are injected
(`SetClock`, `SetStatFunction`), so the cost is asserted by `test_assetwatcher` on
a fake disk, not estimated. A real `FindFirstChangeNotification`/inotify layer is
worth writing when the watched count reaches the thousands even at this price, and
is not done.

What it is TOLD to watch is `AssetRefs` (`core/AssetRefs.hpp`): one table of every
asset path a scene holds (component fields, the scene's HDRI, a cue's clips as a
derived row), each with its kind and, for a texture, the colour space the renderer
acquires it in, read by the frame's sweep (every eighth frame, on a scene load and
when an ImGui drag-drop ends: `AssetSweepPacer`), by the rename repointer, and is the table X4's
prefetch is meant to read (`AssetRefs::Collect`; nothing does yet). It holds the paths
the scene's components and settings hold and NOT what a file holds that is itself an
asset (the textures and buffers inside a glTF, the paths in `game.manifest`). `AssetRefs::FindDrift` is the lint that fails a suite when a
path-looking string member is added to a header that defines a scene's data and is not a row (a text
scan: its header lists what it does not see). The screen overlay
is a tier of its own, off unless `GameManifest::assetWatchOverlays`; the editor
also watches each picture's `.meta`, the `assets/prefabs` folder
(`WatchDirectory`: a prefab made while the editor runs) and the file of the open
scene (`DecideOpenSceneChange`: reloaded when clean and editing, kept with a status
line when it has unsaved edits or is playing; the editor's own saves are
acknowledged through `SceneManager::SetSavedHook`).

Which owner is told about a changed path, and in what order, is
`AssetReload::Dispatch` over a `Targets` interface (editor panel, texture
registry, mesh registry, HUD image store, environment slots, material library,
animation library, audio engine, hull cache and the later owners `Targets`
declares, the effects world's weapon surface tables among them, then the prefab cache), implemented
over the real owners by `SupersonicApp` and over fakes by a test. A `.meta` path is
told only to the texture and the HUD image store of the picture beside it.

An HDRI or a probe's file is made into two cubemaps by a convolution that takes
seconds (`EnvironmentBake`, `EnvironmentMap`, no Vulkan). The renderer's environment
slots (`EnvironmentSlots`, header only, no Vulkan) remember the path and intensity
each was built from, `VulkanRenderer::InvalidateEnvironment` marks the slots built
from an edited file, and the next frame that draws asks for it again while the old
cubes go on lighting the scene. How the asked file is built is the renderer's mode.
`Synchronous`, the default and every reproducible run's: that frame does the work
(logged with its milliseconds). `Background`, which the app chooses for a run a person
watches (`LaunchOptions::loadsEnvironmentsInBackground`): one job at a time does it,
the rows of both convolutions spread over the pool and the same bytes as serial, and
the frame that finds it done uploads it before its command buffer begins. A slot's
pending request is named by a ticket, so a result nobody wants any more (another file,
another intensity, an edit, a probe switched off) is dropped and its job told to stop;
a probe is placed only with cubes of its own file; an adopted result is written to a
disk cache under the user data folder (`EnvironmentCache`, keyed by the source's bytes
and everything that changes the answer), which a later load reads instead. A level that
is prepared (`SceneManager::Prepare`, 8k) has its sky and probe baked ahead into the
decode cache, and either mode adopts that bake instead of making one; in background mode
a slot whose bake is still running waits for it.

None of this is in the tick: the watcher, the sweep and every reload run outside
`SimulationDriver::Simulate` and none is read by the state hash (what can move a
hash is a reload's EFFECT, an edited mesh changing a hull, never the machinery).

Three rules hold across every cache it drives.

**Re-read in place, keeping the id.** Ids are indices into the library's vector
and every component in the scene holds one, so pushing a new entry on reload
leaves them all reading the values from before the edit.

**Keep what was loaded when the new read fails.** A save is not atomic and a
poll can land mid-write, so a file that no longer parses leaves the previous
values alone. Blanking them would turn every object using a material white for a
frame — and let the editor write that blank back.

**A cached miss must be repairable.** A file that failed to load is remembered as
a miss so it is not retried every frame, which means fixing it on disk has to be
what clears it, or it stays broken for the session.

`ConvexHullCache` is invalidated by the same callback, which is easy to forget
because a hull is not a file: it is built from one. Re-uploading an edited mesh
moves what you see and leaves what you hit where it was.

Two caches do not fit that shape.

A **rig** carries a `generation` as well as an id, because a reload replaces its
contents without changing the index — so anything derived from it, the joint
palette and the captured bind-pose bounds, goes on describing the previous
export. `SyncSkeletons` compares both. The joint-count resize alone hides the
problem whenever the count happens to match, which for a re-export is almost
always.

An **audio clip** cannot be dropped at all while it is playing. A voice reads its
sample buffer directly — the mixer keeps a `const AudioClip*` and reads it from
the audio thread (before S10 the Windows path handed XAudio2 `clip->pcm.data()`
with the same hazard), and its contract is "the clip must outlive the voice". So `AudioSystem::ReloadClip` stops the
voices, then drops the clip, then clears the handles the components hold; every
other order is either the use-after-free or a voice that can no longer be
stopped. Which voices to stop is answered by `AudioEngine`, which records what
each one is playing: `Update` never looks at `soundFile` again after starting a
voice, so a looping source pointed at another file leaves the old voice running
on the old clip — precisely the voice a component-side search would miss.

Writes made by the engine itself are acknowledged rather than fired. The
inspector edits a material in place and saves it, so without
`AssetWatcher::Acknowledge` the next poll reads the file back over the values
still being dragged. `MaterialLibrary` holds the watcher so `Save` cannot forget.

Callbacks fire after the poll's scan, not during it, because a callback is
allowed to watch and forget paths — which mutates the map the scan is walking.

### 4c. Lighting and shadows

Lights live in a **storage buffer**, and a fragment loops only the ones that can
reach it. The 8-light cap is gone; `kMaxLights` is 256 and now bounds how many
lights may exist in a frame rather than how many may touch one pixel.

**The froxel grid.** `core/ClusterGrid` cuts the view frustum into 16x9 screen
tiles by 24 depth slices - 3456 froxels - and the CPU posts each local light
into the ones its range sphere touches. Two more storage buffers carry the
result: one (offset, count) pair per froxel, and the flat index list those pairs
point into. The fragment finds its own froxel from `gl_FragCoord` and its
view-space depth, and walks that slice.

The slices are **exponential**, not uniform: a uniform division puts almost every
froxel out where the frustum is enormous and nothing is standing, and crams the
near field - where the lamps are - into the first one.

**Directional lights are never clustered.** They are the leading entries of the
light buffer, `lightCount.y` says how many, and every fragment loops them
unconditionally. A light that reaches everywhere is in every froxel, and
recording that would cost one index per cluster to say nothing. Keeping them as
a prefix also preserves the rule the rest of the renderer depends on: the
shadowed directional is at index 0, which is what `sky.frag` reads for its sun
disc and what the cascade lookup is gated on.

Two things this broke that a screenshot would not have shown:

- **The cascade gate was on the LOOP COUNTER.** `if (i == 0)` meant "the
  shadowed directional" only while the loop index and the light index were the
  same thing. Walking a froxel's list, counter 0 is "the first light in THIS
  tile", so the directional shadow would have been applied to whatever point
  light happened to sort first, differently in each tile. It tests the light's
  index now.
- **`pointShadowMaps[slot]` stopped being dynamically uniform.** The slot comes
  from a light found in this fragment's froxel, and two fragments of one quad
  can be in different froxels. Indexing a descriptor array that way needs
  `shaderSampledImageArrayNonUniformIndexing`, which this device does not
  enable - it validated cleanly and rendered correctly anyway. Both cubes are
  sampled at constant indices now and the slot only selects between the results,
  which is free at two casters and also closes a pre-existing dynamic-indexing
  gap.

The screen-space half of the mapping has a **CPU twin**,
`ClusterGrid::ClusterForFragment`, and the GLSL is a transliteration of it. That
exists because the one bug this feature shipped with in draft - the row index
mirrored about the horizon, since the projection flips Y for Vulkan while the
grid numbers rows in view space - lived only in GLSL where no test could reach
it, and was invisible in any scene whose lamps reach every froxel anyway.

`LightSelection` still exists and is now a genuinely exceptional path: it decides
which 256 survive rather than which 8.
`positionOrDirection.w` carries the type — 0 directional, 1 point, 2 spot —
compared against 0.5 and 1.5 in the shader because it arrives as a float inside
a vec4.

Point and spot lights fall off as `1 / (1 + 0.09d + 0.032d²)`, with `range` as a
hard cutoff: past it the light is skipped outright. That curve is not
inverse-square and is not defended as physical. The cutoff is what keeps a
distant lamp out of the loop entirely rather than leaving it in to contribute
nothing visible.

| | Directional | Point | Spot |
|---|---|---|---|
| Placement | `direction`, pointing **toward** the light | world position | world position, `direction` for aim |
| Shadow target | 4 layers of one 2048² array image | one 1024² cube per caster | one 1024² array layer per caster |
| Casters | 1, and it must be `lights[0]` | `PointShadow::kMaxShadowCasters` (4; two by default) | `SpotLight::kMaxShadowCasters` (4; two by default) |
| Lookup | pick a cascade by view depth, project, 3×3 PCF | sample by direction, 5 taps | project through `spotViewProj[slot]`, 3×3 PCF; past the second, `spotViewProjHi` |
| Map read | `textureLod`, level 0 | `textureLod`, level 0 | `textureLod`, level 0 |
| Slot index | implicit: index 0 | `attenuation.y`, or -1 | `attenuation.w`, or -1 |

Placement goes through `LightWorldPosition`, which reads
`WorldTransformComponent` and falls back to the local `TransformComponent` only
when the hierarchy has not been resolved yet — which is the same answer for an
unparented light, and the only answer available before the first resolve.

This was a departure until recently, and worth keeping in mind as a shape of
bug rather than as a live one: `gatherLights` read the LOCAL transform, so a
torch parented to a character lit the world origin while the character walked
away from it. Everything else downstream — both shadow passes, picking, the
gizmo — already read the world matrix. Lights were the single exception.

**Which lights.** The array is fixed at `kMaxLights`, and a scene may hold more
than that. `SelectLights` decides which ones are passed: directional first,
since they light everything wherever they are and the shadow caster has to
reach `lights[0]`; then local lights by distance to the EDGE of their range, so
a floodlight reaching the shot beats a pinpoint lamp nearer the camera that
illuminates nothing. Stable among equals, so a scene does not reshuffle which
of its lights are lit between frames.

That is a selection rule, not culling — nine lights in one room still drops one.
What it replaced was worse than a rule: the loop took lights in registry order
and stopped at the ninth, and EnTT walks a pool in reverse insertion order, so a
scene kept the eight lights authored LAST. The sun is the first thing anyone
places, so a level that grew a twelfth lamp lost its directional light and every
shadow in the scene with it, silently. It is in `core/LightSelection.hpp` rather
than in the renderer because it needs nothing from Vulkan, and the suites
deliberately touch no Vulkan entry point.

Ambient is a scene-wide hemispheric term — sky colour above the horizon, ground
bounce below — and `FindAmbientLight` decides which light supplies it: the first
shadow-casting directional, then any directional, then any light at all. It is
chosen before the packing loop rather than read out of `lights[0]`, because it
used to fall out of EnTT's reverse iteration order, so the light created *last*
set the ambient for the whole scene and adding any lamp changed it.

**Settings.** How far the sun casts and how the cascades share it are the scene's (`RenderSettings::{shadowDistance, shadowSplitLambda}`,
60 and 0.85, the camera's far plane capping the first), shortened by a player's cap (`ShadowQualityControl`). The maps' sizes are the
manifest's (`ShadowMapSizes`: the sun's cascades, the lamps' cubes, the spot array; 2048, 1024, 1024 by default, 120 MiB, and
`ShadowSettings::MemoryBytes` says what another choice costs), and `VulkanRenderer::ApplyShadowResolution` replaces them while running:
each map builds its replacement image and framebuffers against the render pass it already has (no pipeline is rebuilt), the GPU is waited for,
they are swapped, bindings 1, 3 and 4 are written again and the shadow cache forgets everything. A request that fails keeps the old maps.
**How many lamps cast** (HK8) is a budget, `ShadowCasterBudget{point, spot}`, two and two by default and clamped to the capacity, four point lamps
(`PointShadow::kMaxShadowCasters`) and four spot lamps (`SpotLight::kMaxShadowCasters`). The scene block holds the first two spot view-projections
where it always did and the rest at its end (`spotViewProjHi`), so no member a built shader reads moved: a blob or a game's surface shader built
before reads a prefix of the block, and draws the third and fourth lamps of either kind unshadowed. The number is set by the manifest's `shadowCasterBudget`, `--shadow-casters`, and `ShadowQualityControl::RequestCasterBudget` while running. Slots are still
given in `SelectLights` order, so a lamp past the number simply does not cast; a map left past the budget is cleared once and its passes are not counted
as saved. The lamps' maps are made for the budget (step 4): one cube and one layer of the spot array (a 2D_ARRAY view even of one, which is what the
shader declares) per lamp that may cast, and one of the smallest size where none may, since the shader's descriptors must name an image; the elements of
its cube array past the cubes there are name the first. A budget raised past that room replaces them as a change of size does, one lowered keeps them.
`ShadowSettings::MemoryBytes(sizes, budget)` is the figure: 120 MiB at the default, 92 at one and one, 64 at none. The frame has `ShadowSettings::PassCount(budget)` depth passes (four cascades, six a point lamp, one a spot lamp; 18 by default), which is
what the statistics panel says "of".
What filters a shadow does not all scale with its size: the sun's and the spot lamps' 3x3 PCF steps by one texel (`textureSize`) and the sun's
normal offset follows its texel, so their soft edge shrinks in world units as the map grows; the point lamps' five taps have a fixed angular
radius (`0.006` of the major axis) and a depth-space bias, so a cube at 512 and at 3072 filters over the same angle (about 1.5 texels apart
at 512, 9 at 3072). That stays as it is: a change would be GLSL and would move every point-lit picture.
**Every shadow map is read at level 0, through a sampler with no anisotropy.** The scene shader reads them inside the light loop, behind early returns and
across the cascade blend, where the implicit derivatives of a `texture()` read are undefined, so each read is `textureLod` (`test_materials` holds it on the
text). `VulkanImage::makeSampler` gives no depth format anisotropy, whatever the filter: a map has one mip level and one filter, so anisotropy was the only
way such derivatives reached the value. `test_gpupass` draws a striped depth picture through the maps' samplers and reads the texels at its points.

**Cascades.** The directional shadow is four cascades in the layers of one array
image. The splits blend a uniform division with a logarithmic one (`lambda` = 0.85):
purely logarithmic packs almost everything into the first cascade and starves
the distance, purely uniform wastes the near cascades where the detail is
visible. The last split is pinned exactly to the shadow distance so the shader's
"past the last split means lit" test lines up with the fit rather than
approximately agreeing with it.

Each cascade fits the bounding sphere of its camera slice, not a box in light
space: a sphere is invariant under camera rotation, so the extent does not
breathe as the camera turns. The radius is padded by 1.02, quantised up to a
multiple of 0.5, and the world texel size derived from the **final** radius; the
centre is then snapped to that texel grid in light space, on X and Y only. The
order is load-bearing — deriving the texel before padding and quantising leaves
the snap grid mismatched against the grid actually sampled, and every shadow
edge crawls as the camera moves. Leaving Z alone keeps the depth row of the
projection identical across all four cascades and across frames.

The depth range along the light axis is measured over the whole scene rather
than per slice. `depthClampEnable` is `VK_FALSE`, so a near plane fitted tightly
to one slice would clip casters standing between the light and that slice and
drop their shadows with no other symptom. Each cascade also carries its own
culling frustum for the depth pass; culling it against the camera instead would
make shadows pop as casters behind the camera left view.

Acne is handled mostly in the shader: a normal offset scaled by that cascade's
world texel size, plus a residual 0.0006 constant. The rasteriser bias is
correspondingly small (0.6 constant, 1.1 slope). It was retuned down when
cascades arrived — the old constants were set against a fixed ortho range, and a
cascade's depth range spans the whole scene along the light axis, which turned
the same numbers into several times the world-space offset and visibly detached
contact shadows.

**Point lights** render six faces into a cube map, one render pass per face,
each culled against its own frustum. That is the reason for six passes rather
than one multiview pass: multiview would rasterise every caster into every face
and throw away exactly the culling the depth pass exists to do. The shader does
not need the six matrices — a face looks straight down its major axis through a
90° frustum, so the depth that was stored can be reconstructed from the distance
along that axis alone, and the matrices never have to reach the shader at all.
`test_pointshadow` pins the reconstruction against `BuildFaceViewProj`.

**Spot lights** reuse the `ShadowMap` class with `SpotLight::kMaxShadowCasters`
layers instead of four: the same render pass, format selection, per-layer
framebuffers and sampler, and the same project-and-compare lookup shape. What
they do not reuse is the fitting. A spot is one perspective frustum from
`SpotLight::BuildViewProj`, whose field of view is the outer angle doubled and
widened 5%; using the half angle would light a cone the map does not cover, and
everything outside it would be lit through walls. The Vulkan Y flip is applied
to the projection *before* it is combined with the view — negating the same
element of the finished product is not a flip at all, since that element is a
combination of the view's rows, so it corrupts the transform instead. A test
comparing it against the cascade convention is what caught that.

Every cube face and every spot layer is recorded and cleared each frame, whether
a light claimed the slot or not. An untouched image keeps the layout it was
created with while its descriptor claims it is ready to sample, and the cubes are
a single descriptor array — one untouched slot is enough to invalidate all of
them. The clear also discards whatever the previous frame left, which would
otherwise be a shadow cast by a light that has stopped casting; a cleared depth
of 1.0 reads as no occluder anywhere, and therefore as lit. All three depth
passes record through one depth-only pipeline, front-face culled so acne lands
on faces the camera cannot see.

**A light carries its own shadow slot.** The cube index lives in
`attenuation.y`, the spot layer in `attenuation.w`, -1 in each meaning "does not
cast". A parallel array indexed by light order would desync by construction,
because `gatherLights` *reorders* the lights: the first shadow-casting
directional is swapped into slot 0. Within `GpuLight` the same care applies at
field granularity — `attenuation.x = light.range` rewrites only x, precisely
because y, z and w already hold the cube slot, the spot's inner cone cosine and
the spot layer. Assigning the whole vec4 there is what once made every point
light report cube slot 0.

The directional case is an invariant spanning two files, and both halves are
needed:

```
gatherLights   -> swaps the first shadow-casting directional into lights[0],
                  and returns its direction
shader.frag    -> applies shadowFactor only when (i == 0 && w < 0.5)
```

Drop the swap and the cascades are still built from the direction `gatherLights`
returned, but applied to whichever light happened to land in slot 0 — shadows
cast from a direction nothing in the scene is lit from. The gate is
directional-*only*: a point light sitting in slot 0 still reaches its cube
through the later branch, and a second directional light is lit but never
shadowed. One shadowed directional light is the limit.

**Descriptor sets.** Set 0 is per-frame and has fourteen bindings; set 1 is
per-material and has four, rebound per draw.

| Set 0 | Contents | Stages |
|---|---|---|
| 0 | UBO: camera, cascade transforms and splits, ambient, spot transforms, fog, cluster and environment parameters | vertex + fragment |
| 1 | cascade shadow maps, `sampler2DArray`, 4 layers | fragment |
| 2 | this frame's joint palette, storage buffer | vertex |
| 3 | point shadow cubes, `samplerCube[2]` | fragment |
| 4 | spot shadow maps, `sampler2DArray`, 2 layers | fragment |
| 5 | every light in the frame, storage buffer, directionals first | fragment |
| 6 | per-froxel (offset, count) table, storage buffer | fragment |
| 7 | the flat light-index list those pairs point into, storage buffer | fragment |
| 8 | irradiance cubes, `samplerCube[2]`, one per environment probe | fragment |
| 9 | prefiltered cubes, `samplerCube[2]`, one per environment probe | fragment |
| 10 | this frame's texture coordinate transforms, storage buffer | fragment |
| 11 | this frame's per-draw records, one per INSTANCE, storage buffer | vertex + fragment |
| 12 | this frame's 2D point lights (`Light2DComponent`), a count and a flat list, storage buffer | fragment |
| 13 | the shadows those 2D lights cast (`Light2DShadowsComponent`): a count, per-light ranges, a mask and the strips, storage buffer | fragment |

Bindings 5 through 7 are why there is no `MAX_LIGHTS` any more: the light array
used to live inside the uniform block as a fixed eight, and a storage buffer
makes its length a runtime count instead of a number compiled into every shader
that reads the block.

Binding 10 is there for the same reason binding 2 is. Both are per-frame arrays
a draw indexes into, because a push constant block is exactly 128 bytes — the
guaranteed minimum — and a joint palette and a texture coordinate transform are
both per-draw data that does not fit in what is left. Slot 0 of the transform
buffer is always the identity and is written every frame, so a draw that never
asked for one indexes it and gets its coordinates back unchanged, with no branch
and no bounds test in the shader.

Binding 11 is that argument carried all the way. The 128 bytes themselves became
per-frame array data: the scene pass no longer pushes anything, it writes one
`PushConstantData` record per instance into binding 11 and the shaders read
`instances[gl_InstanceIndex]`. That is what lets consecutive compatible draws be
one `drawIndexed` with an instance count, since the only thing that used to
differ between them travelled in the one piece of state a draw call cannot
batch. `gl_InstanceIndex` is a vertex input, so the fragment stage receives it
as a **flat** varying rather than reading it directly. The depth pass still
pushes a real push constant — it draws no instanced batches, so it has nothing
to gain and a smaller block to fill — which is why the 128-byte layout and its
`static_assert` are still live even though the scene shaders no longer declare
one.

Binding 12 is the 2D sprite path's lights, and deliberately not bindings 5 to 7:
those lights are tied to the camera's depth slices, chosen by importance and
given shadow slots, none of which means anything to a flat sprite under an
orthographic camera. `Light2D::GatherLights2D` packs every enabled
`Light2DComponent` as a 32-byte std430 record (world x and y, the light's
**height** as z, range, colour x intensity, layers) behind a 16-byte header, at
most `kMaxLights2D` (64). A light of zero colour is left out, as Ethanon leaves it
out; one past the cap is dropped and logged once per change. The buffer is
written every frame, a count of zero included, because `shadeSprite2D` reads the
count for every 2D sprite fragment. The header is the count, the frame's
specular eye (`Light2DEye`, two floats, below) and a word of padding:
`Light2D::MakeHeader` builds it, zeros for the eye when the registry context
holds none, which are the bytes the padding was.

The three sampler shapes are not interchangeable. The cascades must be one array
image because the per-fragment cascade choice is not dynamically uniform — it
differs within a quad at every split seam, which is undefined behaviour rather
than a style preference. The point shadows are an array of two separate cube
descriptors rather than one cube-array image, so no optional device feature is
required, and the slot they are indexed with is read out of the light block
rather than computed per fragment. The spots are a single descriptor over a
layered image, because a spot is sampled exactly like a cascade.

Set 1 is albedo, a tangent-space normal map, one packed map holding
occlusion, roughness and metallic in R, G and B - the channels glTF packs them
into - an additive **overlay** (binding 3) and a **gloss** map (binding 4). A
single set is what previously forced every object to sample one globally bound
texture. Five, with the scene set's ten (four of them the point lamps' cubes), is
fifteen samplers in the fragment stage, under the sixteen
`maxPerStageDescriptorSamplers` every device guarantees; with the scene's depth it is
sixteen sampled images, all of `maxPerStageDescriptorSampledImages`
(`renderer/SceneLimits.hpp`).

The overlay is `MaterialComponent::overlayTexturePath`: a map sampled at the
surface's own coordinates and added after everything that multiplies the albedo,
undimmed by the tint. A 2D engine's per-sprite lightmap is the case it exists
for. Only the 2D sprite path below samples it; every other path binds it and
never reads it. A material without one binds a built-in 1x1 black **data**
texture (`TextureRegistry::GetBlackTexture`), uploaded after the checkerboard so
the ids `RenderableComponent`'s literals name for the other built-ins did not
move, and protected from `Invalidate` like them. Each slot of a set falls back to
its own neutral - checkerboard, flat normal, neutral ORM, black, white -
in `MaterialSets::ResolveKey`, which `test_materials` holds to it. A mesh
section has no overlay or gloss (a file's surface names neither), so sections
bind black and white.

**The emissive map** (`MaterialComponent::emissiveTexturePath`, HK12) shares that
slot instead of adding a sixth sampler (the budget is what keeps room for more
lamps). On a LIT surface drawn by the stock shader, which never reads the
overlay, the sync puts the map there, as colour and black when unreadable, and
says so on the renderable (`emissiveMapped`), and `BuildRecord` sets
`PushConstantData::kEmissiveMap` (bit 28) from that, never from the component, so
the switch and the picture it reads cannot disagree for a frame. The emission is
then the texel times `emissive.rgb`. An unlit surface, a sprite among them, keeps
its overlay; so does a surface shader's draw, and a mesh with several surfaces
draws its file's maps, with no switch. `shader.frag` samples it in the lit
path's emission alone (shader batch W6-1; `kEmissiveMapSampled`, which
`test_materials` holds to the file, and `test_gpupass` holds the picture): shader
blobs built before that batch glow by the colour and strength alone. The compact
scene set has no lit surface, so it has no emissive map either.

**Blended soils** (`MaterialComponent::soilBlend`, HK11) take all five slots
instead. On a LIT surface, not skinned, drawn by the stock shader, whose block
is on and names a weight map (`RenderSystem::UsesSoilBlend`), and on a mesh of
one surface, the sync loads the weight map as DATA into binding 0 and soils A to
D as colour into bindings 1 to 4 (`soilBlended`). A mesh of several surfaces
draws each with its file's maps and ignores the block: its sampler and its
cut-out shadow are those of the same entity without it. A level of detail of
several surfaces on a blended ground draws its file's maps too, with a repeating
sampler and a solid shadow, as the ground's own mesh decides the block.
`BuildRecord` sets `PushConstantData::kSoilBlend`
(bit 29) with the soil scale in `skinJointCount` as a float's bits, the UV slot
cleared and no cut-out; the set repeats, and the shadow caster is solid.
`shader.frag`'s `soilAlbedo` is `core/SoilBlend.hpp` on the GPU: the weight
map's channels divided by their sum (nothing painted is soil A), each soil read
at the mesh UV times the scale, the mix taking the albedo map's place before the
vertex colour and the tint, on the compact scene set too. The weight map is read
at its BASE level, half a texel inside: the clamp that stops the repeating
sampler bleeding one edge into the other is a base-level half texel, so a smaller
level would bleed again, and a weight map with many more texels than the ground
covers can shimmer seen from far. There is no normal map and no ORM on such a
surface (its own normal, roughness, metallic and AO constants), and the emissive
map, the overlay and the gloss are not used. `test_materials` holds the shader
to the record and `test_gpupass` the picture to the twin
(`PushConstantData::kSoilBlendSampled`): shader blobs built before batch W6-1
do not know the bit and draw the slots as ordinary maps.

The gloss map is `MaterialComponent::glossTexturePath`, sampled as **data** by
the 2D sprite path's highlight alone (below): white when unnamed, so a specular
strength by itself is a uniform gloss, and black when named and unreadable, so a
missing file adds no highlight. Per entity like the overlay, repointed, saved as
`"GlossTexture"` only when named, and in the resource signature.
`AcquireMaterialSet` keeps its four-id form beside the five-id one, meaning the
white neutral: a game's own call from before the gloss map - Magic Portals'
`--visit-levels` asks for each lightmapped sprite's set by four ids - still
compiles and still gets the set the renderer draws that sprite with.
The path is per entity and not on `MaterialAsset`: an overlay is one surface's
own bake. It is repointed with the other maps, but **not watched** for hot reload
unless a game sets `GameManifest::assetWatchOverlays` (S31; it is the `Bulk` tier of
`AssetRefs`): a 2D game names hundreds (Magic Portals ships 730), `Watch` never
forgets a path, and a stat per path per frame over 730 files measured 4.6 to 6.6
ms (a stat per path per quarter second is a sixteenth of that).

**The 2D sprite record.** An unlit material with `sprite2D.enabled` is drawn by
`shader.frag`'s `shadeSprite2D`:
`base = clamp(texel * tint * ambient + overlay * strength, 0, 1)`, the way a
GLES2-era 2D engine draws a lit sprite's first pass, clamped as its fixed-point
target clamps one draw. The per-draw record does not grow: the unlit path never
read `material.xyz`, `emissive` or most of the flag bits, and
`RenderSystem::ApplySprite2D` gives them a second meaning, applied after the
material and surface-override branches of the record's builder so neither
overwrites it:

| Field | PBR / plain unlit | with `kSprite2D` |
|---|---|---|
| `albedoColor.rgb` | tint | tint x ambient |
| `albedoColor.a` | alpha factor | alpha factor |
| `material.x` / `.y`, `.z` / `.w` | roughness / metallic, ao / cutoff | overlay strength / base line (`kVertical2D`, else 0), specular strength (0 = none) / cutoff |
| `emissive.rgb` / `.w` | emission / occlusion strength | tint without ambient / lighting height |
| `probeIndex` | environment slot | the specular power's float bits, while the strength is above 0 |
| `flags` bits 0-4 | unlit | unlit, `kSprite2D`, `kNormalYDown`, `kPremultiplied`, `kVertical2D` |
| `flags` bits 8-19 / 20-27 | UV slot / unused | UV slot / 2D light mask (`PackLightMask`) |

**The 2D light term.** After the base, a sprite whose light mask is not zero
adds one term per binding-12 light whose layers share a bit with it:
`clamp(texel * tint * colour * (1 - d2/r2) * dot(L - P, N) / d, 0, 1)`. `P` is the
fragment's world x and y with the surface's **lighting height** (`emissive.w`) as
z, never the quad's own z, which in a 2D scene is draw order. The tint is the one
without the ambient (`emissive.rgb`): a lamp is not dimmed by the room it is in.
`N` is the normal map decoded and not renormalised, its green flipped under
`kNormalYDown`, carried along the model's first two columns so a rotated or
mirrored sprite turns its normals with it. Quadratic falloff with no constant
term, a clamp per light rather than per sum, and premultiplied output that adds
the light at full weight over a partly transparent texel are what a GLES2-era 2D
engine's separate `One, One` light pass does. A mask of zero skips the normal
fetch and the loop, and then the path's output is its base to the bit.

**Standing up.** `sprite2D.vertical` lights an upright thing - a statue, a
barrel, a pillar - as a plane standing on the ground rather than lying on it,
as Ethanon lit its `ET_VERTICAL` entities (`pixelLightVS.cg`
`verticalSprite_ppl`, `vPixelLight.cg`). It is the flat frame above turned a
quarter turn about the world x axis through the base line
`y = sprite2D.verticalBaseY` (`material.y`) at the surface's height, point and
normal alike: `P = (x, baseY, height + (y - baseY))`, `N = (n.x, -n.z, n.y)`. A
row higher up the sprite is higher in the lighting space, every row stands on
the base line, and a flat texel faces world -y, down the screen, so only a light
below the base line reaches it. Ethanon added a vertical sprite's light
unweighted by the texel's alpha; that is `BlendMode::Premultiplied`, as it is
for any sprite, not a second mechanism.

**The highlight.** `sprite2D.specularStrength` above zero adds Ethanon's
`mainSpecular` to each light's term, before the one clamp:
`colour * gloss.rgb * strength * albedo alpha * pow(saturate(dot(N, H)), power) * (1 - d2/r2)`,
`H` the Blinn half vector between the light and an eye. The eye is one point
per light, `(L.x, 2 * mirrorY - L.y, height)` - Ethanon's fake eye, the light
mirrored across a line three quarters down its screen at height 768 - from the
registry context's `Light2DEye`, which a game sets as its camera moves; it rides
in binding 12's header. The strength travels in `material.z` and the power in
`probeIndex`, which only the PBR exit reads. A strength of zero runs the loop the
path ran before, unchanged, rather than a second loop fed zeros. The colour is
colour x intensity: a port of an engine whose highlight ignored a scene-wide
intensity divides it out of the strength. The original's light-pass alpha test
(a pass whose alpha is 1/255 or less draws nothing) is not modelled, for the
diffuse term or this one.

The loop has a CPU twin, `Light2D::WorldNormal`, `StandUp`, `Contribution` and
`SpecularContribution`, which `test_light2d` tests the way
`ClusterGrid::ClusterForFragment` stands in for `clusterIndexFor` - and holds to
the original's Cg, transliterated in the suite, through the mapping a port
uses. The shader's copies of the five switches, the mask's shift and width, the
light record, the buffer's header and its cap, the gloss binding and the fields
the stand-up and the highlight read are held to the C++ by `test_materials`,
which reads `shader.frag` as it reads the UV slot's.

**A light's own shadows.** Ethanon baked a static light into each static
sprite's lightmap with the shadows cast from it drawn over that light's pass
alone, so such a shadow took away its own light and never the ambient or
another lamp. A light may carry the shadows it casts as a
`Light2DShadowsComponent` (strips of Ethanon's projected-shadow shape, five
corners in world xy, and an opacity), and the registry context a
`Light2DShadowMask` (the shadow image's alpha). `Light2D::GatherShadows2D`
packs them in `GatherLights2D`'s own light order into binding 13 - a 16-byte
header, one (first, count) per light, the mask, the strips at 64 bytes - so a
light dropped over the cap takes its strips with it. A sprite that asks
(`sprite2D.lightShadows`, the low byte's last switch) multiplies each light's
clamped add, highlight included, by the product of `1 - opacity * mask(uv)` over
that light's strips covering the fragment's world xy; the alpha test decides
first whether the light adds at all. Without the switch, or with no strip in
the frame, the add is the one it was. Its CPU twin is `Light2D::ShadowMaskAt`,
`ShadowStripUv` and `ShadowKeep`.

One packed map rather than three separate ones, because that is what an
exporter writes and what an author paints, and because three bindings would
be three samplers and three descriptors for data that is one byte each. Its
channels **multiply** the per-material constants rather than replacing them:
replacing would make the two ways of authoring a surface exclusive - either
uniformly rough, or entirely at a texture's mercy with no way to dial the
whole thing smoother - while multiplying makes the constant a master control
and makes the no-map case exactly the arithmetic that was there before. It is
also what the glTF specification says the factors mean.

A material with no map samples a 1x1 white **data** texture, so the multiply
is a no-op and the fragment stage needs no branch. Its own built-in rather
than the white albedo, which is uploaded sRGB: white survives that decode
either way, so reusing it would have worked right up until somebody changed
the neutral to anything other than white.


**The red channel is the trap.** glTF says of a metallic-roughness texture that
"the red and alpha channels are not specified and their values are ignored" -
so red is legally anything, and exporters write zero. Read as occlusion, that
zeroes the ambient term for the whole surface: a valid file rendering pitch
black wherever no light directly reaches it, with nothing to say why. So
`MaterialComponent::occlusionStrength` says how much of red to believe, using
glTF's own formula `1 + strength * (sampled - 1)` - exactly 1.0 at strength 0,
so ignoring the channel is the same arithmetic rather than a branch. It travels
in `PushConstantData::emissive.w`, which was documented padding.

`GltfLoader::ChoosePackedMap` makes the decision and is split out of the import
so it can be tested without a file: the strength is the file's own only when an
occlusion texture named the SAME image, compared as resolved paths rather than
texture indices, because two texture entries can name one image through
different samplers. An occlusion texture with no metallic-roughness one is not
imported at all - an AO bake is greyscale, so its green and blue would drive
roughness and metallic too, and every crevice would come out smoother and less
dielectric than the surface around it.

Every built-in fallback is protected from `Invalidate` and `ReplaceRGBA` by one
predicate rather than a hand-written list, because `Acquire` caches a failed
load under the real path's key: invalidating that path would otherwise reach in
and destroy a texture every material in the scene is sharing. And the fallback
is a parameter rather than something derived from the `srgb` bool, which now
separates three kinds of texture and could only ever answer two - deriving it
handed a broken ORM path the flat normal, which as packed ORM reads as half
occlusion, half roughness and fully metallic.
The binding count is one constant, `VulkanPipeline::kMaterialBindingCount`,
read by both the layout and `TextureRegistry`'s descriptor pool. It used to be
a literal `2` in each, which is the shape of mistake that does not fail: a
pool sized for two bindings while the layout declares three does not error, it
quietly runs out of sets a third early, hundreds of materials into a scene
nobody was testing. The set cache is keyed on all five texture ids,
ordered rather than hashed - five 32-bit ids do not pack into a 64-bit key,
and a hash collision would render one material with another's maps and say
nothing about it.

**Sets go back to the pool.** For most of the engine's life they did not: the
pool had no `eFreeDescriptorSet` flag, and `Invalidate` and `ReplaceRGBA` erased
sets from the cache without freeing them. The capacity check read the cache's
size, so it undercounted the pool, and the allocation past the real limit threw
`ErrorOutOfPoolMemory` mid-frame. Walking Magic Portals' 67 lightmapped levels
in one process, with a set per lightmap dropped at each unload, did that at the
44th level with 64 sets cached. Now the pool is freeable and holds
`MaterialSets::kMaxSets` (1024). A dropped set is freed through
`VulkanDevice::DeferDestroy`, because a command buffer from the last two frames
may still bind it. It stays counted in `MaterialSets::Ledger` until the free
runs, and the cap is checked against that count (`MaterialSetsInPool()`), not
the cache's (`MaterialSetCount()`). A full, out-of-memory or fragmented pool
hands out the white fallback's set and logs it. vulkan-hpp throws the latter two,
so the old empty-vector check could never run. The queued free holds the pool
through a `weak_ptr`: the renderer destroys the registry, and its pool with
every set in it, before it flushes the deferred queue at shutdown.
`Ledger` and `TakeNaming`, which picks the sets naming a dropped texture in any
binding, are tested in `test_materials`. The free itself needs a device, so it
is proved only by `MagicPortals --visit-levels`. Since the port draws its
lightmaps as material overlays, the walk watches the sprites' own sets rather
than acquiring its own: 1,460 lightmap sets over two passes, peaking at 91 live.
The pool equalled the cache at every level, and validation was active and silent.

A recycled set can come back with the same **handle** naming other textures.
Nothing else in the engine held one across frames except the shadow pass
signature, below, which now mixes in the texture generation.

Three values are duplicated into `shader.frag` by hand, each with a comment
naming the C++ constant it must match: `POINT_SHADOW_CASTERS`,
`SPOT_SHADOW_CASTERS` and the point light near plane, `0.05`. Nothing links
them, so the match is maintained by hand. That is the drift the depth pass
avoids structurally instead: it takes its transform in a push constant, so
`shadow.vert` never declares the UBO block at all and cannot fall out of step
with the three other declarations of it — a mismatch nothing diagnoses.

### 4d. Recording the depth passes, and not recording them

A frame has **eighteen** depth passes at the default budget: four cascades, six cube faces for each of
two point-light slots, and one for each of two spot slots (32 at four and four).

Every one of them used to walk the registry from scratch — two component
lookups per entity, a mesh-registry lookup, a `try_get` for the skin, and an
eight-corner transform to build the world bounds — and all of that is identical
in all eighteen, because the world bounds of a crate do not depend on which
light is looking at it. `RenderSystem::GatherShadowCasters` builds the list once
and the passes read it. The only per-pass work left in the loop is the frustum
test, which is the part that genuinely varies.

**And then most of them are not recorded at all.** A shadow map is a function of
the light's transform and the casters it can see; rendered twice from the same
inputs it is the same image twice. `ShadowPassSignature` reduces those inputs to
a 64-bit value and `ShadowCache` remembers what each pass was last recorded
from, so a pass whose signature has not changed is skipped.

| | recording every pass | skipping unchanged passes |
|---|---|---|
| demo scene, release | 0.093 ms | **0.011 ms** |
| 1000 casters, release | 0.50 ms | **0.25 ms** |
| demo scene, debug | 0.45 ms | 0.047 ms |
| 500 casters, debug | 3.32 ms | 0.40 ms |

**Both rows, because only one of them is the truth about a shipped game.** A
Debug build of this engine runs between three and two hundred times slower per
zone than a Release one — EnTT's lookups and GLM's operators are entirely
unoptimised — and the ratio is not uniform, so a Debug profile does not merely
scale the frame, it *reorders* it. At a thousand entities Debug says the frame
is 34 ms and that the editor's UI and the transform resolve dominate it;
Release says the frame is 1.5 ms and that the two shadow-recording zones are
the largest thing in it. Optimisations chosen from the first list would mostly
have been aimed at work that does not exist in the second.

This one survives the change of build — 0.24 ms out of a 1.5 ms release frame
is a sixth of it — because command recording is the one thing an optimiser
cannot remove. It is the zone with the smallest debug-to-release ratio in the
engine, 2.6x against 80x for the transform resolve and 210x for resource
syncing.

Three decisions in that are worth the words:

- **The signature is taken after culling, not over the whole scene.** A
  signature over every caster is dirtied by anything moving anywhere in the
  level, which in a scene where anything moves means never skipping a pass — a
  cache that is perfectly correct and never hits. Per-frustum means a crate
  moving at the far end of the level leaves the lamp over here alone. The cull
  is the cheap half of a pass, so paying for it twice on the frames that do
  record is a good trade against paying for the whole pass on the frames that
  need not.
- **A pass is always recorded the first time**, tracked by its own flag rather
  than a reserved signature value. A shadow image is created in an undefined
  layout and only reaches a readable one by being rendered through the pass, so
  a slot that has never been recorded is not stale, it is unusable — and since
  the cube maps are one descriptor array, one untouched slot invalidates all of
  them. Skipping is safe only *after* that first record: the pass declares
  `initialLayout = eUndefined`, so it discards what was there when it runs and
  leaves the image readable when it ends, and not running it leaves both the
  contents and the layout exactly as the last record left them.
- **An unclaimed slot signs for an empty pass under a zero light matrix.** Two
  frames with the slot unclaimed agree, so the clear is not repeated; the frame
  a light *leaves* a slot does not agree, and clears away the shadow it was
  casting.

**The joint palette** is the one input a pass' casters do not carry, so it is mixed into the seed every signature starts from
(`RenderSystem::DigestPalette`, eight bytes at a time: 0.11 ms for 9,200 matrices on the cloud box, where byte-serial FNV took 0.76). The price
is that while ANY skin animates every one of the eighteen passes records again, the unclaimed slots' clears included; mixing only each
caster's own matrices into the passes that hold it would fix that, and is not built (HK1 step 5, card HK1).

The palette itself is one storage buffer per frame in flight, sized at construction from `GameManifest::skinPaletteMatrices` (8,192 by
default, clamped by the device; `core/SkinPalette.hpp`), and `AnimationSystem::GatherPalettes` packs every active skin (one slice for a shared pose group, 8w) back to back in registry
order. When they do not all fit, the skins that a camera of the frame draws are served first (their posed bounds meet its frustum, on a layer it
draws: the main camera, the overlays of 5f and the cameras of the pictures something shows, 5g) and the rest fill what is left, in registry
order both times: by membership of a view and never by distance, so a base moves only when a skin crosses a frustum (a moved base re-records
the passes holding it). A skin with no room draws in its bind pose, is counted (`Stats::skinnedDropped`, the `Skinned dropped`
`[Counts]` row) and warned about when the number changes.

The cost when nothing can be skipped is real and worth stating: on the demo
scene in play mode, where a scripted satellite moves every frame and keeps the
cascades dirty, the shadow half of the frame goes from 0.45 ms to 0.52 ms — the
signature is computed for every pass whether or not it saves one. The obvious
refinement is for the signature pass to hand its culled list to the recording
pass so the cull happens once rather than twice; it is not done.

Tested away from the renderer, in `tests/test_shadowcache.cpp`, because the
decision is the part that can be wrong and the recording is not: a cache that
never invalidates renders a perfectly plausible frame that happens to be last
frame's, and it looks entirely correct in a screenshot of a scene that is
standing still. An end-to-end pixel comparison would also need play mode to be
reproducible, and it is not — three runs of the same binary on the same scene
give three different images, because the simulation clock is the wall-clock
frame delta.

### 4e. Levels of detail (HK3)

An entity may carry `LodComponent { levels, hysteresis }`: each level is a mesh file and the distance it is drawn from. Level 0 is not listed, it is the entity's own `MeshComponent`, so an entity without the component is exactly what it was. The component is scene data (codec key `"Lod"`, written only when there are levels; its level files are a row of `AssetRefs::Table()`, so they are watched, fetched and re-pointed); what it resolves to is runtime state on `LodStateComponent`, never saved and never hashed, because the camera is not part of the simulation.

Three places, in this order in a frame:

1. `RenderSystem::SyncResources` resolves each level's file to a mesh id, once, until the file, the list or the registry's generation changes, sorted by distance, and resolves its surfaces' textures. A file that does not load is refused with one log line. On a rigged unit a level must have the unit's rig, joint for joint by name, parent and inverse bind (`Lod::RigMatches`), because the palette is built from the unit's inverse binds and a level's vertices index into it; a level marked `unskinned` is drawn rigid and needs no rig. A caller that passes no `AnimationLibrary` cannot compare, so a skinned entity takes only unskinned levels.
2. `Lod::Update`, in `VulkanRenderer::DrawFrame`, once a frame before the palette and the gathers: distance from the camera to the centre of the entity's bounds, `Lod::Select` with hysteresis (up at the distance, down only below distance x (1 - hysteresis)). Choosing once means the scene pass and the shadow passes cannot disagree, and nothing switches twice in a frame.
3. `GatherDraws` and `GatherShadowCasters` draw the chosen mesh. The shadow of a unit is the shadow of what the CAMERA sees it as, whichever light is looking: a unit never casts one shape and shows another.

What stays level 0's: the bounds culled (a level that is larger than its unit is culled by the unit's box, so levels should fill the same box), picking, physics and the cascade fit, and the entity's material. A level's own surface colours apply as a multi-surface mesh's do; a single-surface level takes the entity's material and its textures.

A far level marked `unskinned` is also given no room in the joint palette (`AnimationSystem::GatherPalettes` skips it: -1, not counted as dropped, not part of the demand that lets the camera choose), so a distant crowd stops competing with the units on screen. The level file's vertices are drawn as loaded, placed by the entity's transform: a static mesh looks as exported, while a skinned glTF is drawn with its raw vertices, not its rest pose, so author such a level without a skin. Its pose is still evaluated every frame unless an animation budget holds it (8w).

There is no cross-fade, no simplifier and no per-section choice: a level is authored, and it pops where the distance says.

### 5. Colour pipeline

There is exactly **one** sRGB encode in the chain. It used to happen at the end of
`shader.frag`, which was correct while that shader produced the final image; it
now happens in the composite, at the end of the bloom chain, and nowhere else:
`bloom_composite.frag`, or the finishing composite `bloom_composite_fx.frag` when a
scene asks for one of its additions (below).

`shader.frag` writes linear radiance, unbounded and un-encoded. It has to: the
bright pass thresholds at `kThreshold`, which is 1.0, so tone mapping before it
would flatten exactly the highlights bloom exists to find. The scene target is
therefore floating point, and stays floating point through the blur, until the
composite adds the bloom back, applies Reinhard and encodes once.

| Stage | Format | Why |
|---|---|---|
| Colour textures | `R8G8B8A8Srgb`; `R8G8B8A8Unorm` in a `DisplayEncoded` scene | decoded to linear on read, which is what the PBR maths expects - unless the scene says its numbers are display values (below) |
| Data textures (normal and packed ORM maps) | `R8G8B8A8Unorm` | a normal map stores directions and an ORM map stores three numbers the shader multiplies straight into roughness, metallic and occlusion; a transfer function would bend all of them |
| Offscreen scene colour and its MSAA resolve | `R16G16B16A16Sfloat` | linear HDR, so highlights can exceed 1.0 and the bright pass has something to select |
| Bloom bright and blur, half resolution | `R16G16B16A16Sfloat` | still linear; half resolution because a blur is low-frequency and full resolution costs four times the bandwidth for an image nobody can tell apart |
| Bloom composite output, full resolution | `R8G8B8A8Unorm` | tone-mapped and encoded here; an SRGB target would encode a second time |
| Swapchain surface | `B8G8R8A8Unorm` or `R8G8B8A8Unorm`, `eSrgbNonlinear` colour space | the composite output arrives already encoded, and ImGui's style colours are authored as display-referred sRGB; the backend converts neither |

`VulkanOffscreen::kColorFormat` is an alias for `BloomPass::kHdrFormat`, so the
scene target and the chain that reads it cannot drift apart. Both the
multisampled colour attachment and the resolve attachment carry that format,
which means the resolve averages linear radiance rather than encoded values.

Depth goes through `VulkanDevice::FindDepthFormat`'s candidate list, and the
shadow maps query `getFormatProperties` themselves before settling on
`D32Sfloat`, falling back to `D16Unorm` where it cannot be both attached and
sampled. Neither bloom format is checked against the device at all: both are used
unconditionally, with no fallback path.

**Nothing here fails loudly when it disagrees.** Every format involved is
individually legal, so a mismatch produces no validation error and no visible
failure at creation — only a wrong picture:

- An 8-bit scene target clips every value above 1.0 on store, which is precisely
  the set of pixels the bright pass exists to find. Bloom degrades into a uniform
  haze around near-white instead of light spilling from bright sources.
- Moving the encode moved the clear colour with it. The offscreen clear is
  `0.00023`, the linear radiance that comes back out at 0.02 on screen:
  `pow(x / (1 + x), 1/2.2) == 0.02`. It was 0.02 while it was written straight to
  a UNORM image and shown verbatim; carried unchanged through the new tone map
  and encode it arrived at about 0.18, which turned the background from
  near-black into mid-grey.
- Moving the encode also forced `grid.frag` to pre-linearise its authored sRGB
  colours with `pow(color.rgb, vec3(2.2))`, because it blends into a target that
  has not been encoded yet. Without it, a value meant to be displayed as 0.2 is
  treated as 0.2 of linear light and the grid reads far brighter than it was
  drawn.

**Drawn after the encode: the screen overlay.** One thing a game draws must NOT
go through this chain: a HUD whose art was authored for display-space blending.
Through the scene target a white picture comes out at 186 of 255 (linear 1.0
leaves Reinhard as 0.5), its edges bloom from half the threshold up, and a
translucent control reads with a contrast that depends on the picture behind it
- 0.32 over a bright background and 0.56 over a dark one at an alpha of 0.47,
where display-space blending gives exactly the alpha over anything. No colour or
alpha chosen before the chain can undo that: white would need infinite radiance.

`core/ScreenOverlay` is an immediate-mode list of quads, published in the
registry context like `WorldShapes` and consumed and cleared by the renderer
once a frame. `BloomPass::RecordOverlay` opens a second pass over the composited
`R8G8B8A8Unorm` image - loaded, not cleared - and `screen_overlay.vert/.frag`
draw each quad there with blending on and no conversion either way: the texture
is acquired UNORM (`srgb` false), so a texel is the byte in the file, and what is
written is a display value. Order of `Add` is order of drawing; there is no
depth. `--screenshot` reads that same image, so a capture shows the overlay; the
swapchain's ImGui pass, which the screenshot does not read, would not have.

A game whose picture is scaled can ask for the overlay at the window's own
resolution instead (`GameManifest::screenOverlayPlacement`): the editor places a
draw callback after the picture's image (`renderer/WindowOverlay.hpp`), and the
same quads, with the same shaders and blend, are recorded inside the swapchain
pass, so text and edges are not stretched with the picture. Then `--screenshot`
holds no overlay, and `--screenshot-ui`, which reads the window, holds it.

A game emits the overlay from `OnUpdate`, once a frame: a list emitted on the
tick would be empty on a frame with no tick and doubled on one with two.

The picture's own size can follow the GPU's speed (`core/DynamicResolution`, opt-in
in the manifest's `dynamicResolution`): the median frame of each 1.2 s window
against a target, the scene target resized when the scale changes. Two further
opt-ins (E50) are off unless a game sets them. `lowTierFps` gives the controller
two tiers: the upper one is the controller as before with its floor raised to a
quality floor (`qualityTargetHeight` lines of picture), and where the target
cannot be held there, the lower one keeps `lowTierFps` (30) at the largest size
that holds it, probing back up when the frames say the upper tier would hold (seen
directly, or predicted from the time the CPU waited for the GPU, which the
profiler's `FrameWait` zone gives). A failed probe holds the next off for a minute,
doubling, and two end the probing of that scene. `RenderScaleControl::NoteScene`
names the game's scene by a key: each scene keeps its own tier, size and holds for
the session (`DynamicResolution::EnterScene`), and the frames after a scene's entry
or a resume (30 frames and a second at least) are not measured. A game that sets
neither gets the controller frame for frame as it was.

A player's pick (`RenderScaleControl`) reaches the controller as a configuration,
`DynamicResolution::ForRequest`: Automatic is the game's own, Fixed a size held
(`Pinned`: no floor to fall to, no rise), and Capped (E50) the game's own under a
ceiling (`Capped`: it starts at the ceiling and never goes above it, with every
floor and the fall kept and no lower tier; a ceiling under 1.25 x the pixel floor,
with an emergency floor under it, is that floor too, since a step that small down
to the pixel floor can be taken back on a paced loop and leave the emergency floor
out of reach). A pin chosen to buy frames was held at
its size on a GPU too slow for it, slower than the controller it replaced; a
ceiling only takes the larger sizes away. The engine builds a new controller for
a ceiling, as for Automatic, and works the ceiling out again when the window's
height changes. `RequestIsApplied` decides whether a pick changes anything at all,
since a new configuration forgets what the controller learned.

**What the scene's numbers mean: `RenderSettings::encoding`.** Everything above
is `LinearHdr`, the default. A scene can say otherwise, and it is a scene
setting (serialised as a word, omitted at the default) because it decides how
every texture is uploaded, not how one surface is shaded:

| Encoding | Colour textures | Bloom | Composite |
|---|---|---|---|
| `LinearHdr` (default) | sRGB, decoded on read | bright, blur, blur, add | Reinhard, then encode |
| `LinearNoToneMap` | sRGB, decoded on read | bright, blur, blur, add | clamp, then encode |
| `DisplayEncoded` | UNORM: the byte in the file | not recorded | clamp only |

`DisplayEncoded` is for 2D art authored against an 8-bit framebuffer, where a tint,
a fade and an additive glow were all arithmetic on encoded bytes. The Magic Portals
remaster measured why no tint chosen before the linear chain can stand in for it:
its fit of the original's pixels gives a block error of 13.59 of 255 blending in
linear light against 0.28 on encoded values (remaster, step 43).
- `RenderSystem::SyncResources` asks for albedo with `srgb` =
  `RenderSettings::decodesColourTextures()`, for entities and for mesh sections
  alike. The answer is mixed into `ResourceSignature` and compared beside a mesh's
  `sectionTextureGeneration`, because switching the mode changes no path and moves
  no generation. `TextureRegistry` keys the two uploads apart. Normal and ORM maps
  are data in every mode.
- `BloomPass::RunsBloomChain` skips the bright and two blur passes, and
  `CompositeValue` sends intensity 0. **The composite then binds a second set that
  names the scene image twice.** The bright image is only ever samplable because
  the bright pass left it `eShaderReadOnlyOptimal`, so on the first frame after the
  target is built it has no layout at all. Measured with the ordinary set bound: 10
  validation errors, `VUID-vkCmdDraw-None-09600`, "current layout is
  VK_IMAGE_LAYOUT_UNDEFINED".
- The composite itself always runs. It writes the image `--screenshot` reads and
  the screen overlay loads, and the overlay pass is untouched by the mode.
- The clear is `RenderSettings::SceneClearColor`. The sky's 0.00023 is a radiance,
  so a `DisplayEncoded` scene is cleared to `backgroundColor` as it stands, sky or
  not. The inspector's colour picker stops converting it for the same reason.
- `RenderSettings::quantize = Rgb565` rounds each channel to 5, 6 and 5 bits after
  the encoding, and writes the level's 8-bit reading, `round(level * 255 / (2^bits - 1))`,
  as `k / 255`. Writing `level / (2^bits - 1)` and letting the driver round it stored
  20/31 (164.516) as 164. The screen overlay, drawn after, is not quantised.

**Not converted by the mode:** `grid.frag`'s pre-linearised colours, the procedural
sky pass, the PBR path's lights and fog, all of which assume radiance, and ImGui. A
`DisplayEncoded` scene is expected to draw unlit, over a `Color` background.

**Which passes a frame records is `PlanFor`** (`renderer/PostPlan.hpp`), a function of
the settings that a suite holds without a device: the composite alone for a
`DisplayEncoded` scene and for a bloom intensity of exactly zero, else the bright
pass, the blur across, the blur down and the composite with their bloom.
`BloomPass::Record` walks it over a table made with the target, one row a pass (its
render pass, framebuffer, extent, fragment shader, the images it samples and the
bytes it is pushed), from which the descriptor pool, the sets, the pipeline layouts
and the pipelines are all made. A pass that is added is a row there and a name in the
plan, and a pass that needs more than the 16 bytes pushes them from its own row.

**The finishing composite** (card S21 B1) is one of those: two rows, with and without
bloom, running `bloom_composite_fx.frag` with 96 bytes pushed. `NeedsFinishing`
(`renderer/PostPlan.hpp`) picks it only when the settings ask for something the plain
composite cannot draw: a tone-map operator other than Reinhard (in `LinearHdr`), the
exact sRGB transfer (in either linear encoding), chromatic aberration, a vignette, film
grain, dithering (never with `Rgb565`), a grade that is not the identity, or a player's
colour-vision mode. A scene at the defaults runs the plain
shader, which was not edited, so its picture cannot move. The order is aberration (red
and blue sampled either side of the pixel, for scene and bloom alike), bloom, exposure,
operator, transfer, grade, colour-vision filter, vignette, grain, a 4x4 Bayer step of one
8-bit level, quantise.
The grade (HK6 stage A, `RenderSettings::Grade`) is per channel
`pow(max(gain * (c + lift * (1 - c)), 0), 1 / gamma)` and then a saturation about Rec. 709
luma, on the encoded value, so it is the same arithmetic in every encoding and grades a
`DisplayEncoded` scene's numbers as the screen shows them. It is pushed as three `vec4`
(`BloomPass::GradeValue`), and the shader skips it at the identity. No lookup table. The
colour-vision filter (HU10) is the player's, not the scene's: the mode travels in the spare
lane of the grade's gamma, the three matrices are shader constants held to
`Accessibility::ColourFilterMatrix` by `test_screenoverlay`. A render texture's composited
picture is filtered too: a HUD image or a screen-overlay quad shows it after the view has
been composited, so nothing would filter it later. A surface wearing the texture samples
its scene image and is filtered once, with the view around it.
The operators are Narkowicz's ACES fit, Khronos PBR Neutral and AgX, copied from the
sources in `third_party/tonemapping`. The grain is an unsigned integer hash of the pixel
and a seed, so the CPU twin (`renderer/CompositeMath.hpp`, `CompositeFx`) makes the same
bits; the seed is `SurfaceClock::real` in sixtieths, so a fixed-step capture draws the
same grain every run and it holds still where the clock does: in the editor's Edit and
Pause, and not under a game's own pause (`TimeControl`), since the clock's real seconds
are the frame's. A render texture is
composited without the vignette, the grain and the aberration
(`BloomPass::ForRenderTexture`): those belong to the screen it is shown on.

**FXAA** (card S21 B2, `RenderSettings::fxaa`) is one more row, `fxaa.frag`, and only on a
single-sampled target: `VulkanOffscreen` tells the pass how many samples it has, and only
then is the second full-resolution image made. When it runs, the composite (plain or
finishing) writes that image and FXAA writes the output image, so ImGui's texture,
`--screenshot` and the screen overlay see nothing new, the key can change between two frames,
and the HUD is not smeared. It is the published FXAA (contrast test, edge direction, a walk to
both ends of the edge, a blend for a pixel that stands alone), a pixel with no edge around it
copied texel for texel, and it does the `Rgb565` quantise in the composite's place. On a
multisampled target the key is ignored with one log line. The sample count is fixed when the
app starts (`GameManifest::sceneSamples`, four by default), so a game must ask for one sample
to draw it. A render texture is never anti-aliased by FXAA and its target makes no second
image: a surface wearing it is anti-aliased with the view around it, a HUD image or a
screen-overlay quad of it is not.

**Transparency, and where its alpha stops mattering.** A material marked
transparent is diverted out of the opaque walk and drawn afterwards, sorted back
to front, through a pipeline with blending on and depth writes off. Particles
ride the same pipeline — their emitters default to an end alpha of zero, so
every one of them is authored to fade, and while they were on the opaque
pipeline that alpha was computed, pushed and discarded by the blend state.

The sky is drawn BETWEEN the opaque and transparent passes for the same reason.
A blended surface writes no depth, so a pane with nothing but sky behind it
leaves the depth buffer at the clear value, and a sky drawn after the whole
scene at z = 1.0 with a lessOrEqual compare passes that test and paints over it.
Transparency worked indoors and vanished against the horizon.

**Three blend equations.** `MaterialComponent::blend` is `Alpha`, `Additive` or
`Premultiplied`, meaningful only on a transparent material, and the renderer
builds one blended pipeline per `BlendEquation`: Mix (`SrcAlpha,
OneMinusSrcAlpha`), Add (`SrcAlpha, One`, destination alpha kept) and
Premultiplied (`One, OneMinusSrcAlpha` for colour and alpha). The sorted blended
list is recorded as `BlendRun`s cut wherever the equation changes and nowhere
else, so a premultiplied sprite between two panes stays between them. A
premultiplied material sets `kPremultiplied`, and every exit of `shader.frag`
multiplies its colour by its alpha under it. For a draw that adds nothing after
its base that is the arithmetic of Mix; it exists for one that will, where a light
must be added at full weight over a partly transparent texel, which one
straight-alpha draw cannot do.

**Ground bias (decals that follow the ground).** A blended surface that lies ON another one (a ring under a character, a scorch mark on a slope) has the same depth as what it lies on, and the depth test decides
which pixel wins by rounding. `MaterialComponent::groundBias` (false by default, scene key `GroundBias` written only when true, meaningful only on a transparent material) draws it with a variant of its blend's
pipeline that carries a depth bias TOWARD the camera: the depth range is standard (smaller is nearer) and the scene pipelines compare lessOrEqual, so the constant and the slope factor are negative (-4 and -1,
`renderer/ScenePipelines.cpp`). It changes nothing else: the draw order is still `sortLayer`'s and the depth test still hides it behind anything really nearer. The three variants are built by the renderer on the
first draw that asks for one (`BiasedPipelines`; a game that never sets the flag builds none) and handed to the scene pass as one `ScenePipelines` view; a biased draw cuts a `BlendRun` like a change of
equation does, because a run is one pipeline bind. The recipe for a decal that is a mesh: make it follow the ground, turn Transparent on, give it a `sortLayer` below zero (so it composites before every other
blended surface) and turn Ground Bias on. `test_gpupass` holds it by a calibrated depth gap rather than by a picture of z-fighting; what the pair -4 and -1 does on a real GPU is the owner's to record. There is
no projected decal yet (stage B of HK10, after S21).

**A game's own surface shaders (HK9).** `MaterialComponent::surfaceShaderPath` names a compiled fragment shader (`.spv`) that draws that material's surface instead of the engine's, with the stock vertex
shader. The contract it is written against is `assets/shaders/surface_interface.glsl` (the six varyings and the record index, the scene block, the five material maps, the material's three `vec4`
`surfaceParams` in place of the record's `albedoColor`, `material` and `emissive`, the two clocks and the stock fog, which is `assets/shaders/fog.glsl` in both), and `renderer/SurfaceContract.hpp` holds its numbers; `test_materials` holds the include to
`shader.frag`. A shader owns every `discard` it makes; shadows are drawn from the component's own cutout and never by it. `SurfaceShaders` builds one pipeline per (path, opaque or blend equation, biased) when
`RenderSystem::SyncResources` first meets it (so no first draw waits), and `ScenePipelines` binds it: an opaque batch and a blended run are cut where the shader changes, never regrouped, and a draw that names
none is bound and recorded exactly as before. A path that cannot be built is logged once, drawn with the stock shader and counted (`Surface shader fallbacks` in `[Counts]`, only when a frame had one). It is not
offered under the compact scene set. The engine checks the SPIR-V header, that every instruction fits, that every function is closed and every called one is there, and that a fragment `main` exists: a partly
written file is refused before the driver sees it, because a driver need not refuse one (lavapipe dies on it). It does not validate the module: a complete file with a broken instruction is the driver's to
refuse (lavapipe does, with an error the engine reports; other drivers are unverified), and a shader that breaks the contract (another binding, a varying the vertex stage does not write) is undefined
behaviour that only the validation layers report.

**Cutout, which is the half most world content wants.** A leaf card, a
chain-link fence, a grate is mostly holes with hard edges - not a pane of glass.
`MaterialComponent::alphaCutoff` discards any fragment whose alpha falls below
it, before anything is shaded, and a surface using it stays OPAQUE: it writes
depth, it needs no sorting, and it costs one compare.

Without it those surfaces had to be marked `transparent` and pushed through the
blended pass, where they sort against THEMSELVES - one leaf card in front of
another composites in whichever order the distance sort happened to pick, and
the result flickers as the camera moves. That is not a quality difference; it is
the wrong mechanism.

Zero is the off switch rather than a separate flag or a shader variant, the same
way a fog density of zero is how fog is turned off: the disabled path is then
the same arithmetic rather than a branch that can disagree with it. The test is
against the same alpha the blend pass would have used - texture times factor -
so a material reads the same whichever route it takes. glTF `alphaMode: MASK`
imports straight onto it, with the spec's 0.5 default when the file omits a
cutoff.

**Per SURFACE, and it was not.** The cutoff used to be the entity's in both
passes, and the entity's material is copied from the model's *first* surface on
import. So a leaf card packed as the fourth surface of a model whose first is
opaque was cut at zero — which is not cut at all — and drew as a solid
rectangle, in the camera and in all eighteen depth passes. There was no
authoring mistake to find: the file said `MASK`, the engine read it, and dropped
it one surface later. The mirror case was worse: a model whose *first* surface
was the cut-out one cut every other surface against that surface's albedo at its
own UVs, so a chassis grew leaf-shaped holes, cached by the shadow cache so it
looked stable and deliberate.

A surface's cutoff now wins when it names one, and the entity's stands
otherwise — a widening rather than a replacement, so the inspector's Alpha
Cutoff slider still reaches a surface that says nothing about alpha. In the
depth pass a caster became a *run of indices* rather than always a whole mesh,
so a cut-out surface is cut against its own texture. A mesh whose surfaces all
cut at zero is still one caster covering every index, which is the common case
and every one of HUSK's 166 materials — nothing that did one draw now does
eight. `firstIndex` had to join the pass signature: two surfaces of one mesh can
have the same index count, so without it the cache cannot tell one from the
other.

**Where that alpha reaches the light.** A depth pass records one bit per texel -
blocked or not blocked - so the two halves of transparency get the only two
answers that bit has.

A surface with a **cutoff** occludes where its albedo is opaque enough, tested
against the same `texture alpha x factor < cutoff` the scene pass makes. A
**blended** surface that named no cutoff does not cast at all: `transparent`
means exactly one thing in this renderer, the pipeline that turns depth writes
off, and a surface declining to occlude in the camera's depth buffer has no
business occluding in the light's. It cannot cast a partial shadow, so the
choice was between nothing and the solid black rectangle it used to cast, and
the rectangle is the one that is definitely wrong. Setting both is documented as
meaning "blend what survives the cut", so the cut is read first and what
survives it is what casts.

Three things about how it is done, each of which was the alternative's problem:

- **A second pipeline, not one compare in `shadow.frag`.** Elsewhere in this
  engine a cutoff of zero is the off switch precisely so the disabled path is
  the same arithmetic; here it cannot be. `discard` costs a pipeline its early
  depth rejection on every draw, a fragment stage that samples set 1 makes that
  set mandatory for every draw, and eighteen depth passes a frame is where a
  crate would pay for a leaf. `GatherShadowCasters` returns its list
  **partitioned** - solid casters first - so a pass switches pipeline once, and
  in a scene with no cut-out surface never switches at all.
- **The cut-out pipeline culls neither face.** Front-face culling pushes acne
  onto faces the camera cannot see, which is a good trade for a closed solid and
  a wrong one for a card: the cube's `-Y` face carries the `+Y` face's texture
  coordinates flipped in v, so culling the face the light strikes leaves the far
  one casting and the shape cast is the *mirror* of the shape drawn - worse than
  the rectangle, because it looks like it works. Measured, not assumed: the same
  card casts 1753 near-half against 1358 far-half pixels with `eNone` and 740
  against 1298 with `eFront`. The bias constants are unchanged and `eNone` is
  scoped to this pipeline, so no solid caster's acne moves - but a cut-out
  caster's does, because the map now records its near face rather than its far
  one and only the bias and the normal offset stand between that and
  self-shadowing. Measured too, on the case that would show it: a 1.5-unit cube
  at a cutoff low enough to discard nothing, so the cull mode is the only
  variable, differs from the same cube drawn solid in 31 pixels of 293695, none
  of them on its lit faces. That is the scale it has been checked at.
- **The material set is resolved in the gather, not the pass.**
  `AcquireMaterialSet` allocates, updates and can throw; the depth pass runs
  eighteen times a frame with a render pass open. Once per frame outside every
  pass, it is an ordinary call. A null set - the pool exhausted, already logged -
  leaves the cutoff at zero and degrades to the old solid rectangle, which makes
  "a positive cutoff has a set" true by construction.

`ShadowPassSignature` mixes the cutoff, the alpha factor and the descriptor set
**handle**, all inside the frustum cull. The handle rather than the texture id
for the reason the vertex buffer handle is already there: a reload swaps the
image under a stable id. Miss any of them and the cache serves a silhouette the
material no longer has, which looks entirely plausible. Since dropped sets go
back to the pool, a handle can be reused for another material, so the seed every
pass signature starts from also mixes `TextureRegistry::Generation()`. Every
call that drops a set bumps it, so a reused handle always arrives at a later
generation than any signature that saw it. That costs one re-record of every
pass per texture reload.

All three depth call sites take the same pair of pipelines - four cascades, six
cube faces per point-light slot, one per spot slot - and each was checked by
toggling that light's shadow and looking at what changed, because clean
validation only certifies the passes that actually ran.

One place the alpha still does not reach is **particles**. A particle is not an
entity - it is a POD inside its emitter's component vector, with no transform and
no bounds - so it never enters the gather and casts nothing, before this change
or after it. Nor do particles interleave with transparent meshes: they are sorted
among themselves and drawn after, because a particle is a different mesh with a
different material set and merging the two lists would cost a rebind per draw at
the point in the frame with the most draws in it. A particle behind a pane
composites in the wrong order.

**What a particle looks like (HK14).** An emitter with no `texturePath` draws the small rainbow cube. With one, a particle is the unit `Quad` turned to
face the camera (`RenderSystem::BillboardModel`, the right and up read from the frustum, so no shader changes), with the picture in the albedo slot
of the material set, clamped, and the other four neutral. `atlasColumns` x `atlasRows` cut the picture into cells; `GatherParticleUvTransforms`
appends one block of UV-table slots per grid after the materials' (`kMaxUvTransforms`, 4,096 entries; what does not fit draws the whole picture and is
in the table's full warning), and `frameOverLife` steps a particle through them by its age alone, so no random draw moves. `blend` and `unlit` choose
the run's pipeline and push flags (a premultiplied run sets `kPremultiplied`). The particles stay ONE sorted list: `PlanParticleRuns` cuts it where
the texture, mesh, blend or unlit switch changes and never regroups, so emitters of different looks interleave by depth; at the default the plan is
the one draw it was. Soft edges against the scene depth (HK14 step 6) are not built: the depth prepass and the scene set's binding 14 are (HK6), and no particle shader reads them before a shader batch.

The per-entity override, `RenderableComponent::castsShadow`, is authored beside
`isVisible` in the inspector's Renderable section. Both were serialized and read
from the day they existed and neither had a control, because every "Casts Shadow"
checkbox in the editor belongs to a LIGHT - so the override was reachable only by
editing a scene file by hand. That matters once a material decides what it casts:
a blended surface opts back in with a cutoff, and a solid one had no way to opt
out at all.

**Images carried inside a model.** A `.glb` keeps its textures as bytes in the
binary chunk rather than as files beside it, and every texture in this engine is
a path: the registry opens files, hot reload watches files, and
`MaterialComponent` serialises a path.

That mismatch was worse than it looked. tinygltf is built with
`TINYGLTF_NO_STB_IMAGE`, because it ships its own stb copy and `TextureRegistry`
already defines `STB_IMAGE_IMPLEMENTATION` - and tinygltf treats a missing image
decoder as a hard parse error the moment a file *carries* an image rather than
naming one. So a `.glb` with a texture in it did not arrive untextured. It did
not arrive at all: no meshes, no skins, no animations, refused over an image the
importer never wanted decoded.

Both halves are fixed by the same observation. The importer registers a no-op
image loader that reports success, which is honest - it genuinely does not want
the pixels - and `ParseImage` leaves `image.bufferView` intact regardless. The
encoded bytes are then copied out of the buffer view verbatim into `cache/gltf/`
and the resulting path is handed on like any other. Verbatim rather than decoded
and re-encoded: they are already a PNG or a JPEG, and stb_image is going to
decode them again on the way to the GPU, so a re-encode would spend time
producing a worse copy of a file that already exists.

Into `cache/` because it is where per-machine build artefacts already live and
is already ignored by git. Extraction is skipped when the cached file is at
least as new as the model, so re-exporting the `.glb` still reaches the texture.

Base64 `data:` URIs are the remaining case and are reported rather than
imported - the branch they used to fall into joined them onto the model's
directory, producing a "texture path" several kilobytes long that could only
ever fail to open.

### 5b. 2D draw order, texture import settings and the world nine-slice (S15)

Four small things that make a 2D scene authorable without a script writing `sortKey` every frame and without a text editor on a `.meta`.

**Draw order: a sorting layer, then the old keys, then a y rank.** `RenderableComponent` has `sortLayer` (an `int32_t`, default 0), `ySort` (default off) and `ySortOffset` (world units, default 0). The two lists
the gather builds carry them as the LAST fields of `OpaqueDraw` and `TransparentDraw`, `sortLayer` and `yRank`, so the positional `{...}` of the gather and of a test that predates them still means what it meant.
`RenderSystem::YRankFor(ySort, worldY, offset)` is `ySort ? worldY + offset : kNoYRank`, with `kNoYRank` `+infinity`; the gather calls it with `world.matrix[3].y`, the entity's WORLD origin, so a parented
sprite ranks by where it is and no system writes a key. The gather is a function of its own, `RenderSystem::GatherDraws(registry, meshes, frustum, viewPosition, stats, opaque, transparent)`, which `Render` calls and which sorts both lists before it returns; `test_device` runs it with no frame drawn, on both creation orders of a scene (EnTT lists the newest first), so that what each record is handed (its layer and its rank) and the order each list comes out in are held by a suite, where the first version of this step had them in `Render` and held only the comparators. The orders, in the order they are compared:

| Pass | Key 1 | Key 2 | Key 3 | Key 4 | Key 5 |
|---|---|---|---|---|---|
| Blended (`SortTransparentDraws`, a total order) | `sortLayer` ascending | `viewDepth` descending, NaN last | `sortKey` ascending | `yRank` descending, NaN last | gather order |
| Opaque (`SortOpaqueDraws`, stable) | `sortLayer` ascending | `sortKey` ascending | `yRank` descending, NaN last | gather order (stability) | none |

"Descending" puts the highest rank first, so a draw LOWER in the world (a smaller y) is drawn LATER, which is to say on top: a character walking down the screen passes in front of the tree it was behind. A draw that
did not ask for a y-sort has rank `+infinity` and so is the farthest of those that tie on everything before it. **A layer overrules depth in the blended pass** (Unity's and Godot's rule): a blended draw writes no depth,
so its order is the picture, and a HUD strip or a foreground fringe sits over a sprite that is nearer the camera. **The limit in the opaque pass**, which the inspector's tooltip also says: an opaque draw writes depth,
so for two opaque surfaces that overlap the depth buffer decides what is in front, and a layer or a rank only reorders the draw calls (overdraw, and which of two coplanar surfaces wins a tie); an opaque cut-out in front
still hides a blended sprite whatever its layer. The opaque sort's early-out (the list is left untouched, so a scene that sets no key is recorded in gather order, never in whatever `std::sort` felt like) now needs
every draw to have layer 0, key 0 and rank `kNoYRank`; a NaN rank counts as an opinion. With every layer 0 and no y-sort both comparators reduce to what they were, which `test_draworder` holds with the longhand
reference orders and the fixtures diff holds in pictures. Not built: Unity's sorting group (a part of an actor, a hat or a held item, ranks as its own sprite: give it the actor's `sortKey` and a `ySortOffset` that puts
its rank at the actor's), a named layer table, and billboards (step 6 of the card).

**A sprite sheet is one batch; separate pictures are not** (`test_renderplan`, device free). A sprite is a quad mesh whose picture is the material's uv window, so the cell a sprite shows is not part of what a
batch closes on (mesh, index range, material set), and the picture it is cut from is. `PlanPass` over draws whose material key is what `TextureRegistry::AcquireMaterialSet` would hand back (the `MaterialSets`
pieces and a twelve-line model of its cache in the test): a sheet of 64 cells is **1 draw call, 1 mesh bind, 1 material bind, 64 instances and 1 descriptor set**; 64 separate PNGs are **64 calls, 1 mesh bind, 64
material binds and 64 sets**; two sheets drawn alternately close a batch on every draw (64 calls) and grouped are 2; any permutation of one sheet's sprites is 1 call; the `clampToEdge` flag is a set of its own
(`a`, `a` clamped, `a` is 3 calls); and with the pool at its cap of 1,024 sets the 1,064 pictures of a scene get 1,023 sets of their own plus 41 on the fallback white set, 1,024 calls for 1,064 sprites, 41
refusals. What this does not say: what the descriptor sets cost on a device (a laptop's number), and nothing is changed by it: no atlas asset or packer is built, and these numbers are what a later item decides
that on. **What a layer costs a batch:** a layer groups by itself, and two sheets alternating across layers pay the interleaved number, so author a sheet's sprites in as few layers as the picture allows.

**Import settings are written, not only read.** `AssetDatabase::SetTextureSettings(path, settings)` rewrites the four keys (`Filter`, `Wrap`, `Mipmaps`, `FixAlphaBorder`) in the `.meta` beside a texture
through the same private `ReadMeta`/`WriteMeta` pair `Import` uses, so the `Guid` and the `Hash` are kept and the file is replaced atomically (`AtomicFile`: a temporary beside it, then a rename). It never mints
a `.meta` (that is `Import`'s, because `Import` adopts a renamed texture's orphan by content), refuses a path that is not a texture or a file that is not there, and writes nothing, not even a file time, when the
settings are already the ones asked. `ReadTextureSettings` says whether there was an identity to edit; `PixelArtPreset()` is nearest, clamp, one mip level, no border fix. The editor's `TextureImportPanel`
(Window menu, or a click on a texture tile in the Content Browser, which reports the click and the editor opens the panel, as it does for an input map) edits a working copy, and Apply writes it and hands the
path to the app's asset-reload function (the watcher's callback, which `SupersonicApp` now gives the editor), because the `.meta` is not watched and the texture's own bytes did not change: the texture registry
forgets the path and the next draw reads it, and its `.meta`, again. `UploadRGBA`'s signature, the registry's cache key and the defaults of a texture with no `.meta` are untouched.
`TextureRegistry::PixelSize(id, width, height)` answers the size a texture was uploaded or replaced at (false for an id out of range or a texture the registry has forgotten).

**The world nine-slice** follows `TilemapSystem`'s shape: `NineSliceComponent` (`size` in world units, `border` as four numbers in texture pixels, `pixelsPerUnit` default 16, `pivot`) is authored data; a pure
`NineSliceSystem::Bake` turns it and the texture's pixel size into ONE mesh of up to nine quads; a content hash (over every input of the bake) decides whether the mesh is rebuilt; a key by entity index
(`nineslice:<index>`) names the mesh in the registry, so a resize REPLACES the mesh behind one id; and `Sync` is a template over the thing that owns the buffers, so `test_sprite` hands it a fake mesh registry
and a fake texture registry (neither can be built without a device). The picture is the entity's `MaterialComponent` albedo; the entity needs a `RenderableComponent` and no `MeshComponent`.
`RenderSystem::SyncResources` calls `NineSliceSystem::Sync` after its resolve loop, which leaves a nine-slice entity's mesh alone (it would otherwise hand it the built-in cube), because `Sync` reads the albedo id
that loop resolves; run before it, a slice's first frame would bake against the white texture's 1x1. The patches come from `UICanvas::SliceNine` (the HUD's own, in y-down space, so the two nine-slices cut
the same way) flipped into the mesh's y-up space about the pivot; a patch that shares an edge with its neighbour shares it exactly (the seams are computed once per line, not per patch). `tiled` (the component's, and `UIImageComponent::Border::tiled` for a HUD image or a
button skin; off by default) goes through `UICanvas::TileNine` instead: the edges and the middle are repeated at the size they have in the picture, from the top left, the last tile cut, with no border the
whole picture; more than 4096 quads is drawn stretched (`tileCapped`). A box too small for
its own corners, or a border wider than the texture, is ONE stretched quad with `stretched` set (the inspector warns), a texture whose size is not known yet or an all-zero border is a plain quad, and a size that
is not finite and positive draws nothing, and so does a box whose finite numbers overflow a float between them (a pivot of 3e38); no NaN or infinity reaches a vertex, a tangent or a bound. **Size is the box and scale is not**: the entity's scale multiplies the whole mesh, corners included, so the scale gizmo
(`InspectorPanel::RenderGizmo`) writes `size` for an entity that has the component (`NineSliceSystem::SizeAfterScale`: per axis the ratio of the absolute lengths of the world axes before and after, a zero or
non-finite scale keeping the size) and puts the local scale back exactly. ImGuizmo reports a scale cumulative since the mouse went down, so the ratio is applied to the size the box had when the drag began
(`NineSliceSystem::ScaleDrag`, one per inspector, ended on every frame the tool is not in use) and not to the size of the last frame, which compounds; the drag is one undo step, since the history commits a
snapshot once the drag settles. A `Replace` bumps the mesh registry's generation, which makes every entity re-resolve next frame and the shadow cache rebuild: paid only
on the frames a slice changes, which is every frame for one a tween resizes (not measured). None of it is in the state hash or a recording.

### 5c. The 2D camera rig (S16)

`CameraFollowComponent` (`core/CameraFollow.hpp`) sits on a camera entity beside its `CameraComponent` and is the only thing in the engine that moves that camera on a tick. A scene with none draws, saves, hashes and
replays exactly as it did before it existed: every term below is in the state hash only for an entity that HAS the component, and the four replay pins, the corpus traces and the golden tables did not move.

**On the tick.** `CameraFollowSystem::Update` is a statement of the `commands` step's block (section 8f; it is not a twenty-first step, because a step added is a change to the table `tools/verify-tick-steps.sh` holds),
after `ScriptEngine::ApplyPendingCommands` and `AudioLedger::Tick`, behind the same gate (`tickPlan.runScripts`: a held tick passes no world time, so it moves no camera) and before `events-end` and
`InterpolationSystem::EndTick`, so the drawn camera is smooth at any frame rate. A script that moved or destroyed the target this tick, or that asked the camera for a shake, a zoom or a cut, is read as it now is.
Each step: the target's world position composed from the local transforms (the cached world matrices are not current inside a tick; a chain over 64 deep or a cycle holds the camera); the dead zone (a box about the camera
inside which the target moves without the camera following; a look-ahead is applied AFTER it); the look-ahead (from the target's measured velocity, or the sign of its `scale.x`, smoothed by its own half-life and capped
by `lookAheadDistance`); the smoothing (`Instant`, `Lag`, an exponential, or `Damped`, the exact critically damped spring, so a long tick and two short ones agree); the zoom (an orthographic height heading for `zoomTarget` inside
`minOrthoHeight` and `maxOrthoHeight`); then the bounds, which clamp the VIEW (a rectangle smaller than the view on an axis centres it) from the NEW zoom and the aspect of `ViewportInfo`, which a recording keeps
and a replay restores, never `CameraComponent::aspect` (the UI rewrites that after the ticks). The first tick, a `Cut` and the first tick after a target is acquired put the camera exactly on its goal, and **are drawn there at every alpha**: they clear the interpolation record's `captured` flag, so the
next `BeginTick` captures the new spot as both ends of the tick and the frames between this tick and the next show the camera where it now is, not sliding across the jump from where it was (before the review pass of
S16 they swept the whole distance, and the zoom with it); a rig with no target leaves the camera
alone; a target that cannot be resolved holds it. `SetTarget` to a DIFFERENT entity also forgets the target's last place (`hasLastTarget`), so the first tick after it measures no velocity across the two entities'
distance (a look-ahead kick of a whole screen's worth, which the half-life then took seconds to decay); naming the same target again keeps it.
**The ticks before the first viewport.** `ViewportInfo` is published by a frame AFTER its ticks (as in the app, and recorded per tick in a replay), so a live run's first frame can run no tick, one, two or more
BEFORE a viewport exists, whichever the frame rate gives: with a window the bounds are not applied on them (the aspect is unknown), and the first viewport tick applies them from the position the unbounded ticks left.
Held by `test_camera2d`: a frame of 1/30 s runs two such ticks, 1/60 s one, 1/120 s and 1/144 s none; the position those ticks leave is gone at the first viewport tick when the bounds press (a wall target) and
decays, not at a fixed tick, when they do not (the smoothing is still heading for the goal), so a game whose first frame matters keeps its target inside the bounds or cuts after the first frame. A replay is not
affected (it supplies a viewport for every tick it recorded), and that order is not changed: every recording and corpus trace is made on it. The result is written to `CameraComponent::position` (xy) and `orthoHeight`; a ROOT camera's `TransformComponent` is mirrored from it (a camera under a parent is not: its
transform is the parent's to move), and an `InterpolatedCameraComponent` is added if the entity has none. Trauma decays by `traumaDecay` a second of tick time. All of it is `+ - * /`, comparisons, `sqrt` and `DetMath`, with
`-ffp-contract=off`; each pure function is public and held by hand numbers in `test_camera2d`.

**What is state and what is not.** The runtime half (position, velocity, look-ahead, the target's last position, zoom, zoom velocity, trauma and the started flags) is folded into `StateHash` under its own domain
(`kCameraRigDomain`) per entity that has the component, in registry order; the authored half is in the scene and in the hash only through what it does. The shake OFFSET, the pixel snap, the integer fit and the parallax
are presentation: made where `SupersonicApp` picks the render camera (`CameraPresentation::Make`: fit, then shake along the camera's own right and up, then snap to the SCALED render target's pixel grid), from the tick's trauma
and the clock's tick and alpha, so they are smooth between ticks and the same bits for the same tick and alpha; they are in no hash and no recording. **A fit and the bounds**: the bounds clamp the view the rig's
own zoom gives, a state the hash holds, and a fit (`Fit::Integer`, `Fit::Contain`) draws at the height the SCALED render target's pixel grid gives, which the tick cannot read (the target is not restored by a replay,
and `ViewportInfo` is only approximately it: dynamic resolution disagrees); so a fitted view can be taller than the one the bounds were clamped for and show a strip past a wall (11.25 against 10 at Fit::Integer on a
1080 target). That is a limit and not a defect to close in the tick: making the hashed clamp depend on the render target would make a recording depend on the machine that plays it. A game that fits a rig with bounds
widens the bounds by half the difference between the fitted view and the rig's own (per side, on each axis the fit can enlarge), or keeps the fit off for that rig (the demo has none). `CameraPresentation::PickingCamera` is what a pointer ray goes through: the same
camera without the shake, unless the rig's `shakeAffectsPicking` is set (the fit and the snap are in it, because they are what the picture is). A `ParallaxComponent` shifts its entity and everything under it by
`(camera - anchor) * (1 - factor)` on the world matrices for one `DrawFrame` and puts them back bit for bit after it (`ApplyParallax` and `RestoreParallax`), in Play only, so nothing a tick or the editor reads is ever moved. The physics debug view is emitted between the two (it draws where the frame shows each body), so a collider under a parallax layer is outlined where the layer is drawn. **A shift that does not fit a float** (a factor of
1e30 times a camera 1e9 away) shifts nothing (`ParallaxShift` answers zero for an axis whose product overflows, `ApplyParallax` skips an entity whose shifted position would not be finite), where it used to put an infinity
in the world matrix of everything under the layer for that frame; the restore is the saved bits as before. **What a pointer and a handle see**: in Play the transform gizmo, the collider tool and the rig's overlay go
through `PickingCamera` with a click (the fit and the snap, so a handle sits on the object as the picture draws it) and not through the simulation camera as it is; an object of a parallax layer is drawn shifted and
is picked and handled where it IS (nothing a tick or the editor reads is shifted), so its handles do not sit on its picture while the camera is away from the anchor. **Two limits the Wave 3 integration review found, documented and not closed:** a layer's shift moves world MATRICES only, and a particle is drawn from its own world-space position, so the live particles of an emitter under a parallax layer are not shifted with it (the emitter's origin is; the particles it already made stay where the world put them); and the shake's noise runs on `(tick - 1 + alpha) * fixedDelta`, which stands still while no tick runs (a pause, a hit-stop) but NOT under S7's world hold, where a held tick still counts, so the noise keeps moving while the trauma, which only the rig's step decays, stands still.

**Authoring.** `CameraRigCodec` writes and reads the keys `CameraFollow` and `Parallax` (the authored half only: Stop, a load, an undo and a duplicate start the rig from nothing, and a change in the runtime half is never an undo step);
a scene is not trusted, and a value outside what its field means reads as that field's default, one field and one axis at a time; **the writer writes what the reader would make of a value** (a
refused one, a negative frequency or a zero pixel density or a NaN axis, is written as its default and not as itself), so a save and a load of a rig through a scene agree and a second save writes the first's bytes. The target is an `EntityRef` (the stable id of `EntityIds`), so a save keeps it; in a prefab or a duplicate it follows the copy
when it names an entity inside the copied subtree, and stays as written when it names one outside (10i). The Inspector has Camera Follow and Parallax sections and Add Component entries; with a rig camera selected the viewport draws its
dead zone (about the camera less its look-ahead, which is where the system keeps it: `CameraRigOverlay::DeadZoneCentre`; the look-ahead is applied after the dead zone, so the camera sits that far from the box's middle),
the bounds, what the view covers now and a cross at the target (`CameraRigOverlay`, `CameraRigGizmo`). **Scripts** reach the rig through `ctx->camera` (ABI 14.14, section 6): `shake`, `setTarget`, `setZoom` and `cut`,
all TICK scope, applied at once to the rig's state, which the hash holds. **Shakes fold in the order the scripts ran**: the trauma is `min(1, trauma + amount)` at each call, and a float sum clamped between its terms is
not associative (0.248... plus 0.2 plus 0.3 and 0.248... plus 0.3 plus 0.2 differ in the last bit), so two scripts that shake in the same tick leave the bits of the order the script pass ran them in, which is fixed by
the entity order and a script's place in it, not an order-free total (`test_camera2d` holds both bit patterns). `assets/scenes/CameraFollowDemo.scene` and the sample `CameraDemoScript` are the replay-pinned example (`PIN_CAMERAFOLLOWDEMO` in `tools/check.sh`, as a
packaged game: the rig's bounds read the view's shape, and the editor-mode app's view is its viewport panel).

### 5d. First-person aim, recoil and camera feel (HP10)

Two halves, in two files, on the camera's own entity, and the split is the point. `core/PlayerAim.hpp` is SIMULATION: `PlayerAimComponent` (yaw and pitch in radians, in the camera's convention) and
`RecoilComponent` (an offset on a critically damped spring), turned on the tick by `PlayerAimSystem`, hashed, checkpointed and replayed. `core/CameraFeel.hpp` is PRESENTATION: `CameraFeelComponent`
(shake, a field of view kick, view bob), which nothing the simulation reads ever looks at. Nothing in the engine calls either: a game's layer does, in `OnFixedUpdate` (the tick's `layers` step), so no
step was added to the tick.

**The aim.** `PlayerAimSystem::Update` reads this tick's mouse movement (`Input::TickMouseDelta`, S4's latch: a frame's movement belongs to one tick however many it runs, and a replay feeds it) and the
`LookX` / `LookY` axes (LookY +1 is up), turns the aim, clamps the pitch inside `pitchLimit` (never past 89.9 degrees), springs the recoil offset back and, when `driveCamera`, writes the camera's yaw and
pitch in degrees and its `front`, `right` and `up` with `DetMath`, not with `CameraComponent::updateCameraVectors` (libm, unchanged: a camera with no aim is drawn and picked bit for bit as before).
The recoil offset is added to the aim a shot goes along (`Direction`, `Spread`) and never written into it, so what the player pulls against a kick stays when the kick has returned. `Spread` draws two
numbers from the simulation stream `aim.spread`, salted by the entity, whatever the angle, so a game's angle never moves the stream. Nothing gates on the cursor mode, which a recording does not hold.
State: yaw and pitch, and the recoil's offset, velocity, shot count and quiet ticks, are folded into `StateHash` for an entity that has the component; the authored numbers are scene data. A Runtime
checkpoint carries the recoil's running state in a `Recoils` list written only when a recoil exists.

**The feel.** `CameraFeelSystem::Step` (tick) decays the trauma with S16's `CameraFollow::DecayTrauma`, springs the kick back and advances the bob by what `Walk` said. `CameraPresentation::Make` draws it
onto the copy of the camera, after the 2D rig's fit and shake and before its pixel snap, interpolated by the clock's alpha: the shake turns front, right and up by `CameraFollow::ShakeOffset`'s noise,
the kick widens the field of view, the bob moves the position along the camera's right and the world up; a part whose offset is zero writes nothing. `PickingCamera` draws the bob and the kick but never
the shake. None of it is in a hash, a recording or a checkpoint, which is what lets a run recorded with the shake on replay with it off (`test_playeraim`). The camera is interpolated between ticks only
where a game gives it an `InterpolatedCameraComponent`, at one tick of latency; there is no frame-rate view prediction from the pending mouse movement.

**A recoil pattern.** `RecoilComponent::pattern` is an authored list of kicks (right, up, radians). `PlayerAimSystem::Fire` kicks by entry `shots`, the last one past the end, so the pattern starts over after `resetTicks` quiet ticks; a game scales it (`Fire(registry, entity, scale)`, aiming down sights say) or keeps its own rule with `Kick`. The entry is read on the tick from data, so nothing new is in the hash.

**The view model's sway** (`core/ViewSway.hpp`). The held weapon is drawn by an overlay camera from the main camera's pose (HP2, section 5b). A `ViewSwayComponent` on that overlay camera turns and moves its composed view a share of each turn and step the presented main view made (`lookLag`, `moveLag`), held within `maxAngle` and `maxOffset` and sprung back at `recovery`, so the weapon trails on screen and catches up. `SupersonicApp::Run` calls `ViewSway::PresentOverlays` once a frame after `ComposeOverlays`, over the frame's world time (a pause holds it). A turn of more than `kCutAngle` or a step of more than `kCutDistance` in one frame is a cut and starts it again. It follows what is drawn, so the feel's shake and bob move the weapon too. No entity moves and nothing reads it: it is in no hash, save or recording, and a view at rest is the composed view bit for bit.

A script reaches the aim through `ctx->aim` (14.19): `angles`, `look`, `kick`, `fire`, `direction` and `spread`, on an entity with a `PlayerAimComponent`, at once on the tick. `spread` draws from the engine's own stream, so a replay draws the same.

### 5e. The 3D camera rig (HU18)

`core/CameraRig3D.hpp` holds `CameraRig3DComponent`, a virtual camera on any entity, and the pure maths; `core/CameraRig3DSystem.hpp` steps it on the tick, in the `commands` step after S16's `CameraFollowSystem`,
when scripts run. For each camera (the rig's `camera` reference, else the camera on the rig's own entity, else the primary one) the highest `priority` ACTIVE rig wins and a tie goes to the lower stable id;
only the winner is stepped and reads input. A world with no rig does not run the system, and draws, saves, hashes and replays as before.

**The modes.** `Follow` stands an offset from a damped point on its target (critically damped, `damping` seconds) and looks at it, `followYaw` turning the offset with the target's heading (its local +Z, the way `PathFollower`'s `facing: Yaw` points a unit and a glTF model is authored). `Orbit` turns about
that point with `LookX` / `LookY`, the mouse while `AltFire` is held, and the wheel, within its pitch and distance limits (an orthographic camera zooms with the distance, never to less than a hundredth of a unit high). `Rts` keeps a focus on the ground that
`MoveX` / `MoveY` and the pointer at the edge of the game view pan, inside optional bounds, and turns and zooms like the orbit; it may ask for a confined pointer (asked again when a Runtime checkpoint is restored, since the request is the process's and in no save). `FirstPerson` puts the eye on the target
(`lookOffset` in its heading, looking along it) and leaves the angles to HP10's `PlayerAim` when that drives the camera, so the aim's look is never blended or delayed. `Rail` rides an HU8 spline at the point nearest its
target, or at `railSpeed`, looking at the target. A rail rig starts its fly-through from the beginning when it takes a camera over; a `Cut` does not restart it.

**Takeovers.** A rig that takes a camera over, from another rig or back after being switched off, blends from where the camera is over `blendTicks` ticks along an easing curve; the first rig ever to take a
camera cuts. The yaw of a blend turns the way the goal started and goes on that way, so that a goal that moves past the point opposite the start does not flip the blend to the short way. The blend is counted in ticks, so it is the same at every frame rate. A cut also resets the interpolation, so the picture does not sweep, and it goes with the camera: one asked for while the winner is about to change is made by the rig that takes over (`cutNext`, hashed and checkpointed until it is made). A rig switched off with no other to take over lets go of the
camera (its shake ends and a pointer it confined is given back); a winner that cannot pose, its target gone, holds the camera where it is (the rig that already had it keeps it, and its shake still wears off).

**Push-in** (follow, orbit, RTS, `collision`): a sphere cast (`PhysicsSystem::ShapeCast`, S3/X1) from the pivot to the wanted place pulls the camera in at once and eases it back out with a half-life. The
target and camera subtrees, the character the target is a part of (the nearest ancestor with a `CharacterControllerComponent` and everything under it, and any ancestor's collider that holds the pivot), triggers and layers outside `collisionMask` are passed through. A collider the sphere already overlaps at the pivot is measured again with a sphere that fits the gap between the pivot and it, so a wall beside the boom does not collapse it and ground that rises further on still stops it; a pivot on or under its surface is held there when the boom goes into it and otherwise starts just outside.

**The camera is the tick's.** A rig writes position, yaw, pitch, the basis and (when it says) the lens, marks the camera `RiggedCameraComponent` and gives it an `InterpolatedCameraComponent`, so the drawn
picture is between two ticks while a layer reading the camera at the start of a tick reads what the rig wrote. A scene written from the registry (a Gameplay save, the editor) keeps the camera's AUTHORED `FOV` and `OrthoHeight` while the camera still has what the rig wrote (`drivenFov`, `drivenOrthoHeight`), so a saved orthographic zoom is not zoomed again; a Runtime checkpoint keeps the authored lens, the driven one and what the camera had. Looking straight down or up, the basis takes its `right` from the yaw (there is no cross of the direction with the up), so a top-down rig does not turn when it gets there. **A rigged camera's basis is built with DetMath and an unrigged one's with libm, unchanged**:
`InterpolationSystem` asks which, so a game that has no rig aims through the same bits as before (`test_camerarig3d` holds that at an angle where the two differ). The rig's runtime state and the camera's
lens are in `StateHash` and a Runtime checkpoint, never in a scene. **Shake** (`CameraRig3DSystem::AddTrauma`) is presentation: `CameraPresentation` offsets the drawn camera as it does for S16's, `PickingCamera`
leaves it out unless `shakeAffectsPicking`.

The script ABI does not reach a rig; there is no dead zone, look-ahead or framing, and no camera collider beyond the sphere cast.

### 5f. More than one camera view: the main camera, overlays and render layers (HP2)

`core/CameraViews.hpp`. The **main** camera is `FindPrimaryCamera`'s (`core/EcsUtils.hpp`): among active, enabled primaries the one of highest `CameraComponent::priority`, and of equal priorities the first the view walks, as before (the lowest stable id with `PhysicsSettings::canonicalOrder`, 7x, which decides the two fallbacks too); with no primary, the first active, enabled camera whose clear mode is `Colour`, then the first at all. Every other active, enabled camera whose clear mode is not `Colour` is an **overlay**, at most four, the highest priorities (ties by stable id), drawn lowest first. A camera whose clear mode is `Colour` and is not the main one draws nothing, which is what every camera of an existing scene is.

An overlay looks from the main camera's pose and aspect through its own lens (projection, field of view, near, far) and draws the renderables whose `RenderableComponent::renderLayers` shares a bit with its `renderLayerMask` (bit 0 and every bit by default; a particle system and a beam count as bit 0; a decal, 8q, is on the layers of what it lies on, and on bit 0 when it lies on nothing drawn). `DepthOnly` clears the depth first, so a view-model is never cut off by the world and keeps a near plane and a field of view of its own; `None` does not clear it, so it is tested against the world's depth. The colour is never cleared.

**The renderer.** `VulkanRenderer::DrawFrame` takes the views composed by `CameraViews::ComposeOverlays` and draws them inside the scene pass, after the world shapes and the grid and before the post chain, so they share the target, its MSAA and the tone mapping. Each has its own uniform buffer, froxel ranges and light indices and descriptor set (the froxels of clustered lighting are a view's), a copy of the main set with those bindings rewritten; the sun's cascades and the lamps' maps are the main camera's, and the sky is drawn in the main view only. `RenderSystem::Render` appends to the one instance buffer across views (`firstView`), uploaded once after the last. The depth prepass draws the main camera's layers. The counts are `Overlay views`, `Overlay drawn` and `Layer hidden` (`[Counts]`).

Presentation only: no tick, hash, aim or picking test reads an overlay camera, and the new fields are scene data (written only when they are not the default) that a Runtime save carries with the scene. With no second camera and default masks the frame records the same commands and the same draws as before. **Editor**: View > Cameras lists each camera with its role (`CameraViews::List`), and the Inspector edits `Enabled`, `Priority`, `Clear Mode`, `Layer Mask` and a renderable's `Render Layers`. Not built: split screen and picture-in-picture, layers for particles or lights and shadows, a script ABI for cameras and layers, per-view post-processing, an overlay preview in the editor.

### 5g. A camera's picture as a texture: render-to-texture (HP3)

A camera with a `targetTexture` name draws into a picture instead of the screen, and a material, a HUD image or a screen overlay quad names that picture `rt:<name>`. Off by default: with no target nothing is allocated and the frame records the same commands. Such a camera is neither the main camera nor an overlay (`CameraViews::List` calls it `Texture`), is cleared to the scene's colour and draws the sky, and uses its own pose, or the main view's with its own lens when `targetFollowsMain` (a scope). Pure presentation: no tick, hash or aim test reads it.

**Which pictures exist** is `core/RenderTextures.hpp` (pure): one per name, at most 4, sides 16 to 2048, at most 2048 x 1024 pixels in all; ties settled by priority, then the entity's id; the refused are logged once. A picture is **drawn** only when its camera is enabled and active, something this frame shows it (a visible renderable or active emitter wearing it inside a main or overlay view, an overlay quad naming it, or a UI command drawing it) and `targetInterval` frames have passed. Otherwise it keeps what it last held.

**Two images a name.** `renderer/RenderTextureTargets` keeps one `VulkanOffscreen` per name, at the scene's sample count, cleared to black in the frame that makes it. `TextureRegistry` answers an `rt:` path with an id that samples black until a target exists. Materials sample the SCENE image (the linear HDR resolve, so a screen in the world is tone mapped once, with the rest); overlay quads and the UI sample the DISPLAY image (the composite). Re-pointing an id drops the material sets naming it and bumps `Generation()`. A replaced or dropped target is retired after the frames in flight that could read it.

**The pass** is recorded after the shadow passes and before the main view's depth prepass, highest priority first, with the overlay views' per-view uniform, froxel lists and set; it shares the sun's cascades, the lamps' maps, probes, LOD choice and palettes, and its instance records come from the frame's one buffer, of which all render textures together may take a quarter. While it records, every `rt:` id in a material set is the black texture, so a picture never samples a picture: nothing can sample itself and there is no order between targets. The render pass dependencies of `VulkanOffscreen` order each picture's write before the main pass's read.

A screen in the world wants the `Quad` primitive: the cube's faces carry vertex colours and put `v = 0` at the bottom, so they tint a picture and show it upside down.

**Counters and editor**: `Render textures`, `Render textures skipped` and `Render texture pixels` (`[Counts]`); the Inspector edits the five camera fields and previews the picture, which keeps it drawn while inspected. Not built: portals and mirrors (no oblique near plane), a script ABI, nested pictures, mipmaps, shadows fitted to a target camera, world shapes, grid and debug lines inside one.

### 6. Scripting & hot reload

Scripts are looked up by name in `ScriptRegistry`. Built-ins and plugin scripts
use the same POD-only C ABI (`core/ScriptPluginApi.h`), which is what makes
reloading safe: nothing with a C++ layout, no `std::string` and no ownership
crosses into a module that gets unloaded while the process keeps running.

`HotReloadEngine` shadow-copies the plugin before loading so the build output
stays unlocked, debounces the write because linkers emit output in several
passes, and unregisters the plugin's scripts *before* freeing the module. A copy
is `<stem>.loaded<pid>-<serial><ext>`: two processes beside one plugin do not
write the same name, and before its first load `WatchPlugin` deletes the copies
(and `.staged` ones) that no running process owns, the pid-less names of older
engines included. Where no file can be made beside the plugin (a game installed
where its player may not write, as under Program Files), there is no copy to
load: `WatchPlugin` then loads the plugin from its own path, says so in one line
and does not watch it. A copy that fails while a file can still be made there (a
linker holding its output) is tried again, as ever. `LoadInPlace` writes and
deletes nothing. The path is a
`std::filesystem::path` all the way to the loader (`LoadLibraryW` on Windows).
There a plugin that cannot be loaded is a line in the log and never a box on the
screen: `HotReloadEngine::CheckImageFile` reads the file's PE headers first and
refuses one that is not an image or that ends before one of its sections does (a
text file, a library a linker had written half of), and the loader runs with its
error boxes off for that thread (`SEM_FAILCRITICALERRORS`). The check does not look
at imports or the machine type; those are the loader's to refuse.

**Rebuild scripts** (the editor's Script Host block, `core/ScriptBuild.hpp`) finds
the build by the `CMakeCache.txt` beside the program or above it, runs
`cmake --build <tree> --target GameScripts` on a thread of its own through
`src/platform/Process.hpp` (no shell, a group of its own, output into the Console's
`Build` category) and leaves the reload to `Poll`. A packaged game has no cache
beside it, so nothing is found and nothing of the building machine is compiled in.

**Which plugin ran.** After every successful load one line says
`plugin identity: <file>, <n> bytes, fnv1a <16 hex>`, naming the plugin, with the
size and hash of the file that was opened (the copy, or the plugin in place; never
the copy's name, which carries the process's number). A windowed replay that diverges after
the plugin was loaded again during the run adds a note saying so
(`PluginReloadNote`); the verdict lines keep their words.

**The version is a major and a minor.** The *major* (`SUPERSONIC_SCRIPT_API_VERSION`,
14) changes when a struct changes other than by an append, and when what a call
answers changes: versions 11, 12 and 13 left every struct byte-identical and
moved one more input channel from the frame onto the tick, which is the one kind
of change a plugin cannot detect for itself. The *minor*
(`SUPERSONIC_SCRIPT_API_MINOR`) is every addition. Inside a major, a member is
only appended to the end of a block (a new block only after the context's last
pointer), no slot changes signature or meaning, and every append bumps the minor
and extends the pins, so every block is a *prefix* of the engine's. That is what
lets the engine load a plugin built against an older minor and what makes it
refuse one built against a newer: that one may call a slot that is not there. The
engine refuses a plugin of another major and says both numbers
(`HotReloadEngine::CheckPlugin`, a pure function the suites hold to every case).

A plugin exports three symbols and all are required: `SupersonicScriptPluginVersion`,
`SupersonicScriptPluginMinor` and `SupersonicScriptPluginRegister`. A missing minor
is a refusal that names it and not a minor of 0: a plugin built against minor N that
forgot the export would otherwise be accepted by an engine at a lower minor and call
slots past the blocks it was given. The header's `SUPERSONIC_SCRIPT_PLUGIN_EXPORTS`
defines the first two from the header the plugin was compiled against, so a plugin
cannot report a number other than the one it was built with.

**The layout pins are unconditional.** `ScriptPluginApi.h` ends in `static_assert`s
on every block's size and, for each minor, the offset of the last member that minor
added (frozen) - so editing a struct without bumping the version stops the plugin
building, which is the only moment anyone is in a position to notice. For three
versions (11, 12 and 13) they were wrapped in a conditional on the version being 10 and
compiled to nothing, while this file said they made a change impossible to forget.
`test_scriptabi` reads the header and fails if any preprocessor conditional in it names the
version or the minor (in whatever spelling), or if a pin stands inside a conditional other
than the include guard; it is held against a dozen spellings of the mistake, so the guard
is known to be able to fail. 14.1, 14.2, 14.3 and 14.4 have landed (the lookup and events blocks, the
time block and the random block, below), 14.5 has landed (S1's slots: `raycastEx`,
`isGroundedEx`, `layerMask` and `ignoreCollision` on the physics block and `contactAtEx` on the world
block), 14.6 is S5's (below) and 14.7 is S3's and X1's (`raycastAll`, `overlap` and `shapeCast`, appended to the physics block after S1's four, §7l), 14.8 is S2's character block, and 14.9 (S11's: Wave 2's three lanes took 14.9, 14.10 and 14.11 on their own branches and the merge kept those numbers) is the audio block, after the character block, below in section 11, 14.10 is S12's pad calls, 14.11 is S14's widgets block (section 10j), 14.12 is S18's animation block (`ctx->animationEx`: tweens, sprite control and sprite events by query, no skeletal read, section 8g), 14.13 is X6's emitter block (`SupersonicScriptEmitter`, `ctx->emitter`: `play`, `pause`, `stop`, `clear` and `burst` on the entity that carries a `ParticleEmitterComponent`, writes only, §8c) and 14.14 is S16's camera block (`ctx->camera`, section 5c: `shake`, `setTarget`, `setZoom` and `cut` on the 2D camera rig) and 14.15 is S27's effects block (`ctx->effects`, section 8h: `playEffect` and `stopEffect`, deliberately no `playCue`; the context is then 56 plus eighteen pointers, 200 bytes on a 64-bit build); Wave 3's lanes took those four minors in advance and the merge kept them; the minors that are planned after them, by owning card, are
the table in the header's history comment (S19 and S20 are its "next", each
renumbered as the one before it lands). 14.4 is S9's, which the plan's table gave no minor: the Confined
cursor constant, `SUPERSONIC_CURSOR_CONFINED` (3), no slot and no struct, only a number a mode call may carry.
14.6 is S5's, and the world block is where it appends (after S1's `contactAtEx`, which is slot 13): `spawnPrefabEx` (the token the spawned root will have, from the id
the engine reserved when the spawn was queued, so a script can name what it spawned before it exists), `setActive` (queued,
applied after the spawns and the `setPosition` calls and before the destroys, switch-ons before switch-offs so two scripts
that disagree leave the entity inactive in every pool order) and `isActive` (activeInHierarchy, as the pass began). 14.6
also changes what `destroyEntity` does, which the header's own rule calls a major's business: it takes the entity and
everything under it, as the editor's Delete now does. It is recorded in the header as the second deliberate exception (after
14.4's cursor value) and left to the owner, with the alternative written next to it (a new slot for the cascade).

14.19 is the minor for the calls that waited for a revision (HP14, HP7, HP1, HP10, HP8, HP4, S22a, S14, HS12; the header's entry has each signature). The physics block gained the surface queries and the
hit zone queries (7u, 8m), the widgets block `setNavigationOptions` (10j), the effects block `setOwner` (8h, 8t), and five blocks stand after `animGraph`: `ctx->projectiles` (7t), `ctx->aim` (5d),
`ctx->ragdoll` (8x), `ctx->decals` (8q) and `ctx->debug` (7n). What a call changes follows the engine's own rule for the C++ it reaches: a call on simulation state (aim, a ragdoll, a projectile's spawn) is
in the hash and the replay as a C++ game's is, and a presentation call (a decal, a debug line, an effect's owner) is in neither. Spawns and the other structural changes are queued and applied in the tick's
`commands` step; queries and the aim act at once. The context is 256 bytes on a 64-bit build. `ToolboxScript` in the sample plugin is the worked example.

**An entity is a 64-bit token.** `SupersonicEntity` is the entity's stable id
(`core/EntityIds.hpp`) in bits 0-52 and the scene's generation in bits 53-62; 0 is
none. A script compares tokens and holds them for the tick or the scene, and a token
of a scene that has since been replaced (a load, an undo, a stop) names nothing even
where an entity with the same id exists. A destroyed entity reads as 0, which is how
a contact Exit that names a destroyed partner is reported. Handing an entity that has
no id to a script gives it one, at that moment, in the order the engine hands
entities out - the order of hits, contacts and scripts - and an `EntityIds::Assign`
on a registry that was not in use puts it in use. Tokens carry the generation, which
differs between a session with an undo history and a fresh process, so they never
enter the state hash, an event queue or a recording: those keep raw ids. The scene
field is `1 + generation % 1023`, so a token is recognised as old for 1022 replacements
and the 1023rd can let a very old one name the entity of the same id again (an editor
session gets there: every undo, redo and Stop is a replacement); hold a token for the
tick or the scene, never across scenes.

**Finding an entity, and signalling one (14.1).** The context carries two more blocks after
the log. `lookup` finds an entity by name (`TagComponent`, the hierarchy panel's label: not
unique, not in the hash) or by group (`GroupsComponent`: sorted, unique names an entity is put
in, in the scene file, a prefab, a duplicate, every undo step and the hash), reads a name into
the caller's buffer cut on a character boundary, and queues `addToGroup` and `removeFromGroup`
to the tick boundary, where they are applied in an order that does not depend on the order the
scripts ran in (every add by id and name, then every remove, so an add and a remove of one name
leave the entity out whichever script asked first). Every several-entity answer is in one
canonical order, the stable id ascending with an id-less entity after every one that has an id,
so a live world and the same world restored from a snapshot answer alike when every entity
involved has an id; there is no name index, because components are mutated through references and
a maintained index would go stale without a sound, so a lookup scans and the caller keeps the
token. `events` is the other half: `emit` (queued, legal only from tick code), `count` and `at`
(the events delivered this tick). See 8b for the rules that make delivery independent of who
emitted first.

**Pacing time (14.2).** The context's last block, `timeControl`, is three requests on the game's
`TimeControl` dial and nothing more: `setTimeScale` (held to 1/16 to 16, never 0), `requestHitStop`
(real seconds) and `requestWorldHold` (a count of ticks the engine pays down). It is write-only on
purpose. A script runs inside a tick, and a tick has no way to undo a stop - no tick runs while the
world is stopped, so nothing could resume it, and a hidden replay has no live device to - and a
read of pacing state inside a tick would let the simulation depend on how fast this machine was
drawing frames, which a replay does not carry. So there is no `setPaused`, no indefinite hold, no
getter and no unscaled time on the ABI; those are a layer's, in C++ (8c). And because scripts are
not run while the world is held, a script cannot count held ticks down or release anything: it asks
for N and the engine counts. A menu that must run under a pause or a hold is a layer.

**Random numbers (14.3).** The context's last block, `rng`, is four draws over a named stream of the
engine's `RandomService` (8c): `unit`, `range`, `intRange` and `chance`, each taking the stream's name and a
`perEntity` flag. Shared (`perEntity` 0) is one sequence for everybody that names it, and the order scripts run in
is the order their components were added in, which differs between a live world and one restored from a file, so a
shared stream is for draws that are interchangeable. `perEntity` != 0 is the stream of the entity being updated,
and the ENGINE keys it from that entity's stable id: a script never passes a salt and never sees a handle, because
a salt taken from the context's token (an id plus the scene's generation) or from the handle would make a script's
numbers a function of how many scenes the process had loaded. The block's `opaque` is not the registry but a small
binding the engine builds per scripted entity (`ScriptEngine::RandomBinding`: the world and the entity, on the
stack for the call). Every draw moves a stream and every stream is in the state hash from its first draw, so a
script that draws in another order than in the recording changes the hash at the next checkpoint. The sample
plugin's `RandomWalkScript` and `assets/scenes/RandomWalk.scene` are the demonstration, run through the real app by
`tools/check.sh replay`.

**Scope.** Each ABI function says when it acts: *tick* (reads or writes simulation
state, on the fixed tick), *queued* (recorded now, applied at the tick boundary),
*frame* (presentation, or the live machine: output, and reads of state that is not in
a recorded tick), *immediate* (acts at once on state the simulation also writes -
`setVelocity` and `addForce`, the named exceptions, which make the outcome depend on
the order scripts and the solver ran in). No input channel is a frame's value read
as the tick's from 14, which is the mistake behind versions 11, 12 and 13 and the
two this version closes. The frame is not hidden from a script, though: `ui->isHovered`,
`ui->getText` and `input->cursorMode` can be called inside a tick, are marked frame,
and are not reproduced by a replay or a hidden run, so a script that lets one decide
what the simulation does cannot be replayed (the sample's `MouseLookScript`, which
gates on `cursorMode`, does nothing in such a run, which is why `MouseTurnScript`
exists).

**What a script sees of another entity.** Every script's own position, rotation and
scale are written back to the registry after the *last* script of the pass, not after
each. Written back one at a time, what a script read of another entity depended on
whether that entity's script ran first - and the order is pool order, which depends
on how components were added, so a world restored from a file could resolve a tick
differently from the live one it was saved from. Held and written together, every
script, and every raycast a script makes, sees the world as it stood when the pass
began, **with one exception made on purpose by the character block (14.8)**: `character->move` and
`moveKinematic` act at once (they move the entity and write the velocity the solver reads), so a script that runs after a lift's script reads the lift where it moved to, and the carry of a
rider is exact only then. `getPosition` is the local position as of then; `getWorldPosition` composes
the locals of the entity and its ancestors with `TransformComponent::getModelMatrix`
(built with `DetMath::sincos`), the same walk and cycle guard as the transform pass,
and never the once-per-frame world-matrix cache; `setPosition` is queued and applied
at the tick boundary after the write-backs, in the order of the target's id and then
the bit patterns of the position, so two scripts that disagree about one entity
resolve identically in every run.

### 6b. Who owns the pointer

`Input` is deliberately GLFW-free: it takes one `RawInputState` snapshot per
frame and everything downstream queries that, which is what lets the mapping and
the edge detection be tested with no window. `InputPolling` is the only input
file that touches GLFW, and no test target links it.

Capturing the mouse has to cross that line, so what crosses is a *decision*, not
a call. `Input::SetCursorMode` records what the game asked for; two vetoes can
override it; `EffectiveCursorMode` is the answer, and `InputPolling` applies it.
All three inputs and the answer are ordinary statics with no device behind them,
so the whole arbitration is a headless test.

- **The host's veto.** Under a locked pointer GLFW reports unbounded virtual
  coordinates, and ImGui's GLFW backend feeds `glfwGetCursorPos` straight into
  `io.MousePos` without checking the mode — so every panel's hover test goes
  wrong at once, including the viewport-hovered flag the cameras gate on. Capture
  is therefore only allowed while a game is actually playing and the viewport has
  focus. A packaged game reports both unconditionally, so there it reduces to
  "while playing".
- **Focus.** A locked pointer is invisible and cannot leave the window, so a game
  that locks it and offers no release would trap whoever ran it. Losing the
  window releases it outright. That is the guaranteed way out.

Neither veto *overwrites* the request, which is why they are vetoes rather than
the host calling `SetCursorMode(Normal)` itself: alt-tabbing away and back, or
pausing and resuming, restores exactly what the game last asked for instead of
leaving it unable to look.

**The delta rebase is the part that actually bites.** Locking or releasing the
pointer teleports it — GLFW swaps screen coordinates for unbounded virtual ones,
and puts it back on the way out — and a teleport differenced against last frame
is a delta of several hundred pixels. The camera snaps to face somewhere else
entirely on the frame you capture, once, which reads as a broken mouse rather
than as a bug. `Input::Update` corrects the *baseline* rather than zeroing the
result, so the delta stays one subtraction with no second path to disagree with
it, and it keys off the EFFECTIVE mode so a veto rebases too.

`InputPolling::ApplyCursorMode` runs earlier in the frame than `Poll` — straight
after `glfwPollEvents`, before ImGui's new frame — for two reasons: ImGui samples
the cursor itself and would otherwise disagree with the engine for a frame, and
the position `Poll` reads has to already be in the new coordinate space, because
that is the frame `Update` rebases on.

**Confined, the third GLFW mode.** `CursorMode::Confined` is the visible pointer fenced inside the window's
client area (GLFW's `CURSOR_CAPTURED`, which an older comment here dismissed as "not what anything wants"; a
strategy or builder game that scrolls at the screen edge wants exactly it). The three GLFW words are a trap in
every direction (`DISABLED` is what everyone else calls locked, `HIDDEN` is hidden, `CAPTURED` is the fence), so
the one place that knows both vocabularies is `InputPolling`. A confined pointer keeps its real window
coordinates, so `MousePosition` and the contact the left button makes need no change and there is no virtual
space: no new reason to rebase the delta, though the baseline rebases on ANY change of the effective mode, so
entering or leaving it costs one frame of zero delta, which `test_input` holds. Both vetoes apply as to the others
(a request vetoed down to Normal is kept and restored), and the window's focus does besides: GLFW on Win32
re-captures on focus and releases on blur by itself, and the engine's veto agrees. It is left alone by
`SetCursorVisible(false)`, as a lock is (GLFW cannot hide a captured pointer, and a hidden fence is a custom
cursor, which is not built). `CameraSystem` and `EditorLayer` test `Locked` only, which is right for a visible
pointer. Android and iOS apply no cursor mode. Only the Win32 half of GLFW was read: X11, Wayland and macOS
behaviour is not verified here (on X11 under Xvfb the engine applies it and the window holds it; `docs/planning/
2026-11-28-s9-local-handoff.md` has what a person looks for).

**The engine owns the pointer's shape whenever the mode is not Normal.** ImGui's GLFW backend runs
`ImGui_ImplGlfw_UpdateMouseCursor` from `NewFrame` every frame and ends it in `glfwSetInputMode(GLFW_CURSOR,
GLFW_CURSOR_NORMAL)` for every mode but `DISABLED` (or `HIDDEN` when ImGui itself wants no cursor), unless
`ImGuiConfigFlags_NoMouseCursorChange` is set. The engine applies a mode once and used to remember it and never look
again, so a Hidden pointer was undone within the frame it was applied (a locked one survived only through the
backend's early return) and a Confined one would be released at once. Two parts, kept as two commits so a laptop
can measure the difference: `InputPolling::ApplyCursorMode` reads what the window HOLDS (GLFW's stored value, no OS
call) each iteration and counts, says once and corrects any difference from what it applied
(`InputPolling::CursorModeOverrides`, logged at the end of the run), and `ApplyCursorShapeOwnership`
(`core/CursorShape.hpp`) sets the ImGui flag exactly while `Input::CursorShapeIsEngineOwned()` (the effective mode
is not Normal), once an iteration after `ApplyCursorMode` and before `NewImGuiFrame`, reading the same mode, and
clears it in Normal and under a veto so the editor keeps ImGui's text caret and resize arrows. Measured on this box
(X11, GLFW 3.4, Xvfb, a packaged game): without the flag 598 of 600 iterations found the mode changed behind the
engine's back, with it none, for Hidden and for Confined; `test_gpupass` runs the real backend on the fixture's
window for the same two facts.

`CameraSystem` reads `Input::MouseDelta()` rather than keeping a second baseline
of its own, which is how it inherits all of that. It also stops requiring the
right button while the pointer is locked: the button, the latch and the
hovered-gate all exist because a visible cursor is shared and has to be borrowed,
and a captured one is none of those things. Keeping them would mean a
first-person game steered by holding right-click. `EditorCamera` still polls GLFW
directly and still requires the button, which is correct for an editor viewport
where the pointer is genuinely shared.

Scripts reach it through `SupersonicScriptInput`: `mouseDelta`, `setCursorMode`
and `cursorMode`. The delta is not an axis — an axis is bipolar and clamped to
±1, which is right for a stick and wrong for a mouse, where the magnitude is the
movement and there is no maximum. `cursorMode` reports the effective mode, so a
script tests whether it actually has the pointer before treating motion as a
look.

**The script's delta is the tick's, not the frame's.** `Input::MouseDelta()` is the
difference of two pointer positions, once a frame, which is right for the editor
camera and wrong on the tick in the two ways the edges and the wheel already were
(`Input::TickScroll`): a frame that runs no tick threw its movement away, and a frame
that runs three handed the same movement to all three. At a 60 Hz tick on a 144 Hz
display most frames run no tick, so a look script lost most of its motion, and on a
30 fps display each delta was applied twice. `Input::TickMouseDelta()` latches it the
way the wheel is latched: summed into a pending value every frame, handed whole to the
next tick by `BeginTickInput`, dropped by `DiscardPendingTickInput` when nothing is
ticking, and the recorded value while a recorded tick is replayed. `CaptureTickInput`
stores it, so a recording holds each tick's own movement. `MouseDelta()` itself is
unchanged, and so is `CameraSystem`. A text field's Enter gets the same treatment as a
button's click (`UITextFieldComponent::submitPending`, `submittedThisTick`, handed over
by `UIInput::BeginTickClicks`), and a replayed tick hears none: typed text is not part
of a recording, so a submit cannot be replayed.

`WindowControl::SetCursorVisible` (§8b) is not a way round any of this. It is
`SetCursorMode` spelled for an options screen — false turns Normal into Hidden,
true turns Hidden into Normal, and a Locked or a Confined pointer is left alone,
the first being invisible already and the second not hideable — so it answers to both vetoes. A cursor mode set on the
window directly would be one `InputPolling` did not know it had applied, and so
could never give back.

### 6c. Who owns the keyboard

The same shape one layer up, and the same reason it needs one. Text cannot be
polled: shift, dead keys, Caps Lock and the layout all sit between a key going
down and a character existing, and none of it is recoverable from an array of
booleans. GLFW delivers characters through a callback, so `InputPolling`
accumulates them and drains them into `RawInputState` — after which they are an
ordinary field a test fills in by hand, exactly like every other.

**A press shorter than a frame, while a frame limit is in force.** `Poll` reads levels, so a key or mouse button that goes down and
up again between two polls was never seen, and a limit (`SetFrameRateLimit`, `--max-fps`) makes the gap between polls long on
purpose. `InputPolling` therefore also installs GLFW's key and mouse-button callbacks, which record presses only (`PressLatch`,
`core/Input.hpp`), and while a limit is in force `Poll` marks what they recorded as down in that one snapshot: the next one shows
it up, and it counts for the mouse's contact too. A key or button the last snapshot reported down is not marked again, so its
release is not delayed; a second tap of it before that poll is not seen. The pointer's position is the one at the poll, and pads are read as they are. With
no limit the record is emptied and not added (the first poll after a limit is turned off still adds it, since the app turns it off
before it pumps the events of the last limited wait), so every recording made without a limit is what it was; a recording made
with one holds what the ticks were handed. GLFW's sticky modes would remember such a press as well, but report every release one poll
late, and ImGui's backend reads `glfwGetKey` inside its callbacks. The phones' backends deliver events and always reported it.

`InputPolling::InstallCallbacks` runs **before** the renderer, because the
renderer initialises ImGui's GLFW backend and that backend keeps whatever
callback it displaces and calls it first. Installed before it, both get every
event. Installed after, ours silently replaces ImGui's and every text box in the
editor stops accepting characters, with nothing reporting why — so the function
checks GLFW's return value and logs if it landed second. Nothing else can catch
that ordering. Registering the character callback also installed the scroll one,
which had been declared, documented and never registered: `AccumulateScroll` had
no callers at all, so `Input::Scroll()` had returned zero since the day it was
written. Both are one line in the same function now. That much is readable from
the code; that a wheel event actually arrives is not something a headless run
can show, and `Input::Scroll()` still has no consumer in the engine.

**`Input::SetTextCaptureActive` is the keyboard's veto**, and ImGui's own
`io.WantTextInput` is not enough on its own: it knows about ImGui's widgets and
a field drawn by this canvas is invisible to it, so typing a name would also
walk the player forward and trip every editor shortcut on the way. While raised,
key-derived sources contribute nothing to actions and axes. Pad and mouse sources
are untouched — nobody types with a thumbstick, and `Fire` is bound to the same
mouse button that clicks the field — and the raw `IsKeyDown`/`WasKeyPressed`
queries stay truthful, because the Escape hatch out of a locked cursor depends
on them working while a field has focus.

Taking the keyboard away fires the ordinary edges, and that is a decision. The
first draft suppressed them, reasoning that a release nobody performed is not a
release; but the *level* changes, and an edge that does not fire when the level
does is worse — a game tracking movement by edges would still believe the player
was walking, with the run animation stuck mid-stride for as long as the name
took to type.

The flag is **assigned every frame** from `AnyTextFieldFocused`, in
`SupersonicApp`, rather than raised by `UIInput` and cleared elsewhere. A clear
that was ever missed — a collapsed panel, a render path that skipped the HUD —
would suppress every key forever with nothing on screen to explain it. Here
there is no clear to miss, and `UIInput` stays free of global state as well as
free of a window.

**Focus is the first decision in `UIInput` that is about the scene** rather than
about one element. A button resolves entity by entity because the answer depends
only on where the pointer is; focus cannot, because exactly one field may hold
it — so one pass decides and a second applies. A press *edge* decides outright:
on a field it takes focus, anywhere else (another field, a button, empty screen)
it gives it up. Absent a press, focus is kept, because typing does not involve
the mouse and losing a half-typed name to a drifting pointer would make the
widget unusable. A press from a pointer with no position — the cursor is locked,
so this is the player firing — decides nothing.

`UICanvas::EditText` is the rule itself, and it is where UTF-8 has to be right:
every edit is a splice into a `std::string`, and one made inside a character
produces a value the font will not draw and the ABI must not hand to a plugin.
Backspace removes a whole codepoint, the caret moves by codepoints, and
`maxLength` counts **characters** — a field authored to hold 24 that took 24
plain letters but 12 accented ones would be a bug report, not a design. Bytes
are real in exactly one other place, `getText`'s copy-out buffer, which truncates
on a character boundary; conflating the two limits is the mistake.

One honest gap: characters are applied before the edit keys within a frame, so
typing a letter and pressing Backspace inside the same 16 ms erases what was
before the letter and keeps it. That is the price of not carrying a merged,
ordered event queue — the only thing such a queue would buy over polling is the
OS repeat delay for Backspace, which ImGui already knows.

**`--screenshot` cannot see any of this; `--screenshot-ui` can.**
`--screenshot` captures the offscreen 3D target, while the whole HUD is drawn
into an ImGui draw list that composites in the ImGui pass — so no button, label
or panel has ever appeared in one. `--screenshot-ui` reads the swapchain image
back after that pass instead. The copy is recorded into the frame's own command
buffer (`VulkanRenderer::recordSwapchainCapture`), since the image is not the
application's once presented: the pass gains a dependency to EXTERNAL at the
transfer stage, only on a swapchain built with `eTransferSrc`, and the image goes
PresentSrc → TransferSrc → PresentSrc around a copy into a host buffer that the
top of the next frame maps and packs (`ImagePixels::PackOpaqueRgba`, BGRA
swizzled). That swapchain is also built with `clipped` off, which otherwise lets
a driver skip pixels nobody can see — every pixel of a hidden window. What a
picture cannot reach, the tests do: the rule in `test_uicanvas`, the arbitration
in `test_uiinput`, the round trip in `test_serialize`. What neither reaches is
the character callback itself and the caret blinking, and those want a person
and a keyboard.

### 6d. Pads: four slots, bindings that name one, and what a tick may ask (S12)

The snapshot (`RawInputState`) carries up to four pads, `pads[Pad::kMaxPads]`, in **slot** order, and a binding can name a
slot: `BindActionPadButton("P2Jump", Pad::A, 1)` is down while the pad in slot 1 holds A and for nothing else, and a binding
that names none (`Pad::kAnyPad`, what every call that predates S12 means) hears every connected pad. A slot that is not
connected drives nothing whatever its buttons say (a backend leaves stale bytes there), and a slot out of range binds nothing.

**A slot is the same pad for as long as that pad is there** (`core/PadSlots.hpp`, pure, one test per rule in `test_pads`). GLFW
hands out the lowest free joystick id, so unplugging the first pad and plugging a third makes the third "joystick 1" and the
second "joystick 2": the order of the list moved while nobody touched the second pad, and the player who picked up the second
controller would have become player 1. The platform layer gives `PadSlots` an identity for each device (desktop: `PadIdentities`, also in
`core/PadSlots.hpp`: a hash of the GLFW GUID mixed with an ORDINAL that is given when the device appears, is the lowest one no present
device of its model holds, and is kept while the device is present, since GLFW's ids are not stable and its XInput index is private), and
`PadSlots` decides the slot: a device keeps its slot while present whatever order the list names it in; a slot frees the update its
device is absent; a newcomer takes the slot it last had if that is free (a bounded memory of sixteen ids) and otherwise the lowest
free one; a fifth device is ignored without moving anybody and looked at again next scan. Two pads of one model are told apart by the
order they appeared in, which is as far as the platform's numbering goes (the card's risks say so): the ordinal is NOT the pad's
position among those present, which renumbered the survivor when an earlier pad was unplugged and swapped two Xbox pads' slots (the
S12 review's finding; the ordinal of a pad that returns is the lowest free one again, so it finds its remembered slot).

**What an axis is.** `BindAxisKeys` and `BindAxisPad` ADD a source (before S12 a second `BindAxisKeys` replaced the first, so arrows
and WASD could not share an axis). `GetAxis` resolves two groups. The DIGITAL group sums +1 for every pressed positive key and
-1 for every pressed negative one, across every key pair and every d-pad pair (`BindAxisPadButtons`), from +0.0f, and clamps:
D against Left cancels, D with Right is 1 and not 2. The ANALOG group is every pad-axis source's processed value times its
scale, and the one pushed strictly hardest wins, the earliest source and the lowest slot winning a tie and a -0.0f never
displacing the +0.0f baseline (a resting stick at scale -1 is -0.0, and the old code read +0.0 there too). The axis is whichever group is pushed strictly
harder, digital on a tie, clamped: a key held while a stick is half deflected is not 1.5. A trigger is converted to 0..1 on the way
in, `(raw + 1) * 0.5`, which is +0.0f at rest (the device reports -1 at rest and a binding that read it raw read -1 on a pad nobody
touched); as an action it is `BindActionPadAxis(action, axis, threshold)`, down at or above a positive threshold or at or below a
negative one on the processed value, which is how a trigger or a stick direction becomes a button.

**Stick processing** (`StickProcessing`, per stick, `SetStickProcessing`): `Axial` is each axis on its own (a cross-shaped dead
area, what the engine always did) and `Radial` is the pair together (a circular dead area, the direction kept); `deadzone`
(0.18), `saturation` (1.0: where full deflection is reached) and `exponent` (1.0: 2 is a gentler start) are brought into range on
the way in, so a NaN is the default. **The defaults are today's arithmetic to the bit**, the sign of a zero included:
`test_input` holds the default path against a copy of the old expression over 2,011 stick values at both scales (36,198 comparisons), because a recording writes floats as
their bits and a flipped zero is an extra replay line. That equality needs the compiler not to contract the old
`(a - b) / c` into something else, which `-ffp-contract=off` on `SupersonicCore` already gives every build. The exponent 1 is
skipped, 2 is a multiply and anything else is `DetMath::pow`, so a curve is the same on every machine. `GetVector(x, y)` is two axes
as one vector held to length 1.

**What a tick may ask.** A recording stores resolved action and axis values by name, so a binding that names a slot needs no
format change. What it does not store is whether a pad is there, and a game that reads that from inside a tick has to be handed the
same answer on a machine with none: `PadConnected(slot)`, `PadMask()` and `IsGamepadConnected()` are TICK queries (live they read the
frame's snapshot, replayed the recorded `TickInput::padMask`), and the replay file carries the mask as a `pads <hex>` level, written
when it changes. The rule is the whole design: **a tick may call only queries that are recorded, and outputs that return
nothing.** `PadDevice(slot)` (the buttons and sticks as the polling layer last read them), and every `Gamepads::` function, are
FRAME-level, answered live even during a replayed tick, for a menu or a tool; none is on the script table, so a plugin cannot reach
one. A game's own C++ layer can still call them from `OnFixedUpdate`, and the engine cannot stop that.

### 6e. The input map: bindings as a file (S12)

The ordered source lists the `Bind*` calls build (`InputSource`, `core/InputSource.hpp`) are also a **data format**: a `.inputmap`
file is the same lists written down (`InputMap`, `core/InputMap.hpp`), JSON with a `Version`, the two `Sticks`' four numbers each, and
`Actions` and `Axes` that each name an ordered list of sources. Names for keys, mouse buttons, pad buttons and pad axes are one table
(`core/InputNames.hpp`, a bijection `test_inputmap` walks), and a key may also be a bare number. `Input::ApplyMap` makes a map the live
bindings and `Input::CurrentMap` reads them back, in binding order, so `CurrentMap()` right after `LoadDefaultBindings()` is
`assets/input/default.inputmap` byte for byte (the test holds the file to the code, so neither can drift).

**The file is read as hostile input**: strict (a member nothing reads is an error, with its path: `Actions[2].Sources[0].Key: 'Spcae' is
not a key name`, so a typo is a refused file and never a control that quietly does nothing), bounded (512 bindings, 32 sources each,
64-character names, the JSON reader's depth and size limits), duplicate names refused, a newer `Version` refused with the engine's
standard message, and a refused parse leaves the destination exactly as it was. `ApplyMap` trusts nothing either, since the editor's
panel and a player's overrides hand it maps that never went through the parser: a source of the wrong kind for its list or with a number
out of range is skipped and the rest applies, an action's pad-axis threshold is read as `BindActionPadAxis` reads it, and while a replay
feeds the ticks it refuses and changes nothing. It does NOT wipe state the way `ClearBindings` does: a held key makes no phantom edge
across the swap, and an action the new map lacks loses its held flag and pending edges.

**What the game's own code added is not the player's** (`Input::CodeBoundMap`, `StickSetByCode`, `ApplyMapKeepingBinds`). Every `Bind*` call
is idempotent (a source the name already has is not added again: on an axis two copies of a key pair add up before the clamp) and the ones
that really added a source are remembered as the code's, as is a stick `SetStickProcessing` set; the defaults `LoadDefaultBindings` binds are the engine's
and are not. `ApplyMap` keeps a remembered source only while the new tables still hold it and a stick's mark only while the map hands the same value
back. `SaveControlOverrides` writes the live bindings minus those (`playersControls`), because a start adds them again and the file would bind them
twice and grow by them every session until a binding passed 32 sources and every later save was refused; `ResetControlOverrides` applies the authored
map through `ApplyMapKeepingBinds`, which binds the code's sources again afterwards. The file itself is read strictly: a key said twice in one object
(`Json::ParseStrict`), a name with a control character (`InputMap::IsPlainName`: the recording writes `action <name>` as the rest of a line) and a
text past `InputMap::kMaxTextBytes` (8 MiB) are refused.

**What a map is not**: it is in no scene, no recording and no hash. A recording stores the RESOLVED action and axis values by name, so a
replay survives a rebind of the controls, and a replay of an old recording under a map that renamed an action reads that action as
never pressed (the recording's own names are what it asks for). The manifest's `InputMap` key (a path, empty for none) names the map a
packaged game starts with: `ApplyStartupInputMap`, called right after `LoadDefaultBindings` in `SupersonicApp` and `SimulationHost` and
before any layer attaches, so a game's own `Bind*` calls still add on top. A file that cannot be read leaves the defaults and logs why;
a packaged game that names none gets none, and the editor and a headless run of a scene (not a packaged game) apply the shipped default
map, which the test holds equal to the defaults. The packager copies `assets/input`.

**Rebinding, and the player's file.** A controls screen listens for the control the player presses: `Input::BeginListening(filter)`
arms, `PollListened(out)` returns the first key, mouse button, pad button or pad axis that goes down AFTER arming, once (whatever was
held at arming is ignored until it is let go: the Enter that opened the screen is not the answer; a stick counts at half deflection on
its PROCESSED value, so a resting drift does not and a pushed-left stick answers as an axis with a negative threshold; Escape disarms
without an answer), and `Conflicts(source, exceptName)` lists the actions and axes already using a physical input (a pure function of
a map: `InputMap::Conflicts`). These read the LIVE devices, so like the pad queries of 6d they are frame-level, not on the script
table, and return false while a tick is replayed. The player's changes are a diff: `InputMap::DiffAgainst(base)` is the names whose
sources changed (whole, never patched source by source) and `Overlay(overrides)` puts them back, in
`UserDataDirectory(title) + controls.inputmap`, written with AtomicFile and read after the authored map ONLY by a packaged game whose
manifest names a map (opt-in, so a game that names none reads no file whatever is on the disk). A file that does not read is logged and
ignored whole; the authored map stays. One thing the format cannot say: a stick put back to the engine's default over an authored map
that moved it (no "unset"); a game that needs that writes the value it wants. `PlayerSettings` (8j) can carry the same difference as its `Controls` key, and a game keeps ONE home for it.

**The editor's panel** (`src/editor/InputMapPanel.*`, Window > Input Map, or a double click on a `.inputmap` tile in the content
browser) edits a WORKING COPY of one map file: the running bindings do not move until Apply, and Save goes through `InputMap::Save` (a
copy that would not read back is refused and the file is left whole). A listen button arms `Input::BeginListening` for one source and
the panel puts what was heard into the copy in the form the list wants (`AdoptListenedSource`: an action takes a key, mouse button, pad
button or pad axis as heard; an axis takes a key or a pad button as one SIDE of a pair, and a pad axis with a scale whose sign is the
way the player pushed). Conflicts are drawn through a `ConflictIndex` of the copy (built once per list per frame, linear in the map; `InputMap::Conflicts` answers
the same question one source at a time, and a frame of the lines that asked it for every source of a map at its limits took 29 seconds). The file is watched (`AssetWatcher`): a clean copy
follows an edit made in another program, an edited one is kept and the panel says the disk has moved on. Opening the file the copy is of
shows it again as it is and never discards edits (another file is refused until the copy is saved or reverted: the Revert button is
`Reload`). A listen ends when anything under it moves (`RemoveBinding`, `RemoveSource`, `AddBinding` and a reload cancel it; it remembers
the binding's name and the source it was armed for and binds nothing if either is not where it was), and a mouse button heard while the
pointer is over the panel's own window is a click on its Cancel, Remove or Rebind and re-arms the listen instead of binding. Its "Pads" section is the input debugger: each
slot's two sticks drawn with the live dead zone's ring (a circle for Radial, a square for Axial), the raw dot beside the dot a binding reads, both trigger bars and the
buttons held, all from the frame's snapshot (`ReadStick`, `DescribePadButtonsDown`, `Input::PadAxisValue`; frame level, so a replayed tick does not change them). The model is plain functions
`test_inputmap` runs without a window, with one headless ImGui frame; whether it draws on the real window is `inputmap_panel_host`'s
(`tests/inputmap_panel_host.cpp`, built with the suites and not one).

**Rumble** (`core/PadRumble.*`, `Input::Rumble`, `StopRumble`, `Vibrate`, `PadCanRumble`, `PumpRumble`; `Gamepads::SetMotors` and
`Vibrate`) is an OUTPUT, and that is the whole determinism argument: the calls return nothing, so no tick can learn whether a motor
exists or ran, and a replayed tick that made the same request on a machine with no pad is the same tick (`test_pads` runs a script
that rumbles and vibrates, live and replayed on a machine with no pad, to one `StateHash`). The policy is `PadRumble`, with no clock
and no device of its own: a request replaces the slot's earlier one, is clamped (strength 0 to 1, length at most 10 seconds), counts
its seconds on the FRAME clock from the first frame after it was made and only while the window has focus, and `Advance` reports
only the slots whose command CHANGED, so a stop reaches a pad only if this process had commanded it something (a hidden capture, a
run that never rumbled and the shutdown can never cancel the vibration another program is giving a pad). A command the device
refuses (`SetMotors` returned false: the pad went between the scan and the call) is not lost: `PumpRumble` tells the policy
(`PadRumble::Refused`), which puts what it "sent" back, so the next frame reports the same command again, up to `kMaxAttempts` (5)
times and then lets it go (a pad that refuses everything costs a few calls, not one a frame; a lost stop is the dangerous one, a
motor left running). Windows adds one thing: when the pad that could be driven can no longer be (a second XInput pad appeared) it is
sent one zero command, because the policy forgets a slot that cannot rumble without a stop. `Input` drops a request
for an empty slot or a pad with no motor (`RawPadState::canRumble`), for NaN, while a recorded tick is replayed and while live
devices are ignored. The app calls `Input::PumpRumble` once a frame directly after `InputPolling::Poll` (and once at shutdown, after a
`StopRumble(-1)`), which is the one place the policy and the motors are both in view; the polling layers carry no rumble code and
each backend supplies only `SetMotors` and `Vibrate`. Stopping or pausing play in the editor stops every pad. Which backends have a
motor: Windows through XInput only when exactly one GLFW joystick is an XInput pad and exactly one XInput user index answers (GLFW's
joystick-to-index map is private, so with two XInput pads the engine cannot say which is which and rumbles neither), Android through
the activity's vibrator and the input device's, iOS through `GCController` haptics; Linux and macOS desktop have none. Whether a pad
can shake is `RawPadState::canRumble`, which EVERY backend that fills a pad must set (`test_pads` reads the three backends' sources
for it): Android decides it on the first frame a pad is seen, by a zero-length vibrate on the pad's device, and iOS from
`controller.haptics` (iOS 14+).
Frame-level queries (`PadCanRumble`, `PadDevice`) are for menus and tools and are NOT on the script table.

### 7. Physics

`PhysicsSystem` is stateless — static functions over the registry, like every
other system here. Nothing survives between calls except what lives in
components: `RigidBodyComponent` carries its own velocity, spin and surface
properties, and the step's contacts are returned through an out parameter rather
than kept in a file-static, because a stored contact list would not survive
loading a second scene.

It runs only while playing — or for exactly one tick when the editor single-steps
(Step is a granted tick, 8c) — and not at all while the time-travel debugger is
rewinding, since rewinding restores recorded positions and velocities that the solver
would immediately argue with, nor on a tick under a world hold (8c), which is the
engine's own simulation standing still while the layers tick.

What it collides with can be looked at: `--debug-draw` and the editor's View menu draw
every collider's shape, joint anchors and limits and the last tick's contacts (7n).

### 7a. The fixed step

`SimulationDriver::Simulate` (called once a frame by `SupersonicApp::Run`) accumulates the frame delta and drains it in whole steps:

```
deltaTime = clamp(rawDelta, 0, 0.10)      <- a hitch is not elapsed time
accumulator += deltaTime
while accumulator >= 1/60 and steps < 5:
    PhysicsSystem::Update(registry, 1/60)
    accumulator -= 1/60
if steps == 5: accumulator = 0            <- drop the remainder, do not bank it
```

The accumulator, the cap and the write-off are `TickPacer` (`core/TickPacer.hpp`),
which `SimulationDriver::Simulate` drives (`BeginFrame`, `NextTick`, `EndTick`,
`EndFrame`); the clamp above is upstream of it, and the tick's body is that function
(`core/SimulationDriver.hpp`, HU17 C3: the block that used to sit inline in `Run`,
moved with its twenty named steps and both of its `break`s, which `Run` calls once a
frame, inside the editor's two gates). It was four statements
inline, and its only other existence was copies in two test suites; the old loop is
now kept verbatim in `tests/test_timecontrol.cpp` as the oracle the class is held to
bit for bit. The clamp and the arithmetic around it (the elapsed time cast to float
after the subtraction, the fixed step of `--fixed-step`, the time the clamp throws
away) are `ComputeFrameDelta` (`core/FrameTiming.hpp`, HU17 C2), a pure function of
two clock readings and the authored step that `Run` calls once a frame. Its answer
has three fields: `rawDelta`, the elapsed time as measured, which the clamp works on
inside the function and which `Run` hands, the same value, to the perf sample and to
the dynamic resolution (the earlier reading is replaced right after the call, so
no site can work it out again); `deltaTime`, what the simulation is fed; and
`clampedAway`, the time the clamp threw away. It is held bit for bit against the old
statements in `tests/test_simdriver.cpp` (`LegacyFrameDelta`). The free-running
branch (no `--fixed-step`) is taken by four launches of `tools/check.sh validation`,
which look at nothing it computes, and by no pin, replay, trace, picture or speed
run (every one of those is `--fixed-step`), so `Run`'s call of the function is held
by a source-text case.

The step is 1/60 s unless the scene says otherwise (below), and fixed
for the run, so the same scene behaves the same way on a fast machine and a slow
one. Two separate guards protect it, and both discard time on purpose:

- **The frame delta is clamped to 100 ms before it reaches the accumulator.**
  Dragging the title bar on Win32 blocks `glfwPollEvents` inside the modal
  move/size loop, which used to hand physics a two-second delta that it then
  faithfully tried to simulate.
- **At most five steps run per frame, and hitting that cap zeroes the
  accumulator** rather than carrying the remainder into the next frame. Banking
  it is the spiral where a machine that cannot keep up spends longer in the
  solver each frame than it did the frame before. A machine that cannot keep up
  therefore runs in slow motion instead, and simulated time and wall-clock time
  genuinely diverge under load.

**The solver's step is a setting of the scene** (S32): `PhysicsSettings::solver.stepHz`,
60 unless a scene's Physics block says `StepHz`, held to 15..480. A game tick runs
`SolverSettings::Substeps(tick)` solver steps: the tick over `1 / stepHz`, rounded to
the nearest whole number, never fewer than one and never more than 1024, each of
`tick / count` seconds (a tick that is not a length, NaN or zero, is the default tick,
and a rate that is not a number is 60). It is computed in `SimulationDriver::Simulate`,
EVERY TICK, right before the solver (the tick's length is read once a frame, the rate
is not: a rate that game code assigns from inside a tick applies from the next TICK,
whatever number of ticks the frame holds; read once a frame it would have been the
next frame's, and a replay, which records ticks and not frames, at another cadence
would have diverged), so the windowed app and the headless host
both apply it; a driver that calls `PhysicsSystem::Update` itself (a game's own test
driver) chooses its own step and never sees it. **The count is rounded, so the rate
asked for is not always the rate that runs**: 90 Hz under a 60 Hz tick is two steps of
1/120 s, which is 120 Hz, and a rate below the tick's own is the tick's own, one step
(a world that never moves is not a setting). The Inspector shows the rate that
results. At the defaults the arithmetic is the expression the app computed before
there was a setting, to the bit (`test_physics` compares them for ten ticks), so a
scene that says nothing steps exactly as it did. This is the deliberate answer to
the warning in `SimulationDriver::Simulate`'s own comment on the substep count, that a
solver rate under the game's control "would be a very quiet way to make every
collision in a project feel different": it is quiet no longer,
because a non-default rate is in the scene file, in the state hash and so at the first
checkpoint of any replay recorded under another one, and in the Inspector's title.

`Update` clears the contact vector it is handed, so the tick appends each step's
contacts into a per-tick list and the frame's ticks into a frame-wide one: the editor is
shown the frame's contacts rather than the last step's, and reports the count and how
many of them were triggers. The per-tick list is also what `ContactTracker` turns into
Enter, Stay and Exit for layers and scripts (7k). `Update` takes a second list, the
pairs the solver saw coming (`outApproaching`: apart, and inside this step's reach), which the tick accumulates over its
substeps and hands to the tracker beside the contacts; it never reaches the editor's
count or the debug view.

### 7b. What one step does

```
for each non-kinematic RigidBodyComponent:
    wake it if it was moved or given a velocity from outside
    sleep it if it has been below the sleep thresholds for long enough
    gravity (times the body's gravityScale), linear damping, angular damping
    the body's speed limits, after the locks                      (*) (after the solve, for a flagged body)
    integrate rotation as a quaternion, write it back as Euler    (*)
    position += worldToLocal * (velocity * dt)                    (*)
    resolve against the world ground plane, if the scene has one
gather every collider into world-space bodies and proxies
sweep and prune  ->  candidate pairs
for each pair: narrowphase -> a manifold of up to four points
               wake either side if the other can disturb it
               positional correction, once, at the centroid
               one velocity constraint per contact point
build the joint list, including bodies that have no collider at all
jointIterations (4) sweeps of joint positional correction, re-reading as it goes
velocityIterations (8) passes over every constraint: normal impulse, then
                                    friction, then every joint
(*) for a body with integrateAfterSolve, the two lines marked wait until here,
    and run on the velocity and spin the passes left it
check which joints broke
```

Sleeping is decided during integration rather than after the solve, and the
velocity it judges is therefore the one the *previous* step settled on. That is
the right question to ask, and it is also the only place the decision can live:
`Update` returns early when there is nothing to solve (no constraint and no
joint), and a lone body resting on the world plane is exactly the case that has
to be able to sleep.

**A body can have its own gravity and speed limits (S2).** `RigidBodyComponent::gravityScale` multiplies the scene's gravity for one body (0.5 floats, 0 hovers, a negative one rises,
3 is a fast fall), `maxFallSpeed` holds the component of its velocity ALONG the scene's gravity (a rising body is not held, and with no gravity there is no fall), and `maxLinearSpeed`
holds the length of the vector, in that order, after gravity and the axis locks and before the body is moved; a body that integrates after the solve is clamped on the velocity the
solve left it, Box2D's order, and not before. All three are opt-in and arithmetic-free at their defaults: the gravity line is `if (gravityScale != 1.0f)` around the old statement,
the clamps run only for a body that set a limit, and the three are written to a scene file and folded into the state hash only when one is not its default (so `kCanonical`, the eleven
replay pins and `physics_bench` are unmoved). **A stronger pull needs larger rest thresholds**, or the body hops in place for ever: a body at rest on a floor is pressed into it by
`gravityScale x g x dt` a step (0.49 m/s at a scale of 3 and 60 Hz), which is past the bounce threshold `max(restVelocity, 2 |g| dt)` (0.327 m/s) for any scale above 2, restitution then applies
on every step, and a bounce of 0.3 of it (0.147 m/s) is over the 0.05 m/s sleep speed. So the larger `gravityScale` of the pair, when it is above 1, multiplies the bounce threshold, and the
ground plane's rest speed with it (`testAGravityScaledBodyComesToRestAndSleeps`); a scale of 1 or less executes no multiply. A body that is moved by code does not read any of this: a
kinematic body is neither pulled nor clamped.

**A body can ask to be moved after the solve.** The order above - move, then
solve - is the engine's for every body, and it is not Box2D's, which solves the
velocity first and moves by what the solve left. The difference is not a
rounding: the engine's contact acts one step late, because the body has already
been moved by the velocity it brought into the step when the solver takes the
approach out of it, and the coarser the step the more that costs. How much it
costs depends on the scene, and it was measured in a game rather than by the
engine's own tests: Magic Portals' 30 u rolling stone, off a 14 degree prism, at
that game's 1/30 s step, creeps at 0.28 u a frame where the original (Box2D)
gives 1.05, and at 1.00 with its body moved after the solve. A 0.5 m ball on the
same slope in the engine's tests rolls as far either way (0.0002 m apart in a
second at 1/30 s), so the size of the effect is something to measure in the scene
that needs it, not a constant of the engine; why this ball shows none is not
isolated.
`RigidBodyComponent::integrateAfterSolve` (`IntegrateAfterSolve` in a scene file)
is the opt-in for one body. It is `false` by default, and written to a file only
when it is `true`, so no scene on disk and no body that leaves it alone changes by
a bit; `tests/test_determinism.cpp` records the state hashes of two scripted
worlds - contacts, joints, sleepers, a platform, a parented child, the ground
plane - from before the field existed and asserts them unchanged. Those hashes
were recorded on MSVC; `kCanonical` alone was also checked on GCC, so run
`test_determinism` on Linux before the pin moves anywhere that builds there. A
reader of an older engine ignores the key (the RigidBody reader looks up only the
keys it knows, and nothing refuses an unknown one), so a scene written with the
flag loads there without error and the body keeps the engine's order.

A flagged body still gets its gravity, damping and axis locks in the integrate
loop, where it always did. What waits is its rotation and its position: they go
on a list that lives for the call, and are applied once, where the step ends -
after the eight passes and before the joints are checked for breaking, or on the
early return when there is nothing to solve, because a body that touches nothing
and hangs from nothing must still be moved by its velocity (and moves, in that
case, by exactly the arithmetic it would have unflagged). The rotation is the
same function the integrate loop calls (`advanceRotation`), and the move is
converted through the parent's basis as the integrate loop saw it. There is no
other state and no knob.

What it leaves alone, and what it does not mean:

- **The ground plane.** Under `hasGroundPlane` the flag is ignored (§7i): the
  plane is resolved inside the integrate loop against the position just written.
- **Kinematic and sleeping bodies.** A kinematic body is moved by code and the
  integrate loop skips it; a sleeping body is skipped too, so it is never on the
  list. One woken by an impact in the pair loop has already been passed by the
  integrate loop and is moved from the next step, flagged or not.
- **The other side of a contact.** A pair is found from where each body stands
  when the solve begins: the flagged one has not moved yet and the unflagged
  one has. A pair that should behave as Box2D's wants the flag on both bodies;
  a mixed pair is legal, holds, and is neither order.
- **What the step reports.** The contacts a step returns, and the joint position
  correction that precedes the solve, see a flagged body where the step began.
  A joint holds a flagged body by the velocity it leaves, then the move: the
  rope's error at the end of a step is the one that velocity constraint left,
  and the next step's position correction takes it out.

Velocity is world space; `TransformComponent::position` is local to the parent.
Every write of a world-space displacement therefore goes through the inverse of
the parent's basis, or a parented body drifts along its parent's axes instead of
falling straight down. The parent's world matrix comes from the
`WorldTransformComponent` cache that `TransformSystem` fills once per frame, so a
moving parent's matrix does not change between the steps of a single frame —
cheaper than re-resolving the hierarchy per step, and invisible at 60 Hz.

Damping is `pow(1 - damping, dt)`, not a per-step multiplier: a fixed multiplier
damps twice as hard at 120 Hz as at 60 Hz, so the same scene would settle
differently on a faster machine. Rotation is integrated by building a quaternion
from the angular velocity and composing it, then converting back to the Euler
triple the transform stores. Adding angular velocity into Euler angles directly
is only correct for spin about one axis at a time, and a body tumbling about two
at once wanders off in a way that looks like the physics is broken.

| Setting | Default | Meaning |
|---|---|---|
| Solver step, `solver.stepHz` | 60 Hz (1/60 s) | one `PhysicsSystem::Update`; the tick is shared out in whole steps (§7a), 15..480 |
| Ticks per frame | 5 max (`ceil(5 * scale)` under a time scale) | past this, time is dropped; frame policy, not a setting |
| Gravity | −9.81 on Y | per scene, and per body via `useGravity` |
| Ground plane | off | per scene, and no entity represents it |
| Velocity iterations, `solver.velocityIterations` | 8 | passes of the velocity solve over every contact; 1..64 |
| Joint iterations, `solver.jointIterations` | 4 | sweeps of the joint position pass; 1..64 |
| Penetration slop, `solver.slop` | 0.005 m | overlap left uncorrected: a resting body sits about this deep |
| Correction factor, `solver.correction` | 0.8 | fraction of the rest removed per step; 0..1 |
| Rest velocity, `solver.restVelocity` | 0.1 m/s | an approach slower than this, **or than twice what gravity adds in a step (`2·|g|·dt`), whichever is larger**, is not a bounce: restitution is zeroed (§7e). It also stops a body that lands on the world ground plane |
| Bounce burial, `solver.bounceBurial` | 0.15 m | how far a bouncing body may go into what it meets in the one step that carries it there; a pair closing inside it is left alone and bounces at the touch, not before (§7e) |
| Sleep, `solver.sleepLinearVelocity`, `sleepAngularVelocity`, `sleepTime` | 0.05 m/s, 0.05 rad/s, 0.5 s | below both for this long and a body sleeps (§7j) |
| Wake distance, `solver.sleepWakeDistance` | 1e-4 m | how far a sleeper may be moved by something else before it wakes (§7j) |
| Default material, `solver.defaultFriction`, `defaultRestitution` | 0.4, 0.3 | a collider with no rigid body and no `PhysicsMaterialComponent`; the combine rules (§7e) clamp restitution to 0..0.99 and friction to 0..4 whatever is set here |

Slop and the 0.8 factor exist together: correcting overlap to exactly zero makes
resting stacks vibrate, because floating-point error re-creates the overlap on
the next step and the correction fires again forever.

**None of the rows is a constant any more** (S32; before it only gravity and the
ground plane were, and the rest were file-static numbers in `PhysicsSystem.cpp`).
`PhysicsSettings`, held in the registry's **context** because there is exactly one
per scene and no entity owns it, carries gravity as a vector, the ground plane as a
switch and a height, the two opt-in switches (`StableContactOrder` and `SortedContactExits`, which README.md's cross-platform notes explain) and, in a nested plain block
`PhysicsSettings::solver` (`SolverSettings`, 52 bytes, no allocation), every row
above that has a `solver.` name. `Update` reads it if it is there and uses these
defaults if it is not, so a scene that has never heard of it behaves as the table
says, to the bit. Each field's header comment says what it is, in what unit and
what scale of world it assumes: **the lengths (slop, burial, wake distance) are
metres and assume a world at the size of a person and a crate**, and the engine does
not rescale them for a game that is not.

The settings arrive from three places that do not agree about what a safe value is,
so they are made safe where they are USED and where they are READ, not once: a scene
file (a hand-edited zero, a string where a number belongs, `1e999`), game code (a game
that assigns a whole fresh `PhysicsSettings` every tick overwrites the block with
its defaults, which is the same as having set none, and discards anything a scene
authored) and the Inspector, which edits the object in the context in place, through
zero. `SolverSettings::Sanitised()` holds counts to 1..64, lengths, times and speeds
to zero or more (a -0 is +0), the correction to 0..1, the step rate to 15..480 and
sends any value that is not a finite number back to its own default; `Update` takes
that copy once a step and reads nothing else, the scene writer and reader and the
state hash see the sanitised value too, and what is stored, saved and hashed is
therefore what was used. A scene file carries a key (`VelocityIterations`,
`JointIterations`, `Slop`, `Correction`, `RestVelocity`, `BounceBurial`,
`SleepLinearVelocity`, `SleepAngularVelocity`, `SleepTime`, `SleepWakeDistance`,
`DefaultFriction`, `DefaultRestitution`, `StepHz`) **only when its value is not the
default**, at `max_digits10` so a tuned value survives a save (the Gravity keys keep
their six digits, so no scene's text moves), and one warning is logged per load when
sanitising changed a value read from a file. The state hash folds the block only
when it is not the defaults (one marker byte, then each field in declaration order),
so every existing recording, `kCanonical` and the pinned replays are what they were
and a replay recorded under one setting and played under another fails at its first
checkpoint. Settings are scene data and are **not in the replay file**: a replay is
valid against the scene it names.

Not settings, on purpose: the slide-axis epsilon (`kSlideAxisSpeed`, 1e-3: a numeric
epsilon), the factor 2 in the rest threshold (part of the formula), the restitution
clamp 0.99 and the friction clamp 4 in the combine rules, and the frame policy (five
ticks a frame, the 0.10 s clamp). The Inspector's **World Physics** section has a
**Solver** group (closed by default; its title counts the rows that are not the
defaults, each non-default row is marked, each has a Reset, bounce burial, wake
distance and the step rate are under an Advanced fold) and one read-only line: the
game's tick, the solver steps in it and the rate they make. The game's tick itself
(`Simulation.TickRate`) is not edited there. An edit made while playing is live
tuning: Stop restores the scene's, and it is never recorded.

### 7c. Broadphase: sweep and prune on one fixed axis

Proxies are sorted by their minimum X and scanned forward, breaking out of the
inner loop as soon as the next proxy starts past the current one's end. Y and Z
are then tested as ordinary interval overlaps. That turns the all-pairs test into
a sort plus the overlaps that actually exist.

The axis is X, always. Nothing measures which axis separates the scene best, so a
scene stacked vertically — every proxy sharing the same X interval — prunes
nothing and degenerates to the O(n²) test it was meant to replace. A room laid
out along X is fine; a tower is not.

Pairs where both sides have zero inverse mass are skipped: two immovable things
may overlap all they like. Zero inverse mass means no `RigidBodyComponent` at all
(which is how level geometry participates as an obstacle without being
simulated), `isKinematic`, or a non-positive mass.

The sort reorders the proxy vector in place, so a pair's indices refer to sorted
positions. `Proxy::index` carries the way back to the body list, which would
otherwise be a search.

### 7d. Narrowphase

Every collider is reduced at gather time to **two** descriptions, because the two
halves of the step want different things. `worldBounds` gives the world
axis-aligned box — the centre through the matrix, the extent through the absolute
value of its basis — and that is what the broadphase sorts and sweeps, because a
broadphase wants a conservative bound that is cheap to compare. The narrowphase
gets the box in its **own** frame: the three columns of the world matrix,
normalised, as its axes, with the length of each column taken out into that
axis's half extent, so a scaled crate collides at its scaled size. A sphere
collapses its three **scaled** half extents to the largest, so a non-uniformly
scaled sphere still becomes the sphere that contains it, and a capsule collapses
its two lateral scales the same way while keeping its own axis.

The word *scaled* there is load-bearing and used not to be. A sphere's radius was
read from the world axis-aligned box, which for a rotated transform is not the
sphere: `worldBounds` sums the three scaled axes' contributions to each world
axis, giving 1.41 times the radius at forty-five degrees about one axis and up to
1.73 in general. A sphere is the same shape whichever way it is turned, so the
radius has to come from the scale alone. Nothing caught it for as long as nothing
rolled — a ball dropped straight onto a box lands with its orientation still
exactly identity — and the failure needs rotation that keeps changing: put a ball
on a hill and it grows a fraction of a millimetre every step, hovering higher and
higher above the ground, without limit.

Three places read that bound and all three had it: the narrowphase gather, the
world ground plane, and the shape list the queries are built from. The last is
worth naming separately, because the box path beside it uses its world AABB
**deliberately** and says so - a query over-reports rather than misses, which is
the right direction for "what am I looking at". A sphere's rotation-dependence is
not conservatism of that kind. It is the same object being a different size
depending on which way it happens to be facing.

There are five collider shapes. A convex hull has its own section below and
its own file, because the box path here is written around three axes and four
corners per face and none of that generalises; an oriented box, however, IS the
unit cube hull with its extents on the basis, so box-against-hull is the hull
path rather than a fifth pair test.

Among the other four there are **four** pair tests rather than ten,
because a sphere is a capsule whose segment has no length. Writing sphere-against-sphere separately
would be a second implementation of the same arithmetic with its own edge cases,
and it was: the old one had no speculative margin, so two fast spheres passed
through each other while a sphere and a box did not.

| Pair | Test | Exactness |
|---|---|---|
| round / round | nearest points between the two axis segments, against the sum of radii | exact; covers sphere/sphere, sphere/capsule and capsule/capsule |
| box / round | nearest point between the segment and the box, then the round case against that | exact |
| box / box | separating axis theorem over fifteen axes, then Sutherland–Hodgman clipping of the incident face against the reference face | exact, and up to four contact points |
| heightfield / anything | nearest point on each cell triangle the shape's bounds overlap, with a face-versus-edge rule per query point | exact for the surface; see below for what a box and a capsule each approximate |
| tilemap / anything (S35, 7q) | the pair above for each non-empty cell under the shape's bounds (a cell is a box or a 45 degree prism), a seam rule on each contact, and at most four contacts that spread across the run | exact per cell; a hull against a map is the hull, not the box that holds it |

The fifteen axes are the six face normals — three per box — and the nine
cross products of one box's edge directions with the other's. The face axes alone
find every overlap where a face is involved and miss the edge-on-edge case
entirely, which is a plank resting on the corner of another plank passing through
it.

Three details in there are load-bearing, and each fails silently rather than
loudly if it is wrong:

- **Parallel axes.** The cross product of two parallel edge directions is the
  zero vector, and normalising it is a NaN. Every comparison against a NaN is
  false, so the axis reports *no overlap* and two axis-aligned boxes sitting
  inside one another are declared not to be touching. Degenerate axes are
  skipped instead, on a squared-length test against `kParallelEpsilon`; a
  genuinely parallel pair is always covered by the face axes anyway.
- **Near-ties between a face axis and an edge axis.** Two axes within
  floating-point noise of each other flip between steps, and the contact normal
  flips with them, which reads as a stack that shivers. An edge axis has to beat
  the best face axis by `kFaceBias` (1.02) before it is taken - by 2% whichever
  way the shapes are: the handicap multiplies an overlap and DIVIDES a gap.
  It used to multiply both, which made a gap wider and handed the tie to the
  edge exactly when the shapes were apart. Apart, an edge axis of two level
  boxes points where the face axis does (x crossed with z is y), so a crate
  coming in to land was caught by one edge-edge point instead of its face and
  was turned by the catch; locked to a plane, the kicks added up to a crate
  tipping 0.44 rad on a sinking platform (the Magic Portals spike). The hull
  path has the same contest and the same fix.
- **The clip.** Sutherland–Hodgman decides whether an edge crosses the plane by
  comparing the *signs* of the two endpoint distances, not the sign of their
  product: two distances small enough that their product underflows to zero lose
  the crossing, and the clipped face comes out missing a corner.

Sphere-against-box is solved by calling the box-against-sphere routine with the
arguments swapped and negating the normal, so there is one implementation rather
than two that can disagree.

Every pair test takes a **speculative margin**: how far apart the pair may be
and still report a contact, with a negative penetration standing for the size of
the gap. It is passed as the distance the two bodies travel this step, which is
what lets the solver stop a fast body on the surface instead of letting it pass
through. See the departures list for what that buys and what it does not.

**The capsule and the box.** Finding the nearest point between a segment and a
box by solving for the segment parameter directly is a case analysis over six
faces, twelve edges and eight corners, which is where a shape test of this kind
usually goes wrong. Instead the segment is taken into the box's frame and the two
sets are alternately projected onto each other — clamp a point onto the box, find
the nearest point on the segment to that, clamp again. Each step can only reduce
the distance between two convex sets, so it converges, and eight passes is well
past where the answer stops changing. The result is then handed to the
sphere-against-box test, so there is one piece of code deciding which face a
corner belongs to.

The tempting shortcut — testing only the capsule's two end spheres — is wrong for
exactly the arrangement a bridge is: a capsule lying across a narrow pillar it
does not touch at either end.

A capsule against a box returns a **manifold**, for the same reason box-against-
box does. A capsule lying ALONG a surface touches it in a line, and one contact
under its middle leaves it free to rock end over end about that point with
nothing anywhere else to resist: measured at about a radian per second still, ten
seconds after a nudge. So when the axis is within sixty degrees of the surface,
both ends are tested as well and kept if they hold up — both have to produce a
contact of their own, and both normals have to agree with the one the middle
found, or a capsule wedged into a corner would be pushed along the average of two
faces, into neither and out of the corner sideways. A capsule standing on a cap,
or leaning, still gets one point, because one is all it has.

**The heightfield.** Terrain is not a box and approximating it with a stack of
them takes thousands, each of which the broadphase has to sort every step. It is
worth a shape of its own because it is a **function**: `y = h(x, z)`, no
overhangs, so for any point there is exactly one cell beneath it, no triangle is
ever hidden behind another, and the cells a shape can touch are an index range
rather than a search. A general triangle-mesh collider has to build an
acceleration structure to reach the same answer.

What the function does *not* give away is the seam problem, and the obvious loop
gets it wrong on **flat** ground. A sphere over one triangle is also within reach
of its neighbour, whose nearest point is the shared edge — so the neighbour
reports a second contact whose normal leans sideways out of a surface that is not
bent at all, and a ball rolling across a field is shoved at every cell boundary
it crosses. Every mesh collider in existence carries a pile of internal-edge
filtering to undo this.

A heightfield does not need any of it, because it can tell the two cases apart
directly. A contact is a **face** contact when the nearest point is the
perpendicular foot and an **edge** contact otherwise. An edge contact is only
ever real where the surface creases upwards — the crest of a ridge, the rim of
the grid — and in exactly those places there is no face contact to be had. So per
query point: if it has a face contact, its edge contacts are the artefact and are
dropped; if it has none, they are the only thing holding it up and are kept. Per
*point*, not per manifold, because a capsule with one cap on flat ground and the
other on a ridge needs both kinds at once.

Two more rules earn their place:

- **Duplicates.** A sphere sitting exactly over a grid vertex is nearest to that
  one point on all six triangles that meet there. Contacts within a hundredth of
  a millimetre are merged, or the solver gets six copies of one contact and six
  times the impulse — so a body would bounce harder landing on a seam than a
  hand's width to either side of it, which is a physical difference between two
  places that are geometrically identical.
- **Thickness.** The solid extends a stated distance *below* the surface. A body
  that has ended up under the terrain — spawned there, dragged there by a gizmo,
  put there by a script — is pushed straight up out of the top rather than
  sideways by whichever cell it happens to be nearest, and past that depth it is
  through and falls. Without a bottom the surface is one-sided, which is the
  failure mode of every thin collider.

A capsule is its two end spheres, which is what the capsule-against-box path
already documents doing and is right for the shape's purpose: a character stands
on its lower cap. The limitation is stated rather than solved — a capsule lying
horizontally across a ridge that touches neither end rests on nothing.

A box is its eight corners against the surface **and** the surface's vertices
against the box. Corners alone is the usual shortcut and it is wrong in a way
that is easy to miss: a crate wider than a cell straddling a bump has none of its
corners under the ground and the bump straight through its floor.

The collider and the visible mesh are the same surface *by construction*, not by
agreement: `TerrainGenerator::SampleHeight` is the one expression both go
through, and the suite asserts that every one of the 4096 collider vertices
equals the mesh vertex bit for bit. A tolerance there would hide exactly the
drift the shared function exists to stop. The queries — `Raycast`,
`OverlapSphere`, `IsGrounded` — march the grid rather than testing its bounding
box, which is not a detail: the bounds of a landscape are the sky above it, so a
bounding-box answer is a character reporting that it is standing on the ground
while it falls past a mountain.

**A heightmap is another way to make the same grid (S25).** `HeightfieldColliderComponent::sourcePath`, empty by default, names a file
(`core/HeightmapImage.hpp`: a 16-bit or 8-bit grayscale PNG read by the engine's own `stb_image`, or a raw little-endian 16-bit file read at
the collider's `Width` and `Depth`, which its length must equal exactly), and `HeightfieldCache::Get` builds the grid from the file's heights
instead of from `SampleHeight`. `PhysicsSystem` is not told: it asks the cache for a `Heightfield` as it always did, so every contact, ray and
cast reads the one array. A file is decoded once, lazily, at the first step that asks for it (the hull cache's rule, so a scene load is not
where a 2049 x 2049 picture is read), kept as a picture under its path (and a raw file's size) and as a grid under the scale and thickness
built from it (so a slider over the height scale re-multiplies and never decodes again); a file that cannot be read is cached as the failure and
said once with its name; `Invalidate(path)`, called by the asset watcher's reload dispatch (`AssetReload::Targets::InvalidateHeightmap`), forgets
a picture and every grid built from it. `Trim`, at the top of the solver's step, lets the grids the step before did not ask for go once there are 32 of them or more than 128 MiB of heights (the ones it
asked for stay however far over that leaves the cache: the budget is a ceiling for what nobody uses, not a limit on a working set, which a scene over it pays for in
memory and not in a rebuild of every grid on every step), and the pictures past 8 (the ones the step before did not ask for first). The editor's own readers, the
mesh sync and the inspector's summary, run on every frame in edit mode, where nothing Trims: they use `Read`, which hands back a grid the cache holds and otherwise
makes one into a scratch grid and keeps nothing, and the summary reads the picture and never a grid, so dragging a Height Scale slider for a minute leaves the
cache as it found it. The debug view (`DebugDraw`) looks at every terrain once a frame and is no step of the solver's either: it asks through `View`, which returns a grid
the cache holds without stamping it and otherwise keeps it in a set of the view's own, so an unchanged terrain is not rebuilt each frame, and `TrimViews`, under the same
caps and its own recency, is the only thing that drops from that set. `TrimViews` also lets go, past 8 pictures, of the ones nobody at all (the solver, the state hash, a
reader, the view) asked for in the last two view passes, since in edit mode no `Trim` does; two passes, because a frame can have both the debug view's and the Collider tool's.
A Height Scale or Thickness that is not a number is refused before any read and said once, with the file's name.
A file is held to what it says before it is trusted: a raw file's length is compared with 2 x Width x Depth from its size, and a file of the wrong length is
refused without one byte of it read (a 200 MB file named `.r16` costs no memory); a PNG's pixel data is walked by chunk, its scanline bytes computed from
its header (the depth, the colour type, Adam7 or not), and inflated ONCE into a buffer of that size plus a slack of 4 KiB or 1/32 (whichever is larger),
so a stream that inflates to more than its header describes is refused at that bound and not at the 8192 x 8192 caps, and a stream too short for its
header is refused saying how many bytes the header needs; the picture is then decoded by `stb_image` as before, which is one more inflate of a
legitimate file and the whole price of the bound. It is not small for a picture that really is compressed: the 1025 x 1025 PNG `tools/make_heightmap.py` writes is stored blocks and costs 0.15 ms
(`Load` of it 6.5 ms, of the raw file 5.2 ms), but the same pixels deflated at zlib level 6 cost 18.7 ms at 1025 x 1025 and 73.6 ms at 2049 x 2049 (a `Load` of 154 ms in all), measured on the cloud
box with another job running. Reading the pixels once, by unfiltering the engine's own inflate, would remove the second inflate and is not done; V5 of the S25 hand-off has a laptop measure it. An iPhone-optimised PNG (a `CgBI`
chunk) is refused by that name.
A conversion from a sample to a height is ONE expression, `Heightmap::HeightOf`, in double and rounded once, so white is exactly the height scale
in an 8-bit and a 16-bit file alike and the bits are the same on every platform (`tools/terrain_ref.py` transcribes it and the suite pins it).

**In the hash.** `StateHash::Compute` folds, for an entity whose heightfield collider names a source, a domain word, whether the file decoded and
the content hash of what it decoded to (FNV-1a 64 over the size, the white and every sample, computed once at the decode: never the path and never
whether a picture happens to be resident). It is folded in the main hash and not behind an opt-in contributor, because an opt-in term would not catch
a changed file in a game that never registered it; a world with no source anywhere folds nothing more, so no recorded value of an existing scene moves.
A recording made over one heightmap therefore diverges at tick 0 when replayed over another, over none, or over a file of another size, and not at
the first contact that happens to disagree. What it does not hold: a file edited between a recording and its replay is a different world and says so;
a file edited while the engine runs is read again by the watcher's invalidation at the next step. The watcher is on in a packaged game too (`GameManifest::assetWatching`
defaults to true, a `Standard` row of `AssetRefs`), so a game whose files can change under it reads the new grid at whatever frame the watcher noticed the edit, which a
recording does not hold: a replay that crosses an edit diverges at the next checkpoint (the hull cache has the same property). A game that ships its files read-only
sets `assetWatching = false` in its main, and then a file is read once.

**The mesh is baked from the collider's grid.** `HeightmapTerrainSystem` (`core/HeightmapTerrainSystem.hpp`) draws an entity whose
`MeshComponent::primitiveType` is `Heightmap` and which has the collider: `Bake` turns the `Heightfield` into a `MeshData` vertex for vertex
(`Heightfield::VertexAt`, the triangles of `GenerateTerrainMesh`, normals from the central difference of the neighbouring heights, one-sided on an
edge, a texture coordinate over the whole map, white), so the surface drawn and the surface stood on are one array and not two descriptions that
could drift apart. `Sync<Meshes>` follows the tilemap's: one mesh per entity under `heightmap:<index>`, a change key (the file's content hash or the
procedural size, the height scale, the size a raw file is read at, the vertex cap) that decides whether to bake again, `Find`, `Upload` or `Replace`
behind the same id, the invalid mesh id for a terrain that bakes to nothing (no collider, a file that cannot be read, a grid over the cap), the
renderable's mesh id written every frame, switched-off entities skipped, and an entity that stops being a terrain handed back to the resolve loop.
`RenderSystem::SyncResources` calls it after the tilemaps and before the mesh generation is sampled, and its resolve loop has one more
"owned above" branch decided by the same pure `Owns`, because `MeshRegistry::Acquire` has never heard of the primitive and would answer the cube.
One mesh holds at most 1,050,625 vertices (1025 x 1025; a mesh is one draw and its indices are 32 bits): a larger grid is refused with a sentence
and `HeightmapMeshSettings::maxVertices`, a struct a game puts in the registry's context, raises it on purpose. Chunking, levels of detail, splat
layers, sculpting and holes are not built. **The scale is the one thing the mesh and the solver do not share:** `PhysicsSystem` reads the LARGEST axis
of the entity's scale for the whole terrain while the mesh draws all three, so a non-uniform scale is a terrain you see and a terrain you collide
with that disagree; it is warned (the inspector, and the log once per entity: `NonUniformScaleWarning`), documented, and not fixed here (the gather is
`PhysicsSystem.cpp`'s and that file is not touched by this card).

**Segments.** Two of the three things the segment arithmetic has to get right
fail silently. Parallel segments give a zero denominator in the closed-form
solve, and dividing by it is the NaN that makes two parallel capsules lying
against each other report no contact at all; there is no unique nearest pair
then, so any point along the overlap will do. And clamping one segment's
parameter to its own ends moves the nearest point on the *other* segment, so the
first parameter has to be solved again against the clamped one — without that, a
capsule resting past the end of another sits slightly inside it. Both branches of
that second solve are tested, because one of them is always the one nobody tried.

An entity carrying more than one collider is one shape: box, then capsule, then
sphere, then a hull, a heightfield, a tile map and last a triangle mesh (HP11).
Each pass skips an entity a previous one claimed, in the solver and in the
queries alike, or it would be gathered twice and collide with itself.

**Triangle meshes (HP11).** A `MeshColliderComponent` makes a mesh's triangles level
geometry: rooms, stairs, caves, what a hull cannot say. It names a model or a primitive
(or neither, and then it is the entity's own mesh); `MeshColliderCache` welds it
(vertices within 1e-5), records what lies across each edge (ridge, valley, seam,
nothing) and builds a tree by median splits, so two builds are the same bytes and a
query returns triangles in ascending order whatever the tree's shape
(`TriangleMesh`). Spheres, capsules (the whole segment, not the two end spheres),
boxes and hulls are collided with each triangle their box touches, and a contact on
an edge or corner that is not a ridge takes the triangle's own normal, so a body
sliding across a flat floor made of squares does not catch on the lines between them
(`MeshContacts`). A mesh is **one-sided** by default (a shape whose centre is behind a
triangle does not touch it; `doubleSided` changes that), is **static** (no rigid body
moves what it collides, and it wakes nothing), and gathers **last**, so no pair of
other colliders moves. Up to four points per pair, with one depth and normal each:
the speculative allowance is per point for a mesh pair only, so a body in a corner
brakes at each surface by that surface's own gap. Past 262,144 triangles a mesh is
refused and said so once. `MeshColliderCache::lastStep` counts what the last step
walked; a level is not tested whole.

### 7e. Response

Each pair produces a manifold; each manifold produces a positional correction and
a list of velocity constraints; the constraints are then solved together.

**Positional correction**, once per pair, at the centroid of the manifold. The
overlap beyond the slop is shared out by inverse mass, so the heavier body moves
less and an immovable one does not move at all. The cached centres of both bodies
are then updated, because the pairs still to be resolved this step read them —
without that, a body wedged between two others is pushed apart twice and travels
twice as far as it should. It is deliberately not applied per contact point:
pushing out four times would move the body four times as far as the overlap
requires. A speculative pair is skipped entirely, because there is nothing to
push out of.

**One velocity constraint per contact point.** A face resting on a face is up to
four points, and resolving it as one is what leaves a crate balanced on a single
spot inside its own footprint, free to rotate about it. Each constraint stores
the arms from both centres, the effective mass along the normal — including the
angular term for both bodies, because the linear term alone applies an impulse
far too large for a glancing hit near a corner — and a target velocity, computed
**once**, from the velocities as they are before any impulse:

```
restitution   = |approach| < max(restVelocity, 2|g|dt) ? 0 : max(bounceA, bounceB)
allowance     = speculative ? gap / dt : 0
targetVelocity = max(-restitution * approach, -allowance)
```

Restitution is dropped near rest or a settling box jitters forever. The larger of
the two terms wins, so restitution decides when there is a bounce and the
allowance only decides anything when there is not — summing them instead makes
them fight, and a ball that should have rebounded 0.05 units recovers 0.008.
Computing restitution inside the iteration rather than once would feed the solver
its own output, and a resting stack slowly climbs.

**Eight passes over every constraint.** Each pass applies only the *change*
needed to satisfy its contact, and the total per contact is accumulated and
clamped so it can never pull:

```
lambda        = (targetVelocity - approach) / normalMass
previous      = normalImpulse
normalImpulse = max(previous + lambda, 0)
lambda        = normalImpulse - previous
```

Clamping the accumulated impulse rather than each pass's change is the whole
trick. A contact may pull during one pass as long as the total stays a push,
which is what lets a later pass correct an earlier over-correction. Without the
accumulator, eight passes apply eight full impulses and the scene launches;
without the passes, every contact is resolved as though it were the only one in
the world, so the box in the middle of a stack is pushed out of the box below it
and straight into the box above, every step, and the stack sinks and shivers
rather than settling.

**Coulomb friction**, in the same pass, after the normal impulse, along **two
tangent axes that are fixed for the contact's step** - the first is the way the
contact is sliding when the step begins (any direction at right angles to the
normal, chosen from the normal alone, when it is not sliding), the second is at
right angles to both - each with its own **signed** accumulator. The velocity
each axis is solved against is read *after* the normal impulse and at the
contact, spin included — friction acts on the surface speed, which is zero for a
ball rolling without slipping and is the entire reason a ball rolls instead of
sliding. Each accumulator is clamped to plus or minus friction times the
**accumulated** normal impulse, so friction never exceeds what the contact is
actually being pressed together with, and - because the axis does not turn round
when a pass overshoots - a later pass can take back what an earlier one
overshot by. (Until this was written the axis was derived again on every pass
from the sliding direction and the accumulator was one unsigned number: after an
overshoot the new axis was the opposite one, the accumulator was already at its
clamp, and friction could not undo it. A box lying on a floor at a combined
friction of 0.4 to 0.6 was walked sideways for ever at several units a second,
awake; the engine's `test_physics` has the box at rest at every friction a game
uses, and a slide that stops where mu says.)

Both impulses are applied linearly and angularly, at the arm from each body's
centre. That arm is the whole of the difference between a body that slides and
one that turns: an impulse through the centre only pushes, the same impulse
applied at a distance also spins.

| Quantity | Combined as | Why |
|---|---|---|
| Restitution | the larger of the two, clamped to 0.99 | a superball dropped on concrete has to bounce; the smaller or the average would let any dead surface kill every ball that touched it |
| Friction | geometric mean, each side clamped to 4 | a zero on either side takes the result to zero, so ice stays slippery against anything; an average would let a rough floor grip a puck |

Each side's number comes from one place. A rigid body carries its own
`restitution` and `friction`. A collider with no rigid body - level geometry -
takes them from its `PhysicsMaterialComponent`, and from `solver.defaultRestitution` (0.3)
and `solver.defaultFriction` (0.4) when it has none; on an entity with a rigid body the
component is ignored, so the two never compete. Until the component existed
every floor bounced at 0.3 and gripped at 0.4 with no way to say otherwise, and
a port whose original's floors do not bounce could not be matched. Its defaults
are the two constants, so a scene without one steps as it always did.

Inertia is built in the body's **own** axes and rotated into the world by them.
A box about its centre and a solid sphere both have no products of inertia, so
the local tensor stays three floats rather than a matrix, and the rotation is
`R I Rᵀ`. It has to be the same frame the narrowphase uses, or the same object
has two different masses depending on which way it is facing: a 5 × 1 × 1 plank
turned 45° about Y has a bounding box 4.24 across, whose moment about the axis an
impact turns it around is 1.58 against the plank's own 2.17. Taking the tensor
from the bounding box was right while box-box *collided* as its bounding box and
became wrong the moment SAT started colliding the box itself. Tested by running
the same impact twice with the whole scene turned 45° about the gravity axis: the
two spins now come out bit-identical, against a 16% difference before.
A capsule is the one approximation left: its tensor is that of a solid cylinder
of the same radius and total height, which puts the mass of the hemispherical
caps slightly further from the axis than it really is, so a capsule is a few
percent harder to tip end over end than it should be. Wrong in the stable
direction, and next to nothing beside the fact that the shape exists mostly for
characters, which usually freeze rotation anyway. `freezeRotation`,
`isKinematic`, a non-positive mass, a sleeping body and static colliders all
produce a zero tensor, which falls out of the arithmetic as “infinitely hard to
turn” without a branch at every use.

**Per-axis locks** (`lockPosition`, `lockRotation`) are the partial version, in
world axes: a locked axis is one the body neither moves along nor turns about.
The case that asked for them is a 2D game on this 3D solver. The Magic Portals
port locks position z and rotation x and y; unlocked, a resting crate left its
plane by 30 px in a minute (`docs/planning/2026-09-10-magic-portals-spike.md`,
now in the Magic-Portals-Remake repository with the port).

- **Rotation lock:** the inverse inertia with the locked axes projected out,
  P I⁻¹ P, built once where the tensor is.
- **Position lock:** a factor on every linear impulse and positional
  correction, contacts and joints alike. The inverse mass a body presents along
  a direction counts only its free axes.
- **Integration:** zeroes the locked components of both velocities.
- **Joints:** where a lock leaves a row of zeros in an effective mass, the joint
  drops that row rather than the whole constraint.

Two properties are tested:
- a locked axis is held exactly, not nearly;
- a scene with no locks steps bit for bit as it did before. That holds because
  the two places a lock changes the arithmetic, an effective mass and the
  tensor, branch on whether there is one.

A lock holds a body where it is. It does not return the body to a plane it has
already left. Locks apply to dynamic bodies only: a kinematic body is moved by
code, and a static collider not at all.

### 7f. Joints

A constraint holding one body to another, or to a fixed point in the world.
Before this nothing did, so a door, a rope bridge, a ragdoll limb and a
suspension arm all had to be faked by a script writing transforms — which is not
a physical object, it is a body that ignores everything it touches.

The types, from two primitives and two angle limits:

| Type | What it removes | What it is for |
|---|---|---|
| Point | three linear degrees of freedom: the two anchors must coincide | a ragdoll shoulder, a pendulum free to spin as it swings |
| Distance | **one**: the anchors must stay a given distance apart | a rope, a chain link, a pendulum that swings |
| Hinge | Point, plus the two rotational degrees of freedom that are not the axis | a door, a wheel, a lid |
| Cone twist | Point, and it stops the bone leaving a cone about the parent's axis (swing) or turning about itself past a range (twist). A soft limit (`useSpring`) yields like a spring in the velocity pass alone | a shoulder, a hip, a neck: the limbs of a ragdoll (8x) |

The one degree of freedom is what makes Distance a different thing from Point
rather than a weaker one. Everything perpendicular to the line is left
completely alone, and that is what lets a pendulum swing instead of hanging
rigid wherever it was put. A `rope` resists stretching *only*, so the two ends
may drift together freely and are caught when the line goes taut; without that
every chain is a set of rigid rods and a hanging one cannot fold.

**The arithmetic lives in `core/Joints`**, for the reason `CollisionSAT` does:
this is the part where a sign error is a pendulum that gains energy until it
flies apart, and the only practical way to trust a three-by-three effective mass
is to call it with hand-checkable numbers. It has no registry, no components and
no frame — the caller does every lookup and hands over world-space vectors.

The effective mass is `(imA + imB)·I − skew(rA)·IinvA·skew(rA) −
skew(rB)·IinvB·skew(rB)`. The two skew terms are what make an anchor on the
**edge** of a body different from one at its centre; drop them and the joint
drags the body bodily without ever turning it, so a door swings by sliding.

**Both halves, like a contact.** A joint gets a velocity constraint *and* a
direct positional correction, because positions are integrated **before** the
solve — so a velocity change alone can never take out the error the current step
introduced, only the previous one's. Corrected by velocity alone with a
Baumgarte bias `β`, a body hanging under gravity settles at `g·dt²/β`, which at
60Hz with `β = 0.2` is **1.4 cm** below where it belongs: not drift, a steady
state. Moving the bodies as well brings that to `g·dt²(1−k)/k`, about 0.7 mm at
`k = 0.8`.

The position pass sweeps the list **four times**, re-reading each body's
transform at the top of every joint rather than trusting the copy taken when the
list was built. That is the difference between a Jacobi sweep and a Gauss-Seidel
one, and on a chain it is the difference between a rope that hangs at its length
and one that does not: link five has to see where link four has just been *put*.
Measured on a five-link rope at 60Hz, one pass left every link stretched by
three to five per cent; four brings it under half of one.

The angular half of a hinge is *not* corrected positionally. Writing a rotation
back means going through the transform's Euler triple, and there is nothing
pulling a hinge out of alignment the way gravity pulls a rope down every single
step — so it gets a bias term in the velocity solve and that is enough.

**Solved inside the same iteration as the contacts**, not in a loop of its own. A
body hanging from a rope *and* resting on the ground has to satisfy both at
once; solved apart, each undoes the other and the body walks a little further
out of place every step it is held by two things.

Four things that are load-bearing and fail quietly:

- **The other end is written as an index.** An `entt::entity` carries a version
  and is recycled, so persisting the handle reattaches the joint to whatever
  occupies that slot next time the scene loads. `SceneSerializer` writes it the
  way it already writes parent links; `ComponentCodec` carries everything else.
  The consequence is deliberate: a **prefab** with a joint keeps its shape and
  loses its other end when the entity it pointed at is not part of the prefab; a
  tree prefab (section 3d) keeps it when the partner is inside the saved subtree,
  rebuilt inside each instance. The editor's duplicate does the same and, for a
  partner OUTSIDE the subtree, keeps the joint hung from that partner.
- **A hinge needs an axis at each end.** One axis, taken through both bodies,
  compares the door to itself and measures nothing — so it would let it flop in
  any direction while looking exactly like a working hinge.
- **The perpendicular basis picks its reference by the axis's smallest
  component.** A fixed reference gives a zero-length cross product whenever the
  axis is parallel to it, and a hinge about world Y — a door — is the most
  ordinary thing anyone will build.
- **Waking travels across a joint.** A body hanging from something that has just
  been knocked has to wake, or half a chain hangs frozen in mid-air while the
  rest of it swings. An awake but equally *still* neighbour must not count, or
  two settled links hold each other awake forever — the same trap the contact
  path documents.

Two early returns had to go for any of this to run: a pendulum is one collider
on a static anchor, and a bob on a rope may have no collider at all, so “fewer
than two bodies” and “no pairs touching” are ordinary states for a scene that
still has constraints to solve.

**Open, and named rather than implied:** limits (a door that stops at ninety
degrees), motors, a breaking force, and a weld between two dynamic bodies.
Parenting is not a weld — a parented child integrates in its parent's space and
inherits that motion on top of its own. One joint per entity, which is what the
ECS gives and is also the right shape for a rope of N links or a ragdoll bone
held to its parent; a mechanism that genuinely needs two constraints on one body
needs a second entity.

**Limits, motors and breaking.** A hinge angle is measured between two
reference directions, one per body, each derived from that body's own axis by
`PerpendicularTo` and rotating with it. Deriving them from the *world* axes
instead would give directions that wander as the solver nudges the axes, and the
angle — and with it the limit — would wander too. Zero is where the two
coincide, which is an arbitrary configuration rather than a meaningful one, so
the inspector shows the live angle and offers to set the stops around it: these
are authored by reading the number, not by predicting it.

The stop is an **inequality with no velocity bias**, and that is the whole of its
design. A bias asks the solver to reach a return *speed*, and the body keeps that
speed once it is back in range because nothing takes it away again — so the stop
hands out energy. At the full rate a door arriving at six radians a second
crossed its entire range and slammed into the opposite stop; softened to half a
radian a second it still drifted forty-five degrees back off a ninety degree
stop. So the velocity half removes only the speed going *into* the stop, and the
overshoot — bounded by one step's travel — is walked out by **rotating** the body
in the position pass, exactly as the linear half of every joint is walked out by
moving it. Measured: a door shoved at six radians a second now rests at 89.95
degrees with 0.05 left in it.

The angle is an `atan2`, so it reads in (-pi, pi], and a stop may lie past pi: a
game that authors "so far each way from where the hinge rests" gets a window that
runs over pi when the hinge rests near it (Magic Portals' 2-31 seesaw: 1.6251 to
3.1958). The limit is therefore measured on the turn of the circle nearest the
window's middle (`limitAngle`), in the velocity half and in the position pass
alike. Without it a body that crossed pi read about -3.1, 4.7 radians *below* the
lower stop, and the position pass turned it 270 degrees in one step onto the far
stop. A window a turn wide or more has no nearest turn and keeps the plain
reading. The spring's rest angle is not unwrapped the same way: a spring whose
rest angle is within a few degrees of pi wraps.

That rotation only became writable once `TransformComponent::EulerFromRotation`
existed. See below.

The motor is a target speed about the axis with a **capped** impulse. Without the
cap it is infinitely strong and drives whatever is in the way through a wall
rather than stalling against it. The limit is solved *after* the motor, so a
motor driving into its own stop is overruled by the stop rather than fighting it
to a draw.

Breaking compares the impulse a joint applied over the whole step, divided by the
step, against a **force** and a **torque** separately — they are not the same
quantity, and adding their magnitudes would compare metres per second to radians
per second. Checked after every pass rather than inside them, because the first
iteration's over-correction is one the seventh is about to undo. `broken` is
runtime state and is deliberately not serialised: a level whose joints reloaded
already snapped is a level you could only play once.

A **weld** is a point constraint plus all three rotational degrees of freedom,
held by velocity alone: it keeps the relative orientation the two bodies had when
it started acting rather than driving them to one it was told about, because
there is nowhere to store a rest orientation and holding what they have is what
welding two things *means*. With the relative angular velocity driven to zero
every step there is no systematic drift, only the float error of the integration.

A **spring** pulls a hinge toward a rest angle, authored as a frequency in hertz
and a damping ratio rather than as a stiffness and a damping coefficient. That
pair is mass-independent, so the same numbers behave the same on a garden gate
and on a vault door.

The thing it had to avoid is a mistake this engine already made once: a hinge
limit with a velocity bias is a spring that hands out energy, and the door
bounced off its own frame. The difference is where the softness enters. A bias
alone leaves the body moving *away* from rest at a speed proportional to the
error, so it always crosses. Constraint-force mixing divides the impulse and
bleeds the accumulated one, so the constraint relaxes rather than insisting, and
can only ever remove energy. The three numbers the solver multiplies by are
derived on the physics side, because the step is in them:

    a1 = 2*zeta + h*omega    a2 = h*omega*a1    a3 = 1/(1 + a2)

written so gamma is never materialised: `1/(K + gamma)` reduces to
`m_eff * a2 * a3` and `gamma/(K + gamma)` reduces to `a3`. At zero frequency the
guards give (0, 1, 0) and the whole expression collapses to `-Cdot/mass` — the
same expression the motor uses against a zero target — so a joint with no spring
takes the identical float path it took before springs existed.

The guarantee "critically damped never overshoots" holds where the effective
mass is the true one. A door anchored at its **edge** has inertia about the
hinge of `I_cm + m*d^2`, while the spring reads its mass from the axis alone,
which knows nothing about the point constraint holding that edge: measured, the
same spring overshoots 0.036 rad on the door and exactly zero on a body whose
axis runs through its centre of mass. Widening it means solving the hinge as one
coupled system rather than as a point constraint plus an axis constraint.

**Solve order** is an authored integer, low first. Both sweeps are Gauss-Seidel
over one vector, so joint *i* reads what joint *i-1* just wrote — the order was
always the answer, it was simply whatever order the entity pool happened to be
in. A long articulated chain converges far faster root to tip. It is a priority
and deliberately not a dependency graph: cycles are ordinary here (a ragdoll
closed at the hips, a bridge tied at both ends) and a topological sort has no
answer for one, while a sort key always terminates. The sort is stable and runs
once before both sweeps, so joints that share a key keep the order they had —
which is what makes every scene written before the field existed solve as it
did — and the position sweep and the velocity sweep cannot disagree.

### 7g. Convex hulls

The last shape the narrowphase was missing. A ramp with a bevel, a rock, a
wedge, a wing — each is one convex solid, and each had to be approximated by
three or four boxes that never quite fit.

`ConvexHull` builds one from a point cloud by incremental hull: a seed
tetrahedron of four points that actually enclose a volume, then the point
farthest outside the current hull, repeatedly, removing every face it can see
and rebuilding from the horizon. Farthest-first is not an optimisation — it is
what gives the vertex cap a meaning, because stopping early leaves a hull whose
worst error is the distance of the next point it would have taken, reported as
`residual`.

**Coplanar triangles are merged into polygons**, and that is not cosmetic. SAT
clips an incident face against a reference face, so a triangular reference face
on the flat side of a crate gives a contact patch a third of the size it should
be and the crate rocks on the sliver. A cube comes back as six quads.

**The cap is a cap on cost.** Hull-against-hull tests every face normal of both
plus the cross product of every **edge pair**, so the cost is quadratic in the
edge count: two three-hundred-edge hulls would be ninety thousand axes. Sixty-
four vertices bounds it, and hulls are meant to be collision shapes rather than
render meshes.

There is no closed form to check a hull against, the way the heightfield has a
surface both sides can be asked for. So the suite uses two other things:
**structural invariants** that hold for every convex polyhedron and nothing else
— Euler's `V − E + F = 2`, and every vertex behind every face plane — and a
**differential** check that a hull built from a cube's eight corners collides
exactly the way the already-trusted box path does, across five arrangements.

Three things are load-bearing:

- **The reference face is chosen from the normal, not from the axis search.** A
  hull has two faces for every axis — the top and the bottom of a slab both
  answer to Y — and the search flips a normal to point from one shape toward the
  other, so the face that won may be the one facing away. Trusting its index put
  the reference plane at the *bottom* of a floor: every clipped point measured a
  metre behind it, all were dropped, and a crate fell through a slab the SAT had
  correctly reported it was standing on. It appeared in only one of the two pair
  orders, and the broadphase sorts its proxies, so which shape is `a` is not
  something the narrowphase gets to choose.
- **Plane normals go through the inverse transpose.** A hull is the only
  collider for which a non-uniform scale is exact — a sphere collapses its three
  extents to one radius, a capsule its two, but a linear transform of a convex
  set is still convex. Using the basis for a normal is right only while the
  scale is uniform, and the failure is a face whose normal no longer points out
  of it.
- **An oriented box IS the unit cube hull** with its half extents on the basis,
  so box-against-hull is the hull path rather than a fifth pair test with its
  own bugs.

The hull is built from the asset, because the CPU-side vertices are gone by the
time physics wants them: `MeshRegistry` uploads a mesh and keeps only the buffers
and the bounds, and it is renderer-side besides. `ConvexHullCache` loads it
through the same `ModelLoader` and `GltfLoader` entry points, with the primitive
sizes pinned in `ModelLoader` so the collider and the mesh cannot drift apart —
keyed by asset, trimmed at the top of a step, the same discipline as
`HeightfieldCache`.

**Named rather than implied:** a hull is *convex*, so a doughnut collides as a
disc. (Against a tilemap collider, S35, a hull is collided as itself: 7q.) And a hull against a **heightfield** collides as the box that contains it,
because the heightfield's contact model is written around a point and a radius
and a hull is neither — so a wedge on a hill floats by the gap between itself and
its bounds. It does not fall through, which is the failure that would matter.

### 7h. The Euler convention, and the bug that hid in it

A hinged door exploded, and the cause was not the hinge.

The rotation integrator turned the transform's Euler triple into a quaternion
with `glm::quat(vec3)`, applied the step's spin, and wrote the result back with
`glm::eulerAngles`. **`glm::quat(vec3)` composes the three angles in the opposite
order from `getModelMatrix`.** For any orientation with more than one non-zero
angle it is a different rotation — measured at 0.33 on a matrix entry for
`(0.5, 0.7, 0.3)`, which is not a rounding difference.

Both halves of that round trip used the same wrong convention, so it was
self-consistent and every test passed. What was wrong was its relationship to the
matrix that renders and collides the body: the spin was applied about the wrong
axes. A body turning about **one** axis has one non-zero angle and the two
conventions agree exactly there — which is why nothing caught it. Every rotation
test in the suite spins about a single axis from rest. A door swinging past
ninety degrees picks up a second angle, and the error compounds until the body
reaches two hundred and eighty radians a second.

`TransformComponent::EulerFromRotation` inverts the matrix `getModelMatrix`
actually writes, and `getRotationMatrix` asks `getModelMatrix` for an unscaled
copy rather than writing the nine entries a second time. The gimbal pole — where
`cy` is zero and the two outer angles stop being separable — pins one at zero and
puts the whole turn in the other, which is the only choice that stays continuous
as the pole is approached.

### 7i. The optional world ground plane

A solid plane across the whole world at `groundPlaneY`, applied during
integration, per non-kinematic rigid body, before any collider is gathered.

**It is off unless the scene asks for it**, and that is a deliberate break with
what came before. It used to be unconditional and there was no switch. Nothing
could fall below y = 0 whether or not the scene had a floor, so a pit was not
expressible, a level built below the origin was unreachable, and a body that
should have fallen out of the world stopped dead on nothing. It did all of that
invisibly, because there is no entity to select and nothing to see — the only way
to find out it was there was to notice something not falling. The demo scene
relied on it; it now has a real collider under the floor it was already drawing.

Scenes written before the switch are **migrated**, not broken. Leaning on the
plane was a perfectly reasonable thing to do while the floor was free — a level
needed a collider only under the parts you could fall off — so reading one of
those with the new default would drop everything in it out of the world with no
message. `AssetVersion::Migrate` gives any scene below format version 2 the plane
it was authored against, and leaves alone one that already says what it wants.
That hook had been an empty placeholder since versioning landed; this is the
first thing to use it, and the reason it was worth writing before it was needed.

It is measured in **world** space, through the bottom of the body's collider
bounds. Both halves of that sentence are bug fixes. Clamping the transform origin
buried every body by half its height and made it impossible to rest anything
below the plane; testing the *local* position put the floor wherever the parent
happened to be, so a body parented ten units up rested in mid-air and never fell
at all. The reflection fires only when the body is actually moving into the plane
— inverting unconditionally re-launched bodies that were already rising — and is
zeroed below the rest velocity.

What it is still good for: a prototype scene with no floor built yet, and a
safety net under a level with holes in it. What it is still bad at, and why it is
not the default: it applies the body's own restitution and **no friction at
all**, so a body sliding on it keeps its horizontal speed indefinitely unless
linear damping takes it, and it is not a collider, so it reports no contact, has
no material, and no trigger or script ever hears about it. A rigid body with no
collider is treated as a unit cube for this test, and at unit scale comes to rest
with its origin half a unit above the plane. So, by default, is a capsule, a hull, a
static mesh, a terrain and a tile map: only a box and a sphere are measured as
themselves, and their collider's `center` offset is not read here.

**`PhysicsSettings::groundPlaneUsesShapes`** (scene key `GroundPlaneUsesShapes`, off)
measures every collider as the solver collides it: the box, sphere and capsule with
their `center` offset (a capsule's lower end less its radius), a hull and a static mesh
at their lowest vertex, a terrain and a tile map at the lowest corner of their bounds,
and, where an entity has several, the one the solver takes (`ColliderGeometry::KindOf`).
A body with no collider, or one whose asset did not load, is still the unit cube; a
compound is measured as before. It is a switch and not a fix in place because it moves
every baseline with such a body on a plane: it is written to a scene only when on, and
folded into the hash's `physics.switches` byte only when on.

`PhysicsSystem::IsGrounded` asks the same setting before counting the plane as
solid. The two live in different files (the clamp in `src/core/PhysicsSystem.cpp`'s
integrate loop, `IsGrounded` in `src/core/PhysicsQueries.cpp`) and have to agree, or a
character stands on a floor that is switched off.

A body's `integrateAfterSolve` (§7b) is **ignored while the plane is on**. The
plane is resolved here, in the integrate loop, against the position the loop has
just written; a move that waited for the solve would be tested against the plane
at the position the step began from and then driven through it. A flagged world
under the plane is therefore the unflagged one to the bit, and
`test_determinism` pins that.

### 7j. Sleeping

A body that has stayed below `solver.sleepLinearVelocity` (0.05 m/s) and
`solver.sleepAngularVelocity` (0.05 rad/s) for `solver.sleepTime` (half a second) stops being
simulated: no gravity, no integration, no impulses. Its velocity and spin are
zeroed, its position is recorded, and from then until something wakes it, it
stands in as an immovable obstacle for whatever is still awake.

The thresholds sit well under `solver.restVelocity`, the speed at which bounce is
killed, on purpose (they are all `PhysicsSettings::solver` fields, §7b; the defaults
are what they were as constants, and a body is moved awake again by anything that
displaces it by more than `solver.sleepWakeDistance`, 1e-4 m). A body that has only just stopped bouncing has not settled,
and putting it to sleep there would freeze it one step into whatever it was still
doing.

**Sleeping removes the response, not the report.** The pair is still found and
the contact still published. Handing the broadphase the pretence would have been
cheaper — it drops a pair where both sides are immovable (still true, but for a trigger and a body: 7k) — but every settled body
would then fire a spurious *exit* at anything diffing the contact list, and a
trigger volume would forget about whatever fell asleep inside it. The saving is
the integrate-and-solve, not the sweep.

Four things wake a body, and the fourth is a rule about not sleeping at all:

| Cause | How it is noticed |
|---|---|
| Something lands on it | the pair loop wakes either side when the other is a rigid body moving above the sleep thresholds |
| A script writes its velocity | a sleeping body's velocity is *exactly* zero, so anything non-zero was written from outside — this is what keeps `setVelocity` and `addForce` working |
| Anything moves it | its transform is compared against the position it slept at; without this an editor gizmo drags a settled crate into the air and it hangs there |
| It is touching a kinematic body | it is never allowed to sleep in the first place |

The kinematic rule is the conservative one. A kinematic body is moved by code the
solver cannot see: the contact reads the velocity that code writes, but there is
no way to know the velocity is about to change, or that it was written at all -
no way to know the body is about to slide out from under whatever is standing on it — a lift would arrive at the
top floor with its cargo left behind in the air. Anything resting on one
therefore has its sleep timer reset every step the contact lasts. A *static*
collider, which is what an ordinary floor is, wakes nothing: resting on the floor
is the reason to sleep, not a reason to stay awake.

Waking happens **in place**, restoring the mass properties that were zeroed while
the body slept, so the impulse that woke it lands on the same step. One step of
latency is not a small difference here: the positional correction separates the
pair on the step of the impact, so by the next step there is no contact left and
the body that was hit never receives the impulse at all — a ball would bounce off
a sleeping crate and leave it exactly where it was.

Two bodies that are both merely still do **not** wake each other, or two crates
settling side by side would hold each other awake forever, which is the usual way
a sleeping implementation ends up never sleeping. The cost of that rule is one
step of cascade latency: a body woken by an impact still has zero velocity while
the rest of this step's pairs are walked, so a toppled stack wakes one layer per
step.

`allowSleep` on `RigidBodyComponent` opts a body out. It is the only part of this
that is serialised — `isSleeping`, the timer and the recorded position are
runtime state, re-derived within half a second of a scene loading. Writing them
would allow a scene to be saved with a body asleep in mid-air, which would then
never fall.

A sleeping body is not integrated, so it is never one of the bodies that move
after the solve (§7b), flagged or not. One that a script wakes by writing its
velocity is integrated in the same step and moved by that velocity; one woken by
an impact in the pair loop has already been passed by the integrate loop, and is
moved from the next step.

Verified by running the same scene twice, once allowed to sleep and once not: all
three bodies end at bit-identical positions. A resting body reaches a true fixed
point, where the distance it sinks under gravity in one step and the distance the
positional correction pushes it back cancel to the same float, so a sleeping body
is not frozen *near* where an awake one hovers — it is frozen exactly there.

### 7k. Triggers, contact events and who ignores whom

A collider with `isTrigger` set is detected and deliberately not resolved: the
overlap is reported in the contact list and the body passes through, which is the
whole point of the flag. Either side being a trigger makes the contact one.

**What the broadphase admits (S1).** It used to skip every pair whose two inverse
masses are 0, so a trigger volume (usually a bare collider with no rigid body)
never reported a kinematic body (inverse mass 0 because code moves it): a platform, a
lift or a character controller moved by code never entered it (the controller of 7p is such a body, and its triggers are reported). The pair is now kept
when it has a trigger AND a body (`Proxy::hasBody`: the entity carries a
`RigidBodyComponent`, whatever its mass or its kinematic flag, and never terrain).
Not admitted, on purpose (decision Q1): a kinematic body against static solid
geometry, two kinematic solids, two statics with a trigger between them, a static
trigger against terrain. A trigger pair leaves the pair loop at the `continue` after
its report, before anything is woken, corrected or solved, so the admitted pairs
add entries to the lists and move no body (`testTheNewTriggerPairsLeaveTheSolveBitIdentical`);
and a trigger pair nobody asked about (no list given, no `SimCounts` to feed) is not
worked out at all.

**What a contact carries (S1).** `Contact::point` (the manifold's centroid),
`impulse` (the normal impulse of the step, summed over the manifold's constraints;
0 for a trigger and for a body asleep, because sleeping removes the response and not
the report: 7j) and `approachSpeed` (the closing speed along the normal, each
velocity at the point, read before the solve and after this step's gravity, so a body
at rest on a floor reads about g x dt; it is the speed the engine saw and not an impact
speed). A pair the solver brakes in the step before it touches (a combined restitution
of 0 stops it dead short of the surface, and gravity walks it the rest of the way)
reads the braked speed on its first overlap: a restitution-0 ball dropped 3 m reads 0.16 to 1.3 m/s against 7.7. So
`Update` hands back the speculative pairs in `outApproaching`, and the tracker keeps
the largest closing speed of a pair for as long as it keeps appearing and for
`ContactTracker::ApproachMemoryTicks()` silent ticks after (a TIME: half a second of
the tick the driver tells it through `SetTickSeconds`, and never fewer than
`kApproachMemoryTicks` = 32, so 32 at 64 Hz and below and 240 at 480 Hz): a stopped body has no
reach (its margin is its own speed) and creeps in unseen for up to 15 ticks measured at
60 Hz, and for as many as 44 and more at 480 Hz, because the silence is about
sqrt(2 v dt / g) seconds and grows as a count of ticks as the tick shrinks (the first
version of the memory was a fixed 32 ticks and read the braked speed on 43 of 119 drops
at 480 Hz; the card's first design, one tick, read it at 11 of 12 sweep heights).
An Enter reads the larger of its own tick and the memory; a Stay never reads it. **A
kinematic body's closing speed is its `RigidBodyComponent::velocity` and nothing else**: a
mover that is only put somewhere new each tick (a script's `setPosition`, a layer's write to its
transform) and never given a velocity enters at 0 (`testAClosingSpeedReadsAKinematicBody...`),
so a mover that wants a closing speed on its Enters writes its velocity every tick, as the
solver's own kinematic contacts already ask.

- Contacts are dispatched per tick by `ContactTracker`
  (`src/core/ContactTracker.hpp`): both entities of a pair get an Enter, Stay or
  Exit event naming the other, with the normal pointing away from the reader, whether a
  trigger was involved (**on an Exit too, since S1: it was always false there**), and
  the point, impulse and approach speed (all 0 on an Exit). The tick's records of a pair
  are merged: the first decides the phase, normal, point and trigger flag, impulses are
  summed, the closing speed is the largest, and events come out in first-seen order;
  the default Exit order is the unordered set's own, the order recordings were made against.
  Each event also says the SURFACE of the other entity (0 on an Exit): 7u.
- A layer finds the tracker in `registry.ctx()` as a `ContactTracker*`, which `SimulationDriver::PublishContext`
  inserts; a script reaches it through the ABI's `contactCount`, `contactAt` and
  (14.5) `contactAtEx`. **Since S1 a layer's `FixedUpdate` reads THIS tick's events**: the contact
  fold, the debug view's copy and the tracker stand above the layers in the tick (8f),
  where they used to stand below and a layer read the tick before's.
- **Layer names and exceptions.** The scene may name the 32 collision layers
  (`Physics.LayerNames`, `PhysicsSettings::LayerMask(name)`: labels, never hashed), and a
  game may tell two entities to pass through each other with
  `PhysicsSystem::IgnoreCollision(registry, a, b)`. An exception is run-time state in the
  registry's context (`CollisionExceptions`), never saved, reset by every load, snapshot
  restore and New Scene, pruned by `Update` of pairs that hold an invalid handle, joined to the
  jointed pairs the solver already skips (so it applies to trigger pairs too), and folded
  into the state hash only while a pair has both handles valid, as an added sum over the
  entities' stable ids. The time-travel debugger restores transforms and velocities only: a rewind does
  not restore exceptions. A game that mirrors the broadphase's mask rule in its own code mirrors
  this one too. `IgnoreCollision` WAKES the two entities when it changes the pair (a sleeper is
  woken only by pair processing, and an ignored pair never reaches the pair loop), and a call that
  changes nothing wakes nobody. An ignored pair is in no contact list, so it gets no Enter or
  Stay; a pair that was touching reports ONE Exit on the next tick, and lifting the exception
  while the two still overlap reports a new Enter (`testAnIgnoredPairReportsOneExit...`).

### 7l. World queries

`Raycast`, `RaycastAll`, `OverlapSphere`, `OverlapShape`, `OverlapShapeHits`,
`OverlapPoint` and `IsGrounded` answer questions about the world against
**colliders**, which is what physics means by solid. Gameplay previously had no
way to ask at all: no ground check, no "what am I looking at", no trigger radius.
They live in `src/core/PhysicsQueries.cpp` (they used to be the tail of
`PhysicsSystem.cpp`, which is the solver; they read the world and never move a
thing in it), with the pure ray geometry in `src/core/RayGeometry.cpp`.

The distinction from the editor's picking ray is real and worth keeping straight,
because a character's visual mesh and its collider are routinely different sizes:

| | `Raycast::PickEntity` | `PhysicsSystem::Raycast` |
|---|---|---|
| Iterates | entities with a world transform and a visible, switched-on `RenderableComponent`; with `PickOptions::includeColliderOnly` also the switched-on ones with a Box, Capsule or Sphere collider and NO `RenderableComponent` (an invisible trigger volume) | entities with a collider; a switched-off one (S5) is not in the world and no query sees it |
| Shape | local-space AABB — the collider if there is one (Box, then Capsule, then Sphere, the solver's order; at its `center` offset, which the test used to leave at the origin; a capsule by its local bounding box, a sphere by its cube), otherwise the mesh bounds. A collider-only entity: the oriented box, the exact sphere (the longest scale's radius) and the exact capsule the solver collides as | the shape the solver collides: an oriented box, a true capsule, a sphere, a hull's faces, terrain's surface |
| Rotation | exact; the ray is transformed into local space | exact; the ray is taken into each shape's own frame |
| Triggers | no distinction (a collider-only trigger is picked only on request: the editor asks while Debug Draw > Colliders is on, and with Selected only for the selection) | skipped unless asked for |
| For | editor picking | gameplay |

**The shapes are the solver's.** Until S3 the queries kept a cruder model of the
world than the narrowphase did: a rotated box was the world AABB that holds it,
and a capsule and a hull were the box that holds *them*, so a ray could graze a
capsule's shoulder or a chamfered hull's cut corner and be told it hit. That is
the right direction to be wrong in for "what am I looking at" and the wrong one
for a bullet that has to be fair. They now ask the same narrowphase functions
the solver does, with the same placement arithmetic (below), so "does this ray
hit it" and "does this body touch it" are one geometry. `QueryFilter` carries
what a query may see (`layerMask`, `ignore`, `includeTriggers`, `moverLayer` for
the solver's two-sided mask, which `QueryFilter::ForMover` fills) and how
(`approximateShapes`, `hitFromInside`); every old signature is a wrapper that
builds one. `ignore` names one collider, and with it the limbs of a **partial**
ragdoll of that entity or of anything under it in the hierarchy (8x,
`RagdollSystem::IsPartialLimbOf`), so a living character's shot or sight ray does
not stop on its own limp arm; a whole ragdoll is met as any other body.

**What the queries do NOT read: the pair exceptions and the joints, and what the character controller does about it (S2).** The solver drops a pair before the narrowphase when S1's per-pair
exception names it (`PhysicsSystem::IgnoreCollision`, §7k) and when a joint holds the two apart. No query reads either: `Wanted`
sees the entity, its trigger flag, its layer and its mask, the filter's ignored entity and the switched-off rule of S5, and nothing else. So
after `ignoreCollision(player, platform)` a ray, `IsGrounded`, an overlap or a shape cast cast by or for the player still finds the platform,
while the solver lets the player through it, and `QueryFilter::ForMover` ("what would this body run into") is a statement about layers and masks only. **That is unchanged**, and held
unchanged by `testTheControllerWalksThroughWhatTheSolverIsToldToIgnore`, which finds the same crate by `OverlapShape` and by a shape cast while the controller walks through it.
**The character controller decided** (its decision, and one the owner may overrule: a query option that reads the exceptions would serve every other caller too): a partner the solver was
told to ignore is NOT AN OBSTACLE TO THE CONTROLLER, because the solver would let the character through it, and the one thing in the scene that stopped at a crate the game said to ignore would
be the controller. It builds the list once per Move (`PhysicsSystem::CollectIgnoredPartners`: S1's exceptions with the entity in them, and the joints that hold a pair apart, by the solver's own rule:
enabled, not broken, `collideConnected` false, neither end switched off) and rejects those hits through the cast's accept hook; a rejected target is not swept again. A test holds the helper to the
solver (the pair drops out of the contact list exactly when the helper names it, for exceptions, joints, `collideConnected`, a disabled or broken joint and a switched-off end). The script ABI has
neither an accept hook nor a second ignored entity on its queries; its character block does not need them.

**Rays.** `RayGeometry` is registry-free like `CollisionSAT`: `RayObb` is the
slab test in the box's own frame, `RayCapsule` a cylinder and two end spheres
(a sphere is a capsule of no length), `RayConvexPiece` Cyrus-Beck over a hull
piece's faces in the hull's own space, with the ray carried there by the inverse
of the scale-carrying basis so that `t` is still a world distance and the normal
carried back by the inverse transpose and renormalised. All three share one set
of conventions, and the old tests did not:

- **A ray that begins inside a solid** reports distance 0 and the normal
  opposite the ray, flagged `RayHit::startsInside`, for every shape. (A sphere
  used to answer its far surface and a box a +x normal.) `hitFromInside = false`
  skips such a solid and goes on to the next, which is Box2D's rule; `IsGrounded`
  forces the default because a foot the solver left a few millimetres inside the
  floor is exactly what it asks about. Terrain is a surface and has no inside.
- **A shape is a closed solid.** An origin on its surface is inside it, and a hit
  at exactly `maxDistance` counts.
- **Ties** (two hits at exactly one distance) go to the collider **gathered
  first**; they used to go to the later one.
- **Non-finite input is a miss**: a NaN or infinite origin or direction, a zero
  direction, a NaN or non-positive range (+infinity is an unbounded ray). A
  collider whose placement is NaN or infinite is not seen by the exact path
  (the old slab test hit it at distance 0, from every ray, and a NaN sphere at
  a NaN distance); the solver's broadphase pairs it with nothing, and now so do
  these. Nor is one with a negative size or radius, which is no solid (a ray and
  a point always agreed, and a big enough probe used to find it anyway). A shape
  so far off that the square of its distance is not a float (about 1e19 units) is
  a miss and never a hit at a NaN distance, which would have been the nearest hit
  of every collider gathered after it.
- **Round shapes are solved from the perpendicular distance.** A sphere or a
  capsule's discriminant is the radius less the distance of the ray's line from
  the centre or the axis, not `b*b - c`, whose two near-equal terms a float cannot
  tell apart at a range of a thousand radii (a ray aimed well inside a sphere of
  radius 0.1 from 1000 units missed 18 times in 100), and "inside" and the roots
  read the same squared distances, so an origin within a rounding error of the
  surface is a hit at about distance 0 and never a miss.
- Only `+ - * /`, `sqrt` and `fabs`, no libm transcendental and no contraction
  (the build turns it off), so an answer is the same bits on every machine.

`Raycast` returns the nearest hit with point, normal, distance and whether it
began inside or hit a trigger, and skips triggers by default because a bullet
should not stop at a checkpoint volume. A zero-length direction returns no hit
instead of normalising into a NaN. `RaycastAll` returns every collider the ray
meets, **one hit per entity** (a hull's nearest piece), appended to the caller's
vector in ascending order of `(distance, gather index)` with a NaN distance last
(`FloatOrdering.hpp`): a strict total order, so the result does not depend on
what `std::sort` happens to do with equal elements. The gather index is the
position in the solver's own walk, which is deterministic for a given registry
history and is not history-independent: two registries that reached one scene by
different creation orders can order a tie differently (distances never differ).
`maxHits` cuts to the nearest n.

**Overlaps.** `OverlapShape` takes a `PhysicsShape` (a sphere, a capsule with a
TOTAL height, or a box, by value and with no registry) and returns the entities
it overlaps, in the gather order and once per entity, calling the narrowphase
function the solver picks for the pair of kinds with margin 0: `CollideObbObb`,
`CollideCapsuleObb`, `CollideCapsuleCapsule`, `CollideHullHull` and
`CollideCapsuleHull` per piece, and `Heightfield::CollideObb` and
`CollideCapsule` for terrain. A touch counts, as it does for the solver, and a
speculative contact is not an overlap. A probe's AABB is tested against the
collider's bound first, because a capsule against a hull is eight passes over
every face and most colliders in a scene are nowhere near a probe (not for terrain,
whose surface is taken at its largest axis scale and is not inside the world box of
an unevenly scaled matrix: its bounds are filled in and nothing prunes on them).
A box probe's half extents are held to at least 1e-4 on every axis, because a hull
cannot be asked about a box that is thinner (`MakeInstance` refuses a basis whose
determinant is under 1e-12) and a plate must find what a thin box finds. **An
overlap is as exact as the narrowphase function it calls, and no more**: a sphere
probe is exact against every kind, and a capsule probe against a box or a hull and a
box against a capsule inherit the solver's holes (`CollideCapsuleObb`'s eight
alternating projections have not always converged: about one overlapping pair in a
thousand on random placements, which the solver misses as well and which is not
touched here). One hole S3 does close for itself: `CollideHullHull` answers
`colliding` with no contact points for faces that are exactly parallel (an
axis-aligned box against a prism), and the query asks the pair the other way
round, where the points are.
`OverlapShapeHits` adds the normal that moves the *probe* out and how far
(S2's depenetration and X1's initial-overlap case read it): the narrowphase's
penetration, which is **not** a promise that moving by it separates the probe (about
a third of capsule-against-box overlaps and a quarter of box-against-capsule ones
still overlap after the move and a millimetre; a sphere probe's always separates),
so a consumer that needs a true separation iterates. `OverlapSphere` is a
wrapper over a sphere probe (a sphere is a zero-length capsule) and appends
rather than clearing, so a caller can accumulate across several queries; its old
signature includes triggers by default, the opposite default to `Raycast`,
because a trigger radius is usually exactly what is being asked about; a filter
says what it wants (and `QueryFilter{}` is false for all three, so a call site that
relied on the old default says `includeTriggers = true`). A radius of +infinity is
every collider, as it was before S3. `QueryFilter::ForMover` fills a mover's mask,
layer and ignore, and a mover on layer 0, which collides with nothing, gets a filter
that sees nothing. `OverlapPoint` is containment per kind: the box's own frame,
the distance to the capsule's segment, behind every face of a hull piece, and for
terrain what a sphere of radius zero asks (below the surface within the slab's
thickness). On the surface is inside. The output of the overlaps stays in gather
order and is never sorted (Magic Portals takes the first candidate in that order).

**One gather per entity, with the solver's precedence.** An entity with several
colliders is one shape: Box, else Capsule, else Sphere, else Heightfield, else
Hull, else (S35) a tilemap collider. The hull loop skips an entity that has any of the others and the terrain
loop skips only a Box, a Capsule or a Sphere, so an entity with a hull *and* a
terrain is terrain, and the tile loop skips an entity with any of the five. The walk is in the solver's gather order: boxes, capsules,
spheres, hulls, terrain, then tile maps.

**Tile maps are seen by every query (S35, 7q).** A ray walks the cells it crosses in order and tests each exactly; an overlap collides the probe with the cells under it by the
solver's own functions; a point is inside a cell's own shape; a shape cast sweeps the shape against each cell under its swept box with the seam rule on the hit and a graze test, so a cast
along a floor does not stop at the corner of the next cell. A hit and an overlap say WHICH cell: `ShapeCastHit::part` and `OverlapHit::part` are `row * width + column` (`kNoPart`
for a collider that is one shape), which the character controller reads to tell a `OneWayTop` cell from a solid one. Every hit and overlap also says the surface of what it found (7u).

**Placement is copied, and held by a differential.** Placing a collider (the
frame from the world matrix's columns, the scaled extents, a capsule's segment, a
hull's basis and its origin as `centre - basis * wholeCentroid`) is repeated in
`PhysicsQueries.cpp`, expression for expression, because the solver's gather is
deliberately not refactored: an edit there risks the pinned state hash
(`kCanonical`). Two implementations of placement drifted once already (the old
query path ignored a box's axes), so `test_queries` puts a probe of every kind
against a collider of every kind on a pose grid and requires `OverlapShape` and
a real `PhysicsSystem::Update` contact list to agree about touching, outside a
millimetre of the boundary. The placement is memoised in the registry's context
(`QueryShapeMemo`), keyed on everything it reads (the collider's kind and extents,
the transform's three triples and the parent world matrix as `parentWorldMatrix`
hands it over) and compared byte for byte, so a slot is reused only when
recomputing would give the same bits; the S3 outputs were added to the slot and
not to its inputs, every miss fills every output, and a slot first filled by an
old-shape query is complete for an exact one. It is never part of the state hash.
A decomposition's pointer is NOT in the slot: it is fetched on every visit, as it
always was, and is valid until the next `Trim`, which only the solver's gather
calls for hulls.

**`IsGrounded`** returns true immediately when the scene has a ground plane
(`PhysicsSettings::hasGroundPlane`, off by default) and the point is no more than
`distance` above `groundPlaneY` (closed: a foot whose reach ends exactly on it is
standing on it), since the solver treats that plane as solid even though no entity
represents it, and otherwise casts a short ray downward, asked with
`hitFromInside` so that a foot the solver left a few millimetres inside a solid
stands on it. Terrain has no inside: a foot a few millimetres under a heightfield's
surface is not grounded by it, as before S3. An
earlier version of this paragraph said the plane was always asked about; the
code never did, and the plane is **not a target of any other query**: a scene
that relies on `hasGroundPlane` for a floor gets different answers from
`IsGrounded` and from a ray.
**The plane has no layer, so no layer mask selects it: it is ground under every mask, 0 included**
(a mask of 0 matches no COLLIDER; `testTheWorldGroundPlaneIsGroundWhateverTheMask`, S1's `isGroundedEx` says the same through the ABI).

**`approximateShapes` is the migration switch.** On a filter overload of
`Raycast`, `OverlapSphere` or `IsGrounded` it runs the old bodies unchanged: a
box is its world AABB, a capsule and a hull are the box that holds them, a sphere
that holds the origin answers the far root and a box a +x normal, a tie goes to
the later collider and a NaN collider is hit at distance 0. `RaycastAll` with it
uses the old per-shape tests and its own ordering and one-hit-per-entity rule.
`hitFromInside` and the non-finite rules belong to the exact path. The switch is
removed one pin after the games confirm.

Scripts reach `raycast`, `isGrounded`, S1's four (below), `raycastAll`, `overlap` and `shapeCast` through the
POD-only C ABI (`SupersonicScriptPhysics`; the last three are 14.7, after S1's four of 14.5), with the live
registry passed as the opaque pointer so a script queries the world it is running
in rather than a snapshot of it. `raycastAll` fills a caller-owned array of
40-byte `SupersonicScriptRayHit` records (the nearest `capacity`, entities as
tokens, flags for a hit that began inside and for a trigger) and `overlap` an
array of tokens, for a `SupersonicScriptShape` (48 bytes: kind, centre, Euler
rotation by the context's own convention, radius, total height, half extent); both
take a layer mask, an ignored token and `SUPERSONIC_QUERY_*` flags, and the glue
builds a filter with the exact shapes (the ABI has no switch for the old ones: a
plugin is rebuilt against the header it is loaded with). `shapeCast` takes the same shape,
a motion, the same mask, token and flags (and `SUPERSONIC_QUERY_SKIP_INITIAL_OVERLAP`) and fills one 48-byte
`SupersonicScriptShapeHit` (point, normal, distance, fraction, penetration, flags, then the 64-bit token at offset
40: flags before the token so that nothing is padded on any ABI); the default resting band applies and the accept hook is not exposed.

From 14.5 (S1) the physics block also has `raycastEx` (a layer mask and a
triggers flag), `isGroundedEx` (a layer mask: a trigger is never ground, and the world's ground
plane is ground whatever the mask), `layerMask(name)`
(the mask of the layer the scene gave that name; 0 matches nothing, so an unknown name hits nothing)
and `ignoreCollision(a, b, ignore)`; the old two slots are what they were (every layer, triggers off).
They are slots 3 to 6, and `raycastAll`, `overlap` and `shapeCast` come after them (7, 8 and 9).

**Shape casts (X1): `ShapeCast` and `ShapeCastAll`.** Translate a sphere, a capsule or a box
(a `PhysicsShape`, `centre` where it starts) along a motion and report the first collider it
touches, or every one, as a `ShapeCastHit`: the fraction of the motion at first contact, the
distance, the point **on the target** (not the solver's manifold centroid, which for several pairs
is not on the target at all), the unit normal **from the target toward the shape**
(`RayHit`'s convention: the direction it would be pushed), whether it began overlapping and how
deep, a trigger flag, whether the search converged and how many advance steps it took.
`ShapeCastAll` appends one hit per entity (a hull's nearest piece) in ascending (fraction, gather
index) with NaN last, cut to the nearest `maxHits`; `ShapeCast` is its first accepted hit.
`ShapeCastOptions` carries `reportInitialOverlap`, `initialOverlapDepth` (below) and an `accept`
hook that is asked nearest first and may reject a candidate (a one-way platform, a trigger the
caller walks through; a rejected target is not swept again; it must be pure and call no query).
The filter's `layerMask`, `ignore`, `includeTriggers` and `moverLayer` apply as to a ray;
`approximateShapes` and `hitFromInside` do not.

*The method* is **conservative advancement** (`core/ShapeSweep`, the pure module under the registry
layer; the walk, the filter and the placement are `forEachShape`'s, in `PhysicsQueries.cpp`). At
fraction `t` a pair's oracle gives a unit normal `n` from the shape toward the target and a signed
gap `g` along it, asked with a margin of the travel left plus the tolerance (an empty answer is "they
cannot meet in what is left": a miss). `n` is a separating axis when `g > 0`, so the shape's support
point has to move `g` along it before they touch, and it moves at most `dot(direction, n) * |motion|`
a unit of fraction: `t` may grow by `g / (c |motion|)` and no contact is skipped (Bullet's convex-cast
rule; it needs a valid axis and not the closest one, which is why an SAT answer will do). `c` at or
below `kGrazingCos` (1e-4) is a slide or a departure and the pair is a miss; `g` within the
tolerance is a hit; past the end of the motion the pose AT the end is asked once more, so a touch at
fraction 1 counts. Sixty-four steps at most, and a pose deeper than the tolerance after an advance
(an oracle that overestimated) is refined back between the last pose known to be apart and the deep one
in at most ten steps (a step back by the depth, a halving, in turn); on
either cap the answer is the last pose known to be apart, `converged = false`: a conservative stop.
**The tolerance is scale-aware**: `max(kShapeCastTolerance, 16 * FLT_EPSILON * M)` with `M` the
largest absolute coordinate of the shape, the end of its motion and the target's bounds, about 1 mm
at 500 m (where one float step is 6e-5 m and an absolute 1e-4 would stop converging) and about 2 mm at 1000 m, which is
the documented limit of the supported world: a game with a larger one recentres. Only `+ - * /`,
`sqrt`, `fabs`, `min` and `max`, no contraction, no libm: the same bits on every machine **for the cast's own
arithmetic**. The one transcendental near it is not the cast's: a terrain collider's grid is built by
`TerrainGenerator::SampleHeight`, whose heights were the C library's `sin` and `cos` until S25 step 1 and are now
`DetMath`'s, so a cast over a GENERATED grid no longer carries a library's last place in its fraction, point and normal
(before, two machines with another libm, MSVC's against glibc's, could differ there by a few ulps). A grid whose heights
are given (a heightmap) agrees everywhere too, and so does every cast against a box, a sphere, a capsule or a hull (the
placement is `DetMath`'s pinned trig).

| Cast shape | Target | Oracle | Gap |
|---|---|---|---|
| box | box | `CollideObbObb` | `-axisOverlap` |
| box | hull piece | `CollideHullHull(InstanceFromObb(box), piece)` | `-axisOverlap` |
| sphere, capsule | sphere, capsule | `CollideCapsuleCapsule` | `-penetration` |
| sphere, capsule | box, hull piece | an exact segment-to-solid distance (below) | distance less the radius |
| box | sphere, capsule | the same, the solid being the moving box | distance less the radius |
| sphere, capsule, box | terrain | closest point on each front-facing triangle per feature, and each surface vertex against the box | per pair |

**Why the SAT pairs read `Manifold::axisOverlap` and not `points[0].penetration`.** For two
shapes that overlap, `points[0].penetration` is the deepest of the CLIPPED contact candidates,
and clipping can drop the incident vertex that is deepest along the axis, so it can be shallower than
the axis' overlap (20 of 443 random overlapping box pairs in `test_shapecast` differ by over a
millimetre); `axisOverlap` is the winning SAT axis' overlap as measured, before the face bias and
before any clip, a separation where it is negative, and the one number an advance may be taken from.
Nothing in the solver reads it. **Why the round-against-polytope pairs do not ask the solver's functions.**
`CollideCapsuleObb` and `CollideCapsuleHull` find the nearest points by eight alternating projections
and, for a capsule lying along a surface, replace the middle contact with the two END contacts, so
the gap they report is too large wherever the capsule is longer than the face it lies on (up to 0.108 m
for a capsule 3 long beside a unit box, measured by `test_shapecast`, and gone as they touch). An
advance by it lands inside the target. The cast computes the distance itself: a golden-section
search along the segment of its distance to the solid (a convex function of the parameter; the box's
clamp, or `ClosestPointOnHull`, is the solid), polished by a projection back onto the segment so that
a capsule lying along a face has the face's normal and not one a millimetre off it. It is the quantity
the solver's functions approximate, so a cast agrees with the solver wherever the solver is right and does
not inherit its holes (OverlapShape's header says about one overlapping pair in a thousand; `test_shapecast`'s
corpus finds none of them in a cast). The solver's functions are still what asks whether a shape STARTS
overlapping, and **that hole is the cast's**: the review pass's independent double-precision oracle (3000
random scenes, a shape started deeper than 16 mm inside its target) found the start not reported as an overlap
in 12 of 279 for a capsule inside a box (8 as no hit at all, 4 as a hit at fraction 0 with no flag because the
solver put its depth inside the band), 4 of 267 for a capsule inside a hull piece, and 1 of 247 for a box started
inside a capsule, and in none of the other nine pairs (2138 starts). It is not a thin-shape problem (a capsule
whose axis crosses a plate 1 cm to 1 m thick was found in every one of 9835). The exact segment-to-solid
distance the sweep owns would answer these starts too, and is not used for them, because the cast would then
disagree with `OverlapShapeHits` and with what the solver pushes apart; closing it is a decision for whoever
changes the solver's capsule functions.

**Touching, resting, overlapping.** The solver lets a resting body sink up to its slop
(`PhysicsSettings::solver.slop`, 5 mm by default) into what it stands on before it pushes anything apart, so a cast from a body at rest has to
call that touching: a start whose depth (S3's `overlapAgainstPlaced`, the solver's own function)
is within `initialOverlapDepth` (default: the SCENE's band, `kShapeCastSceneRestDepth`, which `RestingBand` makes `kShapeCastRestDepth`, 0.012 m, twice the 5.68 mm the
settled-body test measures rounded up, at the default settings and wider where the settings rest a body deeper than about 6 mm: S2 step 0, below) is *resting*: the motion is swept, a cast into the surface hits at
distance 0 without `startsOverlapping`, and one along it or away does not hit it. A start deeper
is reported at fraction 0 with `startsOverlapping`, the depth and the push-out normal, or skipped
(`reportInitialOverlap = false`) and the cast goes on to the next collider.
**The band follows the scene's settings (S2, step 0).** 0.012 m was measured at the default slop, step rate and gravity, and S32 made all
three scene settings, so a constant called a body resting 2 cm deep in a scene with a slop of 2 cm an overlap on every call, and the script ABI's
`shapeCast`, which has no argument for a band, had no way out. What the solver leaves is a closed form: a resting body sinks `g dt^2` into its
support in a step's integration, the correction takes back `correction` of what is past the slop, and the depth it settles at is
`slop + ((1 - correction) / correction) |g| dt^2` (5.681 mm at the defaults, which is the 5.68 mm the settled-body case measured; 20.68 mm at a slop of 2 cm,
7.73 mm at 30 steps a second, 7.05 mm at three times the gravity: every measured depth of `testTheRestingBandFollowsTheScenesSettings` is that
number to the micrometre). `PhysicsSystem::RestingBand(registry)` is twice that and **never less than `kShapeCastRestDepth`**, so a scene at its defaults,
or with a smaller slop, gets the constant to the bit and only a scene whose settings rest a body deeper widens it. `ShapeCastOptions::initialOverlapDepth` says
"the scene's" by being negative (`kShapeCastSceneRestDepth`, its default); a number >= 0 is the caller's own, and S2's character controller passes its skin.
Not covered: a body with a `gravityScale` above 1 rests deeper by that factor on the second term, a loaded body deeper still (below), and a tick that does
not divide the step rate runs a step other than `1 / stepHz` (`SolverSettings::Substeps`): the band is for the lone body at the rate the scene names, and a caller
that stands anything else passes its own. A motion within `kGrazingCos` of the surface's tangent is sliding, not approaching, which is what stops
a character walking along a tilted floor from being blocked by float noise.

**Terrain is swept in the solver's own model**, so that a cast can never report contact the solver and
`OverlapShapeHits` never do: a sphere by its centre, a capsule by its **two end spheres** (a capsule lying
across a ridge touching neither end is not hit, which is `Heightfield.hpp`'s documented limit), a box by
its eight corners as radius-0 points against the triangles **and** the surface's vertices against the
box (`CollideObb`'s two halves: a box sliding on terrain meets every grid vertex that enters its side,
in the solver and in the cast). Each (feature, triangle) and (vertex, box) pair is a target of its own and the
hit is the nearest, because a farther triangle can be reached first; triangles count from their **front
side only**; an edge contact is dropped wherever the same feature has a face contact at that pose
(`CollectSphere`'s rule, so flat ground gives vertical normals; a pair whose first contact is dropped is not over, it resumes where the
feature's foot reaches the triangle); a feature that STARTS behind the surface within the slab (`0 < below <= thickness`, the solver's
"inside the solid" branch, answered first and alone by a contact straight up) is a hit at fraction 0 with the face's normal when the motion closes on the surface,
and none when it slides along it or leaves (a box's corners and a thin capsule's ends are points of almost no radius, and a body at rest has settled
5.7 mm into the ground, so this is the ordinary state of a shape in the resting band); and the slab under the surface (`thickness`) is **not swept**: a shape that starts
inside it more than the band is reported as overlapping, and one below the surface moving up passes through. `Heightfield::ForEachTriangle` and
`ForEachVertex` hand the cast the solver's own triangles, in its own winding and order.

**What it does not do.** Translation only (a shape does not turn along its motion). Targets are
static at their pose now: a kinematic platform that moves later in the tick is not predicted. A sleeping body is a
target. Terrain costs the cells of the swept BOX of the motion, not of its path (a long diagonal cast over a large
grid visits most of it; the swept-bounds test of each triangle keeps the sweeps themselves to the few it can reach), and nothing
else prunes: a cell walk along the path is the obvious next piece of work. The ground plane (`PhysicsSettings::hasGroundPlane`) is not a target, as for every other query. A collider whose
placement is NaN or infinite, or whose size is negative, is not there. It is not wired into the solver, which has no
swept collision (§7m). **Concave level geometry is a `MeshColliderComponent`** (HP11, 7d), cast triangle by triangle along the path of the
shape's box, seams filtered as the solver filters them and a one-sided mesh not met from behind; a
`ConvexHullColliderComponent` is cast as the pieces the solver collides (its convex decomposition, at most eight), which is the
shape the solver stands on and not the mesh it was made from. Not thread-safe, and not re-entrant (below).

**Measured limits (the review pass's independent oracle: double precision, GJK distances, nothing shared with the engine; 3000 random scenes, 58285 targets, and
terrain fuzzes of 40000 scenes per seed).** None is a defect that was left: each is the stated model, with the size it was measured at.

- *The grazing cut is an angle and not a distance.* A motion within `kGrazingCos` (1e-4 rad) of a surface's tangent is sliding, so a shape that flies 40 m along a floor 2 mm above it with a
  downward slope of 9e-5 rad is not stopped (the truth is a touch at 22 m); at 1.1e-4 it is, at fraction 0.45454. The most a cast can pass into a surface this way is `|motion| * 1e-4`: 4 mm over 40 m,
  0.1 m over 1000 m. A cut by distance instead (a hit whenever the gap is within the tolerance, however grazing) was considered and refused: a character that rests on a floor and walks along it is
  always within the tolerance of it, and `testTouchingGrazingAndSeparatingAreNotHits` holds that it is not stopped.
- *The tolerance grows with the coordinates, and beyond the supported world it is large.* It is `max(1e-4, 16 * FLT_EPSILON * M)` with M the largest coordinate in the cast: 2 mm at the 1000 m limit, 0.2 m at 1e5 m, 1.9 m at 1e6 m, where
  a sphere 1.5 m from a wall is already within it and is reported touching at distance 0. A cast of that size is outside the documented world (a game with one recentres) and is not refused or clamped.
- *A normal is as exact as the coordinates it comes from.* For a shape a few millimetres thick at 500 to 900 m (a float step there is 6e-5 m) the oracle measured a normal off by up to 9.5 degrees; for shapes of
  ordinary size at ordinary coordinates the worst was 0.6 degrees. The fraction is held to the tolerance either way.
- *A shape sunk into the ground that enters a new column in the middle of its motion is not swept.* The start is answered (above); a feature that is behind the surface at the START is in
  contact at fraction 0. One that is above the surface (or outside the grid) at the start and gets behind a triangle's plane by sliding, a box sunk 4 mm that slides into the foot of a ramp, meets the ramp's
  triangle from behind and the sweep takes a back contact for no hit, where the solver pushes it up. Held against the solver's own `CollideObb`, `CollideCapsule` and `CollideSphere` depth along the motion over 31804 random
  starts in the resting band (the review's battery, the box casts of which fell through the ground before the start was answered: 371 of them), 9 still tunnel: boxes sunk at one corner beside a ridge or a step.
- *The cast mirrors the solver's own face rule, including where it is generous.* `CollectSphere` takes a contact for a FACE contact when the offset leans less than 0.01 from the normal (`along * along >= distance * distance * (1 - 1e-4)`),
  and the cast takes the same: a shape floating within the tolerance of flat ground, or resting in it, can report a hit at a seam whose normal is under 0.6 degrees off vertical (about 40 percent of the floating probe
  motions measured, 2 of 240 for a sunk sphere), and a ramp is met up to 1 percent of the radius before the foot of the shape is over its triangle (the solver's near-face rule starts that much earlier), so
  a hit on a gentle ramp is early by at most 0.01 * radius and never late. Both are the solver's numbers, which is what the cast is held to.
- *The slab under a terrain's surface is not swept from any side*: the one terrain case left in the fuzz (the seed 2 capsule, scene 35260) is a capsule that enters the slab from the side at the edge of the grid.
- *A hull is cast as the solver builds it.* `ConvexHull` merges near-coplanar triangles into one face, and in 18 of the oracle's random hulls a merged face's vertices lie off one plane by more than 2e-5 m. The cast (like
  the solver) uses the merged polygon's plane, the oracle skips those 25 targets (it cannot hold a non-planar face to anything), and nothing here repairs the builder.
- *Start-overlap holes are the solver's* (above): 12 of 279 for a capsule inside a box, 4 of 267 inside a hull piece, 1 of 247 for a box inside a capsule; none in the other nine pairs.

Every query walks every collider in the registry, in the solver's gather order.
These queries have no acceleration structure, so a script that raycasts once per entity
per tick walks every collider in the scene once per entity per tick (a game that asks many
queries of one state can build the query index, 7y). What a
walk no longer does is place every collider again: the memo above, and the
ignore, trigger, layer and mover-mask filters run before the placement too.
Measured on three hundred spheres and two hundred and fifty queries a tick, the
queries went from 7.6 ms to 2.9 ms a tick with the results unchanged; what remains
is the walk itself. A ray also runs one slab pass against each collider's bound
(`rayMissesBounds`, grown by an absolute 1e-4, a non-finite number rejecting
nothing) before its exact test, which is what the old queries paid for every
collider: `physics_bench`'s scene B (three hundred resting spheres, two hundred rays
and fifty overlaps a step, same machine, interleaved) takes 2.9 to 4.2 ms a step on
the base commit and 4.3 to 6.1 on the exact queries (two interleaved sets, a shared
box), from 6.9 to 9.0 without that pass, with every checksum equal. An exact answer costs more than the old one and
this is how much. Many queries over a world that is standing still have the query index (7y); a persistent broadphase is not built (7m).

**Queries are reads, and not thread-safe.** They change no component, no
transform and nothing the state hash covers, and a query used inside a tick
answers the same at every cadence. They do write the registry's context (the memo
is emplaced on first use) and fill the hull and terrain caches, so two calls on
one registry from two threads race. `forEachShape` also trims the terrain cache
before its terrain loop, and a trim invalidates every grid the cache handed out,
so **it must never be nested**: the shape cast calls `overlapAgainstPlaced`
inside its own walk, never `forEachShape` (`testManyTerrainDescriptorsDoNotInvalidateACastInFlight`
casts at forty terrains of distinct descriptors, which is what the ASan run holds).

**A new collider kind is a four-place change**, and nothing enforces it: the
solver's gather (`PhysicsSystem.cpp`), `forEachShape`, `overlapAgainstPlaced` (with
`pointInPlaced` and the ray test) and the shape cast (`castAgainst` in `PhysicsQueries.cpp`, with a sweep in `core/ShapeSweep`, or one of the
kind's own as a mesh's `MeshCollision::Sweep` is). The differential test
covers the kinds that exist; the tile map (S35), if it adds one, must do all four
in the same change.

### 7m. Documented departures

Listed rather than hidden, in the same spirit as the rest of this document.

- **No swept collision detection.** Positions are still advanced by
  `velocity * dt` and only then tested. What stops a fast body passing through a
  thin one is *speculative contacts*: the broadphase bound is widened by the
  distance each body travels this step, the narrowphase reports a pair that is
  apart but within that margin with a **negative** penetration, and the solver
  removes exactly the approach velocity the remaining gap cannot absorb, so the
  body lands on the surface instead of crossing it. That is a velocity
  constraint, not a swept test, and it is wrong in both directions. It removes
  approach velocity along the contact normal as found at the *start* of the
  step, so a body arriving at a glancing angle can be braked against the wrong
  face of what it is approaching. And the margin is the distance the pair could
  close in any direction, not the volume it actually sweeps, so two bodies
  passing diagonally near each other are reported and slowed for a collision
  that would never have happened. Gameplay code can sweep a shape with
  `PhysicsSystem::ShapeCast` (§7l), which is a read and is **not wired into the solver**: nothing in
  `Update` calls it, and a recording does not change because a game casts.
- **Integrate first, solve second.** A body is moved by the velocity it brought
  into the step and the solver then takes the approach out of what it found,
  where Box2D solves the velocity and moves by the result. A contact therefore
  acts one step late, and the cost grows with the step and depends on the scene:
  in the game this was added for, a rolling stone at 1/30 s creeps at under a
  third of the pace Box2D gives it (§7b has the measurement and the case where
  the engine's own tests show none). This is the
  engine's order for every body, so changing it
  for everybody would move every recording and every scene's behaviour at once.
  `RigidBodyComponent::integrateAfterSolve` is the opt-in escape for one body
  (§7b): Box2D's order for that body alone, with the default bit-identical.
- **No persistent broadphase.** The body and proxy lists are rebuilt from the
  registry, the world bounds recomputed and the proxies re-sorted every step,
  whether or not anything moved. Sleeping removes the integrate-and-solve for a
  settled body but deliberately not the sweep, so the cost of the broadphase is
  still proportional to every collider in the scene rather than to the part of it
  that is awake. It was measured again for HS2 (2,000 static colliders, 300 bodies, 270 asleep): the sweep is 35 percent of a step of 0.6 ms on a
  map and 17 percent on a side view, and re-sorting, which is all a persistent sweep could save, is 13 percent, so it was not built. What that world
  did pay for dearly was its queries, and those have an index a caller builds (7y).
- **No warm starting between steps.** The eight solver passes accumulate an
  impulse per contact *within* a step, which is what lets a stack settle, but the
  constraint list is rebuilt from scratch every step and the accumulated impulses
  are thrown away with it. There is no contact cache and no matching of this
  step's manifold points against the last one's, so a tall stack still starts
  each step from zero and converges rather than resuming.
- **Positional correction uses one point per pair.** The velocity solve gets
  every manifold point; the correction gets the centroid, once, because pushing
  out per point would move the body as many times as far as the overlap requires.
  A pair that touches along a face is therefore separated along the average of
  where it touches, not per corner.
- **Kinematic bodies are not simulated.** Integration skips them and their
  inverse mass is zero, so nothing pushes them. Their velocity and spin ARE
  part of every contact they make: the solve reads them (and never writes
  them), friction acts on the surface speed between the two, and a moving one
  sweeps its gap like anything else. So a crate rides a sliding platform and
  goes down with a lift. Moving one is the script's job, and the job has two
  halves: the transform, and the velocity that says how fast it is moving. A
  platform moved without its velocity is only a displacement - it shoves what
  it meets through the positional correction and carries nothing, which is how
  every kinematic body behaved before this was fixed (the Magic Portals spike,
  F1). Joints are unchanged: a joint's end reads no kinematic velocity.
  `MovingPlatformSystem` (S35, 7q) is the waypoint driver for it: a path, a speed, a pause, run once per game tick before the substeps, with `dt` the game tick.
  `PhysicsSystem::MoveKinematic(registry, entity, worldTarget, dt)` (S2) is the two halves in one call, and **`dt` IS THE GAME TICK, never the solver's step**: a tick of 1/20 runs
  three steps of 1/60, a rider takes the platform's velocity in every one of them, and so it covers velocity x step x 3 = velocity x tick: a velocity of displacement over the
  tick carries it by exactly the displacement, and one of displacement over the step carries it three times too far (`testARiderOnALiftIsCarriedByTheTickNotTheSubstep`,
  which holds both, the second as the known-wrong control). For an unparented body it is the expression a game that moves its platforms by hand writes, `(target - position) / dt`
  on float vec3 in that order with `dt <= 0` giving the zero vector, so adopting it moves no bit; a parented body is moved by the world delta carried through its parent's matrix, which is the
  per-frame cache and one step stale, and its velocity is the world one.
- **Single-threaded, on purpose.** Contacts are resolved in sequence and each one
  writes the velocity the next one reads; splitting that across workers changes
  the answer rather than speeding it up. The job system is spent where the work
  is genuinely independent — terrain generation, tangent bases, particle
  integration.

### 7n. Seeing the physics world: the debug view

Nothing showed what the solver was colliding with. A crate that would not fall, a hinge that would not swing and a trigger that
never fired were all "the physics is wrong", and the shape, and where it was, had to be inferred from motion. `core/DebugDraw`
draws it, into the world-space shape buffer (`core/WorldShapes.hpp`) once a frame, just before the renderer consumes it.

**Opt-in, and nowhere the simulation can see.** `--debug-draw colliders,joints,contacts,hitboxes,ai|all` (the fourth is HP7's hit zones, 8m; the fifth the unit AI's agents, 12j), a `DebugDrawSettings` object in the
registry's context (the editor's View > Debug Draw menu is bound to it), and nothing else: it is not a component, not a
`RenderSettings` field (written into scenes: a scene must not be able to ship with debug lines on) and not a `PhysicsSettings`
field (read by `StateHash`: the hash must not see a view option). The context survives a scene load. The emitter only READS the
registry, draws no random number and reads no clock, and 120 steps with it running after every one leave the same state hash and
the same bits as without it (`test_debugdraw`). Off, nothing is drawn, nothing is printed and no list is copied.

**Selected only.** `DebugDrawSettings::selectedOnly` (View > Debug Draw > Selected only, off by default, and no `--debug-draw` word,
since a command line has no selection) draws the entity in `selected` and what is under it in the hierarchy, and nothing else
(`DebugDrawSettings::Shows`): colliders and tile maps, a joint when either end is, a contact when either side is, hit zones by their
skeleton, AI lines and labels by their unit. A `selected` that is null or destroyed draws nothing. The editor writes `selected` at the
end of the frame's UI, after the panels that change the selection and before the emission, so it follows a click on the same frame; a
game without the editor sets both itself. `EmitColliderOf` (the Collider tool's one entity) ignores it.

**Two lists, one pipeline family.** `WorldShapes` keeps a depth-tested list (what it always was) and an OVERLAY list, drawn after
it by a second pipeline with the depth test off. A collider outline is wanted exactly where geometry hides it, inside an opaque
mesh or tile or at the depth of the surface it is the shape of, so the view draws into the overlay by default
(`DebugDrawSettings::throughGeometry`). A blended 2D quad writes no depth, so a depth-tested line is not hidden by one and the
overlay is not needed for the games' blended art; `test_gpupass` holds both cases. Both pipelines come from ONE function,
`WorldShapePipelineOptions`, with the scene-set choice the device made, because both bind the same scene descriptor set and a
pipeline's layout includes it: an overlay built without the compact scene set on a device that chose it would be a layout the
renderer refuses. The two lists share the one `kMaxVertices` ceiling, so the one buffer holds both (the overlay after the
depth-tested list, `VulkanBuffer::UploadData` with an offset), and a shape is dropped whole: the primitives reserve all of their
vertices before writing one, and a hull or a heightfield, which are many `AddLine` calls, ask first for the room for all of
their lines (`WorldShapes::ReserveLines`) and are refused whole, and counted, when it is not there. The shapes are for the frame
they were emitted for: a `DrawFrame` that returns before drawing (the window was resized, the swapchain was out of date, the
surface was lost) clears them too, where it used to leave them for the next frame to append its own on top of.

A triangle mesh (HP11) is drawn as its triangles' edges, each once (at most 8,192 lines per mesh, every n-th edge past that), and
"Mesh collider tree leaves" adds the boxes of its tree's leaves.

**The picture is held to the solver, not to the component.** The emitter repeats the solver's placement rules (they live in `core/ColliderGeometry.hpp`, one copy for the debug view, the editor's Collider tool (7o) and picking; which collider an
entity collides as when it carries several; which columns of the world matrix are axes; the collider's `center` going through the
whole matrix; a sphere taking the LONGEST scale; a capsule's radius from the larger lateral scale and its length along the rotated Y
column; a hull at the world origin; a heightfield with ONE uniform scale and the normalised columns as axes) rather than sharing a
function with the solver, because sharing means editing the solver's hot gather and a bit change there is not worth a debug aid.
The price is that a later change to those rules makes the picture lie, and the guard is `test_debugdraw`, which asks the solver
itself: a probe 0.01 outside a drawn surface touches nothing in one real `PhysicsSystem::Update`, and one 0.01 inside does. For a
rotated, scaled, parented, offset box that is each of its six faces; for a sphere six points; for two capsules both caps and a
side; for a hull its six extreme vertices; for a heightfield the plane, the four edges (under a uniform scale, and the largest
axis under a non-uniform one) and the height above a drawn vertex of a field with hills, which is what fails when the drawing's
scale is not the solver's. Joints are held the same way where the solver can say so (the two anchors of a hinge between two
bodies coincide after the solver has settled it, with each body rotated and scaled differently), and a contact's point against the
bounds worked out from each kind of collider. Colliders are drawn where the frame SHOWS the body (the interpolated pose, through
`WorldTransformComponent`, after the frame's second transform pass), which between two ticks of a display faster than the tick is
not the pose the solver last used.

**What it does not show.** Two things, both measured. (1) THE GROUND PLANE: `PhysicsSettings::hasGroundPlane` is a collider with
no entity, resolved against a body's bounds directly and not through a `Contact`, so it has no outline and a body resting on it
has no arrow: a body that rests on nothing drawn and has no contact is resting on the plane. (2) A HEIGHTFIELD UNDER A NON-UNIFORM
SCALE, along an axis whose scale is not the largest. The outline is the field the solver's narrow phase has (one scale, the
largest column's, in every direction, so that the local space stays a heightfield), but the solver's broad phase box for it is
built from the per-axis world matrix, so a body beyond that box is never tested: under scale (1, 2, 3) a 17 x 17 field is
collided with in x only from -8.5 to 7.5 where the outline spans -25.5 to 22.5, and in z, the largest axis, over the whole
outline. The outline is exact for a uniform scale and along the largest axis; the rest is an inconsistency in the solver, found
here because a probe asked it, and left for the card that next touches the heightfield rule (it moves what collides, so it moves
hashes).

**Contacts: the held list.** The app's per-frame contact list is cleared at the top of every simulating frame and refilled once per
tick, so on a frame that runs no tick it is empty, and a view drawn from it blinks. The view keeps its own copy
(`DebugContactMemory`): REPLACED at the end of every tick whatever the contacts switch says (one vector copy a tick; fed only
while the switch was on, it was drawn stale after the switch went off and on again, and a switch turned on while paused drew
an old list instead of the frozen last tick), so it holds that whole tick's contacts, earlier physics substeps included, kept
while paused, cleared when the editor stops and when a scene load succeeds. The held list names entities a script
or the editor may have destroyed since the tick, so a contact whose partner is gone, or whose handle was recycled, draws nothing
and the others still do. `PhysicsSystem::Contact` has no point yet (the solver has one at the moment it pushes the contact), so a
contact is drawn at the centre of the intersection of the two colliders' world bounding boxes, behind one function
(`DebugDraw::ContactPoint`) that the exact point replaces in one place; it is right for a ball on a floor and approximate on a tilted
surface. `tests/smoke/debugdraw_30hz.scene` (a 30 Hz scene with a trigger overlap on every tick, drawn at 60 frames a second)
and `tools/check.sh validation` hold that the app draws contact lines on the frames between ticks.

Two defects found on the way: `WorldShapes::Clear()` never reset `DroppedVertices()`, and the editor's `Contacts: N` kept the last
Play frame's number after Stop.

**From a script** (14.19). `ctx->debug` (`line`, `circle`, `box`, `sphere`, `capsule`, `setDepthTested`) writes into a `DebugTickLayer` the windowed app publishes in the registry's context (`core/ScriptDebugBlock.hpp`):
the lines of the LAST tick that ran scripts, emptied before the next tick's first script, so a frame with no tick keeps them and a frame with several shows only the last, and appended to the frame's shapes
beside `DebugDraw::Emit`'s (in the overlay list unless the script asked for depth testing). `setDepthTested` holds for the script that asked and is reset before each. No `--debug-draw` switch is needed. A
headless host publishes no layer and every call does nothing; nothing of it is in the state hash.

### 7o. Editing a collider: the Collider tool

The editor could show a collider (7n) and edit it only through numbers in the inspector: a trigger volume with no mesh could not
be clicked, a box's `size` and `center` had to be typed and checked by eye against the outline, and picking tested a collider at the
entity's origin and ignored its `center`. The viewport's Collider tool (key `C`, the fourth button beside the transform gizmo's
three, Gizmo Mode > Collider) draws the selected entity's collider and gives it handles.

**What is arithmetic is not ImGui.** `core/ColliderGeometry.hpp` is the solver's placement (which collider an entity collides as,
the columns of the world matrix as axes and their lengths as scales, the offset through the whole matrix, a sphere's longest-column
radius, a capsule's larger lateral scale and Y length), written once outside the solver and shared by the debug view, the tool and
picking; `editor/ColliderEdit.hpp` is everything the tool does that is a number (the handles, the drag, the projection and its
clipping at the camera, Fit to mesh bounds, the outline); `editor/ColliderGizmo.cpp` only draws them into the viewport window's draw
list, reads the mouse and the Ctrl key and keeps the one drag in progress, and `editor/ViewportTool.hpp` is the editor's own decisions about it (which key chooses which tool, whether a click picks or begins a drag, what a pick may look at) as functions of their inputs, so that `EditorLayer::BuildUI`, which runs in no suite, only calls them. That file also holds the one thing that touches ImGuizmo:
`ReleaseTransformGizmo`, called on every frame the transform gizmo is not the tool, because ImGuizmo clears its "in use" state only inside
`Manipulate` and a `C` pressed with the left button down on the gizmo would otherwise leave it in use for good (the undo history waits for it). `tests/test_collideredit.cpp` holds the first two
exhaustively and drives the third through a headless ImGui context, and `tests/collider_tool_host.cpp` runs the real editor with the
tool on so that `--screenshot-ui` shows it through the Vulkan backend. Nothing in a scene, a hash or a replay changes: the tool edits the
components the inspector edits.

**The handles.** A box: six face handles (and, in the 2D view looking down one of its axes, the four corners of the section the view
shows). A sphere: one radius handle. A capsule: its radius and its two ends. A face drag moves ONE face and keeps the opposite face
fixed in the world: `size += delta / axisScale`, `center += delta / (2 axisScale)` along that local axis, `axisScale` being the world
matrix's column length (the number the solver multiplies by), so it is exact under rotation, non-uniform scale and parenting. A sphere's
radius is the distance from the centre over the LARGEST column length, a capsule's radius the distance from its axis over the larger of
the X and Z lengths, its height the TOTAL (caps included) and an end drag keeps the other end where it is, all the way: an end dragged
inward stops where the capsule becomes a ball (two radii in the world), because the solver sees nothing under that and a stored height that
kept falling would move the centre, and the ball with it, while nothing the solver collides with had changed. A handle whose direction is
within 15 degrees of the line of sight is not offered (its motion is depth, which a mouse cannot drag), nor is one behind the near
plane; a mouse ray within a degree and a half of parallel to a handle's line writes nothing (no NaN). A drag is stateless between frames
(a function of the mouse ray and the state taken at the press), so any number of `ApplyDrag` calls leave the component where the last
leaves it, and the editor's history, which compares the scene's text once the left button is up, records ONE step - and NONE for a click
that did not move, which writes every number back to the bit (a radius is the one the component had plus the move, not the world radius
divided by the scale again, and a capsule that is a ball gets its authored height back; a size that began under the 0.01 floor is held where it
began, not pulled up to it; a size that is not a number, which a finite pointer a very long way off asks for, is refused and nothing is written); Ctrl rounds the
distance moved to 0.25 until the editor has a snap setting. The outline is drawn with no depth test (a draw list over the finished
picture), every segment through `ProjectSegment`, which clips at the camera in homogeneous coordinates before the divide: a trigger the
camera is inside, or a circle that passes behind the eye, is drawn as the part in front and never as a mirrored image. Brand::Good is a
solid collider, Warn a trigger, TextDim one that is switched off, and a collider the entity carries that the solver ignores (a Sphere
under a Box) is the same colour dimmed, with a one-line note in its inspector section. Play shows the outline and no handles.

**The outline is the shape the solver collides with, asked of the solver.** `test_collideredit` takes every vertex of the outline of a
box, a sphere and a capsule (solid and as a trigger, over random transforms and parents), checks it is on the surface the description
gives, and places a small dynamic trigger probe 0.01 outside it and 0.01 inside along the outward normal: in ONE real
`PhysicsSystem::Update` (no time to fall asleep; two immovable proxies would be skipped by the broad phase, so the probe has a body)
the first touches nothing and the second does. It also holds this tool's outline to the debug view's (both on one surface), so that the
three twins (the solver, `DebugDraw`, `ColliderGeometry`) cannot drift one at a time. Known: a rotated parent with a non-uniform scale
gives a sheared matrix; the solver takes unit axes from its columns and assumes they are orthogonal, and the handles follow the same
columns, so they match the solver and not a sheared mesh.

**Picking.** `Raycast::PickEntity` honours a collider's `center` and covers a capsule (a drawable is tested by the collider's local
bounds, in the entity's space), and with `PickOptions::includeColliderOnly` also tests entities that have a collider and nothing to
draw: the oriented box, the exact sphere and capsule, nearest first, a switched-off one never. A hull and a heightfield are outline-only
(no handles, no collider-only pick). `PickOptions` is a struct of its own at namespace scope: a default argument `= {}` for a struct
nested in its own class fails on GCC and Clang. The editor turns collider-only picking on while Debug Draw > Colliders is on, so that a
volume is selectable exactly when it is visible: with Selected only on as well, `PickOptions::colliderOnlyWithin` keeps it to the
selection and what is under it.

### 7p. The character controller (S2)

A character is an **unparented entity with a kinematic `RigidBodyComponent`, a capsule, box or sphere collider and a `CharacterControllerComponent`**, and it is MOVED, once per game tick, by
`CharacterController::Move(registry, entity, desiredVelocity, dt)` (`core/CharacterController.hpp`): the caller says the velocity it wants and the controller walks the collider along it through
the world, collide-and-slide, on the shape casts of 7l. The solver never moves it (a kinematic body is nobody's to push); it only reads the velocity `Move` writes, which is the displacement over the
tick, so crates and riders feel the character exactly as they feel a platform moved by `MoveKinematic` (7m). `dt` is the game tick, the same number `MoveKinematic` takes. It is a pure function of
the registry, the velocity and `dt`: float arithmetic in a fixed order under `-ffp-contract=off`, `sqrt`, `DetMath` and glm only, every hit ordered by (distance, then what the character is inside,
then the lower entity: `EntityIds::Before`, the lower STABLE ID, the index only between two entities that have none), every loop bounded; it reads colliders only through `ShapeCastAll` and the
overlap query, so S3's exactness and S5's switched-off rule come with it. The tie rule is the id and not the slot because an index is a slot and slots are reused, so two registries that hold
one world (a save resumed in another process, a rollback, a scene rebuilt in another order) give a character on the seam of two floors the same floor and the same `StateHash` only when the tie
is not decided by where the colliders happen to sit (the review pass of S2 found it by building one world in two creation orders); the cast's nearest eight are cut in the walk's order, so a
tie of more than eight is asked for again in full.

**What a Move does, in order.**
1. *The carry.* If the character stood on an unparented floor last tick and the floor has moved or turned since, the carry is where the floor point it stood on is now, minus where it is: the
   floor's WHOLE matrix is used (`getModelMatrix`, live, never the per-frame world-matrix cache, which a tick-time move does not update), so a turning platform carries exactly and no angular
   velocity or `RotateKinematic` is needed. A floor whose position, rotation and scale are bit for bit what they were carries nothing, exactly (a round trip through its inverse matrix would
   give other bits back, and an idle character on a standing platform must be bit-stable). A character found anywhere but where the last Move left it (a teleport, an edit) is not carried.
   **The carry is cast first, as a motion of its own and WITHOUT the floor it comes from** (the carried pose is a rest pose on that floor by construction), against everything else: a platform cannot carry a walker through a wall (the carry stops at
   it, a skin away, and the platform goes on under the rider). Folded into the character's own motion, a platform that rose into its rider by more than the skin made the start an overlap, the
   push-out took the whole penetration and the carry then added the platform's rise on top of it: the rider overshot by a tick of the platform's rise and was snapped back the next (0.1 m peak to
   peak at 6 m/s, lost at 20 Hz and 3.6 m/s; the review pass of S2 measured it). `floorVelocity` is that carry over the tick, reported on the tick the character leaves the floor as well. A rider
   squeezed between a rising platform and a ceiling is a crush and has no answer: the platform's push-out takes it into the ceiling, bounded by what the platform rose.
2. *The wanted motion* = velocity x dt with the locked axes of the body taken out (a kinematic body reads none, so the controller applies them). A grounded character that is not jumping and has no horizontal input is **idle**: with `stopOnSlope` it gets no downhill component and is held where it stands (it
   cannot creep on a slope; 1000 idle ticks on 30 degrees are bit-stable, where the same character with the flag off slides). One that walks, with `constantSpeedOnSlope`, has its horizontal
   input carried into the floor's plane along `up` and rescaled to its own length, so it walks at the speed it walks on the flat, up a slope and down it (the vertical part of the game's wish is not
   added on top when it is downward: the floor takes it out, and added to the slope-following motion it was counted twice, 8.3 m/s on 30 degrees for a wish of 6; the review pass of S2).
3. *The slide loop.* The collider is cast FATTER by `skinWidth` (the radius and the capsule's height, a box's half extents, a sphere's radius), so the character floats a skin above its floor and
   a skin from its walls and a cast never starts touching; the cast's own resting band is the skin plus a millimetre (the controller's, not the scene's, 7l). It advances to the contact of the fat
   collider, takes the into-surface part of the motion and of the velocity out (`slideAlong`), and stops when the motion is shorter than a micron, when a slide would turn back against
   the motion asked for (a corner), or after `maxSlides` hits (the floor a game presses it into every tick with its gravity is one of them, so with `constantSpeedOnSlope` off a `maxSlides` of 1 leaves a walker nothing for a wall and it walks nowhere; 2 is the least that walks; with it on, the default, a grounded walker is not pressed into the floor by its walk and 1 walks, a tick late; a step is a slide too). A surface is a FLOOR when its normal is within `maxSlopeDegrees` of `up` (46, not 45: a 45 degree tile's normal has dot 0.7071 and
   `cos 45` is the same number to the last bit or not, so a limit of exactly 45 would let rounding decide), a CEILING within it of `-up`, a wall otherwise (`ContactSurface`, below). **A wall is
   not a ramp**: while it has a floor under it (it was grounded, or touched one this Move) a character does not climb a wall by sliding up its face, so a 60 degree ramp is a wall to a walker and a
   slide to a character that falls onto it. **A start inside something** (a cast reports it at fraction 0 with the way out) is pushed out along the returned normal, at most 0.5 m and four passes
   in a Move, and a character asked to move nowhere is still checked; one buried deep in a wall is pushed out along the normal the cast gives (see "Limits the review pass found" below: that is
   not always the nearer face) and is never thrown across. **The edge of the floor is not a wall**: the fattened collider of a character at rest has its bottom plane IN the floor's plane (to a
   ten-millionth: the skin holds the true collider above it, and the fat one reaches the floor), the edge where the next tile begins lies in that plane, and the cast calls a shape a
   ten-millionth above an edge touching. A contact with a VERTICAL face (a normal within 0.02 of horizontal) whose point is within 2 mm of the shape's lowest plane at the hit is that edge and
   is not offered to the slide: a box met it as a wall at every seam of a floor of tiles and stopped dead (40 of 42 settings, the review pass of S2), where a capsule's round bottom meets the
   same edge with an upward normal.
4. *A step* (`stepHeight` above 0): a wall hit whose contact is no higher above the character's feet than the step height, while it is grounded, is tried as up (by the height, or less if something is
   overhead), forward (as far as the room allows), and down onto what is there; it is taken if the floor beyond the edge is a floor within the slope limit and the climb is no more than the height (a ceiling that leaves the collider no room above the step blocks the forward cast, so the step is refused). A collider with a ROUND BOTTOM meets the EDGE of a step before its face, a contact whose normal leans
   over the slope limit however low the step is, so the floor beyond the edge is looked for a reach ahead (how far the collider reaches sideways), and the motion made is only the tick's own: a step
   is climbed over the ticks it takes the collider's centre to pass the edge, riding on it. A 0.25 m step is climbed with a height of 0.3 and is a wall (at its edge: x 2.616 for the capsule of the
   tests, a capsule of radius 0.4 and a skin of 0.02 stopping 0.384 short of it) with 0.2 or 0; a step under a ceiling that leaves the collider no room above it is refused.
5. *The floor.* Grounded if the loop touched a floor, else (unless it is moving up: a jump is not snapped) a cast down by `snapDistance` if it WAS grounded, by 4 mm if it was not: a floor found within
   the slope limit is stood on, and a character that was standing is dropped onto it unless it is already there within the cast's tolerance (a millimetre, wider far from the origin, which is what makes an
   idle character bit-stable: nothing is moved by rounding). `Move` returns the velocity it was given with every surface taken out, for the game to carry to its next tick (`move_and_slide`'s
   `velocity`), and a grounded character that is not jumping gives back no upward part, so the lift of a slope it was carried up is not mistaken for a jump.
6. *The state and the write.* `CharacterControllerComponent::state` (grounded, onWall, onCeiling, the floor and wall normals, `floorVelocity` = the carry over the tick (an OUTPUT, for a launch that
   inherits it or a camera), the floor entity, the character's position in its frame and the frame's pose, the position it ended at, `ticksSinceGrounded` for coyote time), then `MoveKinematic(registry, entity, position, dt)`.
   `onWall` and `onCeiling` say what THIS Move touched (a character idle against a wall is not touching it by a cast that moved nowhere); `grounded` is probed, so it holds while standing.

**The platform ordering convention.** The carry is the platform's whole move of THIS tick, exactly, if the platform moved BEFORE `Move` was called in the same tick: S35's platform system (before physics),
or a layer's `OnFixedUpdate` before its own controller call, or a scripted platform whose script runs before the scripted character's. **Of two scripts the one whose component was added LATER runs
first**: `ScriptEngine::Update` walks `view<ScriptComponent>` and EnTT walks a view newest first, and a scene file adds its entities in file order, so the platform is the LATER entity of the scene (the
first S2 commit wrote this backwards in four places, and its demo scene had the lift earlier in the file: the rider sank 2 cm into the rising lift and floated 2 cm above the falling one;
`testTheLaterScriptRunsFirstAndASelfMovingLiftCarriesItsRiderExactlyOnlyWhenItRunsFirst` holds both orders with the real plugin, `testTheDemoScenesLiftScriptRunsBeforeTheCharactersScript` the scene). A platform moved after the
character is followed one tick late, by at most the platform's own move of a tick (0.033 m at 2 m/s and 60 Hz) and never more (`testAPlatformMovedAfterTheCharacterLagsOneTickAndNoMore`).
That order is the pool's, not a rule the engine states, and it depends on how components were added (a world rebuilt by adding them in another order lags by a tick), so a game that needs the
platform first moves it from a layer or a platform system, which run before the scripts; the engine adds no script priority.
**The parented-floor limit.** A platform under a parent is not carried: the world-matrix cache is per frame and a parent's matrix is a step stale (7a), so the character tracks nothing and the controller says so
once (a log line per entity). Nor is a PARENTED CHARACTER moved at all in v1: `Move` refuses it, logs once and changes nothing.

**Pushing.** `pushImpulse` above 0 is a mass, in kilograms: a dynamic body the character runs into receives `pushImpulse x (the speed it closes at)` of impulse along minus the hit normal, at the contact point
(`PhysicsSystem::AddImpulseAtPoint`, with the inertia of the body AS THE SOLVER WOULD HAVE IT AWAKE: a sleeper takes the spin the woken body would), once per body per Move. 0 leaves a crate a wall. A pushed
body is still an obstacle for the rest of this Move.

**Whom it walks through** is decided in 7l (a partner the solver was told to ignore, and a body a joint holds apart, are not obstacles), and **anything that hangs under the character in the hierarchy is its own part, not an obstacle** (a hitbox, a held item, a hat: the cast ignored only the mover's own collider, so a solid child that overlapped the capsule was pushed out of every tick, shoving the character along at ten times its speed or freezing it; it is still a collider to everyone else, and standing up is not refused by it). **What a hit is** is `ContactSurface` (`core/ContactSurface.hpp`): pure
functions over a contact list that name floor, wall and ceiling by the rule above, for a `PhysicsSystem::Contact` list (the exact one) and for the events of `ContactTracker` (the running tick's, for a layer as for a script: since S1 `tracker` stands before `layers`, 8f; they come from the engine's own physics step, so a game that steps the physics itself passes its own list).
The sign is the whole difficulty: a contact points from a to b, an event already points away from its reader, so the surface normal is `-normal` for self as a, `+normal` for self as b and `-event.normal`
for every event; `testContactSurfaceClassifiesFloorWallCeiling` runs the same scene through both and holds them equal.

**Script ABI 14.8.** `SupersonicScriptCharacter`: `move`, `moveKinematic`, `addImpulse`, `addImpulseAtPoint`, `trySetHeight` and the record `SupersonicCharacterState` (`ScriptPluginApi.h`). **The own-entity
rule**: `ScriptEngine` copies a script's transform into its context before the call and writes the context back over it after the LAST script of the pass, so a move the engine makes to the script's own
entity would be overwritten by the stale position. For the entity the script runs as, a character call pushes the context's position, rotation and scale into the transform first (the collider is the one the script just set) and pulls the position
back after (a call moves nothing else), so `ctx->position` is always where the character is and a teleport the script just made is where the controller starts. A call on another entity writes the registry at once.

**The hash.** The controller's `state` is hashed, only for an entity that has the component, and all of it (game code reads `grounded` and `floorVelocity` on a later tick); its authored fields are not state.
The three RigidBody fields of 7b are folded only when one is not its default. So every existing scene, recording and `kCanonical` hash as they did.

**What it does not do (v1).** Rotate with a turning platform (it keeps its own heading); follow a platform that is parented; move a parented character; (one-way platforms and drop-through were here until S35: `OneWay::AcceptsCast` is the predicate, `CharacterMoveOptions::dropThrough` is live, and the controller treats a map's `OneWayTop` cells and an `OneWayPlatformComponent` as one-way: 7q); crouch automatically (`TrySetHeight` is the call, and grows only where there is room); report a wall it is idle against; step up onto a hull's
slanted facet that is not a floor. Its feel (the defaults 46, 0.02, 0.1; the sample script's numbers) is reasoned, not measured, and wants a person (the handoff of this card names the session).

**Limits the review pass of S2 found, and left** (each is held in `tests/test_character.cpp` as what it is, not as a defect fixed):
(1) *A deep embedding is not walked out of the nearer face.* A character put 1 m or more inside a thick wall that stands on a floor is pushed along the normal the cast gives, and for a capsule
buried that deep that is chosen by the nearest face to its CENTRE (here the wall's bottom, 0.92 away against 1.0 to the near face), so it is pushed down into the floor, the floor pushes it
back up, and it swings by the cap (half a metre a Move) without leaving. The guarantees are the cap, no crossing to the far side and no number that is not one
(`testADeepEmbeddingInAWallOnTheFloorStaysBoundedAndNeverCrossesTheWall`); an embedding of 0.2 to 0.8 m is out in a tick or two. The cure is the narrowphase's push-out direction (X1's cast
reports what the solver's capsule functions give: 7l), not the controller's; a game that puts a character that deep teleports it.
(2) *A box with `stepHeight` 0 can stop at the foot of a ramp whose foot edge lies exactly in the floor's plane* (10 degrees measured, a rotated slab): the cast ties the box's own face with the
ramp's at that pose and the face wins, with the contact point on the ramp's surface 28 mm up and not at the shape's lowest plane, so the floor-edge rule above does not reach it. A step height of a
few centimetres walks it at every angle from 10 to 45, so does a foot 0.5 mm under the floor, and a capsule is not affected
(`testAFlushRampIsWalkedByACapsuleAtEveryAngleAndByABoxWithAStepHeight`).
(3) *A crush has no answer*: a platform that rises into a rider with a ceiling over it takes the rider into the ceiling by what the platform rose (bounded), and the game decides what a crush is.
(4) *The carry of a platform whose script runs second is a tick late* (the order of two scripts, above): exact when the platform's component was added later.

**Measured** (`tests/test_character.cpp`): the controller agrees with an independent double-precision collide-and-slide over an analytic sphere-against-box sweep on 264 seeded scenes, 236 of them with a
hit and 76 with a slide, to 1.6 mm at worst (the cast's tolerance is 0.1 mm per contact, and a grazing contact amplifies it: scenes within 0.1 of tangent are excluded as degenerate and counted); capsules and
boxes, 259 scenes, never end inside what they walked into (deepest real overlap afterwards 0) and walk a clear path in full to 0.2 mm; the idle walker on 30 degrees for 1000 ticks is bit-stable; platform
offsets stay within 1e-3 over 300 ticks at 60 Hz and at 20 Hz for a constant, a ping-pong and a spinning platform. The review pass added: a rider on a lift rising or falling at 0.5 to 6 m/s keeps its
height above it to 1e-3 at 60 Hz and 20 Hz (it swung by 0.1 m at 6 m/s); the ground speed of a 6 m/s wish on a hull ramp of 15, 30, 40 and 45 degrees is 6.00 +- 0.05 up and down for a game that carries
the returned velocity (it was 8.3 and 12.6 downhill); 84 settings of drop height, skin and step height walk 12 m over a floor of 1 m tiles, a box and a capsule alike (40 of the 42 box settings
stopped at the first seam); one world built in two creation orders hashes alike at every tick of a walk over a seam.

### 7q. Tilemaps as ground, one-way and moving platforms, Tiled import (S35)

A `TilemapComponent` is decoration until the entity also has a **`TilemapColliderComponent`**, and then it is one static collider: **one proxy for the whole map** (the grid's bounds, so
a 65,536-cell map is a single entry in the sweep), whose narrowphase asks only the **cells under the other shape**. The module is `core/TileGrid.{hpp,cpp}`, registry-free and Vulkan-free
like `Heightfield`, which is its template (the frame, the largest-axis scale rule and the "terrain is immovable whatever else is on the entity" rule are the heightfield's).

**Space and shape.** The grid's own space is `TilemapSystem`'s: cell (column, row) is the unit square from `(column, -(row + 1))` to `(column + 1, -row)`, row 0 hanging from the origin,
extruded along z by `thickness` (default 2) and centred on the plane z = 0, and the entity's transform carries it to the world. A **cell** is one of four shapes the collider's table says
for its atlas index: `Empty`, `Solid` (a unit cube), `OneWayTop` (a slab a quarter of a cell high at the TOP of the cell, so that a body stands at the cell's own top) and `Slope45` (a triangular prism, a hull instance
of the solver's own `CollisionHull`, four orientations, the cell's flip bits choosing which: unflipped is the cell's lower-right half, high on the right, `FlipH` mirrors it, `FlipV` hangs it from the ceiling). An empty table makes every non-empty cell Solid and so does an index past its end (and a byte that
is none of the four): a map that was painted and never given a table, or a table that was cut short, is solid where it should not be rather than something a body falls through by accident.
The table is authored data and is **not hashed**, as the atlas grid is: what is solid at run time is the cells, which are. A **non-uniform scale** is collided as its largest axis (the
heightfield's rule; the Inspector warns), so a cell stays a unit square. **One collider per entity**, in the solver's precedence: box, capsule, sphere, hull, heightfield, then a map (the
query gather is the same, so a ray and a body agree on what an entity is).

**The narrowphase is the solver's.** A cell is an oriented box or a hull, and is collided with `CollideObbObb`, `CollideCapsuleObb`, `CollideHullHull` and `CollideCapsuleHull`: no
tile-specific contact geometry. The cells visited are the row-major ones inside the shape's local bounding box (`CellRange`: the box's edges belong to the cells they touch, at most
width + 2 by height + 2 cells), so **what a body costs is the cells under it** and not the map. **The pair chain enters the tile branch FIRST**, ahead of the hull branch (which takes every
partner that is not a box for a default capsule, so a hull body against a map would otherwise have been a ball of radius 0.5; `testAHullBodyRestsOnTilesAndOnASlope45`). Two surfaces
(a map and a map, a map and terrain) are both immovable and never collide.

**The seam rule** (the ghost collision a row of separate box colliders has). A box sliding over two flat cells picks the near vertical face of the second cell as its smallest axis and stops
dead. So a contact whose normal points out of a face that a solid neighbour **covers** (within `kSeamCos`, 0.99, about 8 degrees) is not a contact; a contact that lies ON such a face
(within `kSeamReach`, 0.02 cells) and leans out of it (a ball over one cell against the corner of the NEXT: the closest point of that cell to it, with the neighbour's own foot straight under the
ball) is not kept either (the review pass: it used to be kept with the leaning part of its normal removed, and a ball that landed a few centimetres past a seam then had that second support,
off-centre and shallow, besides its own, and was turned and kicked sideways, 0.12 to 0.15 m/s and 0.25 to 0.30 rad/s from a 10 m/s drop, where one static box gives it none; `ApplySeamRule`,
which a shape cast's single hit goes through, still projects it, and the foot always touches the floor's plane before the corner does, so the cast never lost anything to it). A `Solid` neighbour covers the face it shares, and so does a `Slope45` whose leg lies on it (the leg on the side the flip names, and the horizontal one at the bottom, at the top for a
ceiling). The faces a cell can have covered are its four (a `Solid`), its left, right and top (a `OneWayTop`: its underside faces the air of its own cell, which is a one-way platform's whole point,
and a `OneWayTop` neighbour covers nothing, being a quarter of a face) and a slope's two legs. The same function
(`ApplySeamRule`) is applied to every narrowphase contact and to a shape cast's hit, and `CoveredFaces` is the same data the debug view leaves undrawn. **Cells are never merged**, which keeps
the table, the hash and the cell index (`part`) honest; the rule is what merging would have been for.

**The way out of a shape that is sunk** (the review pass's blocker). The step integrates BEFORE it collides, so a body that is fast for its size ends a step with its centre UNDER the surface (a ball of radius
0.1 at 9 m/s moves 0.15 a step; and a default restitution lets a landing body sink to the solver's `bounceBurial`, 0.15 m, before it is pushed out). Near a seam the cheapest way out of each cell is then the
face it shares with its neighbour, which the seam rule rightly refuses, and with every cell refusing there was **no contact at all**: the body fell through a solid floor, from 19 to 21 of 110 drop heights
over a seam (the same ball over a box has its top). So a `Solid` cell that answered with a real overlap and was refused entirely is asked once more as the cell with its covered sides pushed out by the
neighbours' own squares (`seamlessCell`: the faces that are left are the exposed ones, and the way out is the nearest of those), and that second answer is **staged and used only when nothing else of the
call touches** (`flushStaged`): where another cell holds the shape the answers are what they always were (the tile world's and the tile scene's checkpoints are the evidence). A ball buried in the middle
of a 2 x 2 block is pushed out of its nearest exposed face, which it has no seam to be refused.

**The spread.** A body that straddles several cells gets up to four contacts from each, and keeping the first four met would hold a box by one end of it with its centre of mass outside the
support. `Manifold::Finish` first decides what the candidates MEAN (the heightfield's rule: a shape touching one cell and merely near another is touching, and only candidates that touch survive; when
nothing touches there is exactly ONE speculative contact, the nearest, because the solver removes just enough approach velocity to land on the surface and four would brake four times as hard), then
reduces the candidates (the same point with the same normal is one, the deeper kept; 32 at a time, and **a list that is full is reduced to what Finish would keep of it and goes on**: the gaps dropped where
something touches, the nearest gap where nothing does, four points that hold the run otherwise, left in the order they were added in; the first version kept the first 32 in row-major order, and a 1 m crate over
cells of 1/32 m was held by the left half of its footprint, tipped and fell through the map) to **four
that spread**: when every candidate has the same normal (within `kFlatRun` = 0.02, the tolerance a resting body's slop needs: a flat run) the four are the deepest (depths within `kDepthTie` = 1e-4 are a
tie, which goes to the lowest position), the one farthest from it, the one farthest from their line and the one that makes the biggest quadrilateral, handed out in the order a face's clip polygon
is walked; otherwise (a slope meeting a flat cell: no plane to be wide in) the four deepest. Ties break by the order the cells were walked, never by anything else.
A **speculative** contact (a gap, a negative penetration the solver brakes to) is placed at the shape's **reference centre**, not at the nearest cell's point: braking a body at an off-centre
point tilts it (a wedge dropped on three cells landed 2 degrees off level, and a crate at rest was kicked awake, before this was written; `testAHullBodyRestsOnTilesAndOnASlope45` and `testASettledBodyOnTilesIsTouchingToACast` hold them). A contact **names the map**
and not the cell (`PhysicsSystem::Contact` has no cell); the casts and overlaps do (`ShapeCastHit::part` and `OverlapHit::part`, `kNoPart` for a collider that is one shape).

**Queries and casts see the grid.** `Raycast`, `RaycastAll` walk the cells a ray crosses in the order it crosses them (a grid DDA; on a tie at a corner the vertical boundary is crossed first, so the cell the corner touches is visited and not skipped) and test each exactly;
`OverlapShape` and `OverlapShapeHits` collide the probe with the cells under it with the same functions the solver uses; `OverlapPoint` is containment in the cell's own shape (a slope's
half, the edge counts); `ShapeCast` and `ShapeCastAll` sweep (X1's sweep) the shape against **each cell under its swept box** and take the nearest, with the seam rule applied to the hit and a graze
test (a shape moving along a floor does not stop at the corner of the next cell). A `QueryFilter` and `QueryFilter::ForMover` read the map's layer and mask like any collider's, and a switched-off map
is not in the world (S5). The queries, as before, do not read S1's per-pair exceptions or joints; the controller does, and treats a whole map as an ignored partner when it is one.

**One-way platforms: the predicate lives in one place** (`core/OneWay.hpp`), asked by the solver and by the character controller of 7p with the same numbers. A one-way platform is solid from one
side, its `normal` (a platform's up; a tile's `OneWayTop` is up in the map's frame, an `OneWayPlatformComponent` on ANY collider carries its own local normal, turned to the world by the
entity's rotation). `OneWay::AcceptsContact` (the solver) keeps a contact only when **all** of: it is the platform's surface (its normal within `kFacesCos` = 0.7 of the platform's, so a side
and an underside are not); the mover is not rising through it (its velocity relative to the platform, **each body's at the contact point, spin included: the mover's less the surface's, so a one-way map that is
KINEMATIC and moves (a lift of one-way cells) carries what stands on it as the component form does**, is at most `kRiseSpeed` = 0.01 **metres** a second along the platform's normal, whatever
the map's scale: the tile branch works in the map's own units and passes the rise speed and the embed limit in them); and the mover did not begin the step deeper in than `max(slop, kEmbedLimit)` (0.03 m: depth now, less what the step moved it in; a loaded stack sinks 5.7 to 14.1 mm and
must not fall through its floor, a body further in than that was already through). `OneWay::AcceptsCast` (the controller) skips a hit when the cast began overlapping the platform, when
`dropThrough` is set, when the hit is not the platform's surface, or when the motion is not into it. **A cast reports one hit per target, and for a map that is its nearest cell**, so a hook that refuses
a one-way CELL refused every solid cell of the same map behind it along the cast (a walker went through the ceiling above a one-way row and the wall beside a ledge of one map, and not of two maps):
`ShapeCastOptions::acceptPart` is asked about the map's nearest cell first; a cell it refuses is left out of the map (`TileGrid::Options::skipCells`) and the map is cast again, at most
`kMaxRefusedParts` = 16 cells, and the controller sets it to its one-way decision. A triangle mesh (HP11) is asked too, of every triangle that could be the hit, inside the one sweep and overlap test and with no
limit; nothing else is asked, and a cast with no such hook is the one cast it was. **The solver's half is a heuristic** (it knows a velocity and a depth, not a history: a body that began
the step deeper in than the limit is taken as already through, and one that began shallower is taken as standing on it, whatever it did the step before) and is flagged for a person to look at, with
the three constants a person would tune; the controller's half is exact (it knows the whole motion).
A one-way **trigger** reports only what falls onto it. `CharacterMoveOptions::dropThrough` is no longer reserved: a character holding it passes through every one-way platform it meets for that
Move.

**Moving platforms** (`core/MovingPlatformSystem`). A `MovingPlatformComponent` is a path (waypoints in the entity's parent frame), a speed, ping-pong or loop, a pause in ticks, and three runtime
fields (the segment, the distance along it, the pause left). **It runs once per game tick, inside the tick's `physics` step (8f), before the substep loop**, and moves the entity with
`PhysicsSystem::MoveKinematic(registry, entity, target, gameTick)`: **`dt` is the game tick** (7m), the velocity is the displacement over the tick, and a rider is carried by it in every substep, so a
20 Hz tick over 60 Hz steps carries it exactly and not three times too far. A held tick (the world hold of the time dial) runs no solver and moves no platform; scripts and layers, which run after
physics, see the platforms already moved, which is the order the character controller's carry needs. The entity must be kinematic (a platform that is not is skipped, with one warning per entity and scene) and
should start at waypoint 0 (the first tick moves it onto the path); a parent must not move (its world matrix is a per-frame cache). **A platform with no path to follow (fewer than two waypoints, or one that
is not a number) stands still**: its kinematic velocity is zeroed each tick (`Halt`), because the velocity of its last move is what the solver carries a rider by; a component that is REMOVED is not seen, so the
Inspector's Remove calls `Halt` first and a game does the same. Add Component > Moving Platform is `MovingPlatformSystem::Attach`: a body made kinematic only where there is none, a dynamic one left as it is. The advance is `+ - * /` and `sqrt` in a fixed order, bounded
(1024 segments a tick, so a path of coincident points ends), and **the three runtime fields are in the state hash only for an entity that has the component**, so every existing scene, recording and
checkpoint is as it was. They are not serialised: Stop and a scene load put the platform back at the start.

**The Tiled importer** (`core/TiledImport`, File > Import Tiled Map...). Tiled JSON only (not TMX, not LDtk): orthogonal finite maps, tile layers as number arrays or base64 (plain or zlib: a
little-endian uint32 a tile), tilesets cut from one image in a uniform grid (embedded, or a `.tsj` in the map's folder), the horizontal and vertical flip bits, groups walked in file order. It makes one
entity per (layer, tileset), chunked at 256 cells a side (the 65,536 cap), a `MaterialComponent` with the tileset's image, a `RenderableComponent` whose sort key is the layer's, and a
`TilemapColliderComponent` for a tileset whose tiles carry a Tiled **class** (or `type`, or a `collision` property) of `solid`, `oneway` or `slope45`. **The file is hostile input.** Nothing is allocated
from a number the file says before it has been held to a cap (16 MiB of text, which a layer written as an array of numbers multiplies by about eighty once parsed; 16 Mi cells a layer **and 16 Mi in all the
layers**; 1 Mi tiles a tileset; and what `Instantiate` would make, `Measure`: 4096 entities and 16 Mi cells of tilemap, a chunk being allocated whole), every index is checked, a zlib layer is inflated into a buffer of exactly
the size the map's own dimensions call for (a stream that would be longer is refused, never grown: `kBomb` in `test_tilemap`), a `.tsj` is read only from the map's folder (no `..`, no
absolute path; its image is named from ITS folder and may climb to the map's own, not past it), and every refusal names the layer or the tileset and why. A class is matched by its letters and digits in
any case (`Solid`, `one-way`, `Slope 45`), and a class it does not know, or a `tiles` entry for a tile the tileset does not have, is a line in the log, once a tileset. **The entity's scale is the tile's size
on all three axes** (`(u, u, u)`: the collider takes the largest axis, so z outvoted a tile smaller than a unit and the grid collided larger than it was drawn); a tile that is not square is drawn as it is and
collides as a square of its longer side, and says so once. It refuses by name what it does not do: a rotated tile (the diagonal flip), infinite maps, hexagonal, isometric and staggered
orientations, gzip and zstd, a tileset with margin or spacing, an image collection, a tile size that is not the map's, a `.tsx` (there is no XML reader), a gid no tileset has. **The field names, bit
positions and byte order were checked against hand-written JSON and the author's memory of Tiled's documentation; the first map a person exports from Tiled is the test that matters**
(the local handoff says so).

**The debug view** (7n) draws a map's outline, not its grid: every cell face that no solid neighbour covers, in the collider's class colour, and a contact with a map has an arrow like any other.

**What it does not do, and the limits found.** (1) **No half slopes** (22.5 degrees) and no slope steeper or shallower than 45: a game that needs them uses a hull. (2) **One scale**: a non-uniform
scale is the largest axis, not a stretched grid. (3) **A slope that meets a flat floor can kick** a fast body (the leg-covering rule removes the ghost face and not the crease between the slope's plane and the floor's); seen while
building and **not held by a test**, so it is a thing for a person to look at in a real level. (4) **The list of candidate points is 32 and is reduced when it fills**: a body over hundreds of cells (a 2 m crate over cells of 1/32 m) is held by the points that hold its run, as it should be, at a cost of
the cells it covers; the first version's cap tunnelled it (above). (5) **A contact names the map, not the cell** (the casts and overlaps do): a solver contact event cannot say which tile
was touched. (6) **The one-way rule of the solver is a heuristic** (above). (7) **A unit cube resting exactly at the toppling point of a 45 degree slope** is a coin the solver flips; the tests use
flat bodies. (8) **Parallel faces in `CollideHullHull`**: a pre-existing hole of the hull narrowphase, which a slope prism against a flat-bottomed hull can reach; unchanged here. (9) **Queries ignore
S1's exceptions and joints** as every query does. (10) **The edge between two cells belongs to the cell on its right and below**, for a point and for a ray: `OverlapPoint` on the edge between a
solid cell and an empty one on its right answers about the empty one, and a ray through the exact corner of four cells visits the cell across the vertical boundary and not the one across the horizontal (18 of
3200 seeded rays in `test_tilecollision`'s comparison with an exhaustive search, 878 of which hit, touched a cell only at a lattice corner and did not hit it); both are held by a test as what they are.
(11) **The way out of a sunk shape is asked only when nothing else of the call touches**, and only for `Solid` cells (a one-way slab and a slope that have their answer refused are not asked again; a `Solid` cell's covered side is extended through a slope's leg as through a solid: a ball sunk in a solid cell
beside a slope's leg has the solid's exposed top as its way out): a ball sunk at a
floor's seam AND touching a wall's face in the same call is held by the wall's contact and not the floor's, so it can keep sinking; and the cell is extended by one cell, so a shape buried more than about a cell
in a thick region is pushed out of the nearest exposed face of that extension, which for a slab of the default thickness is its z face (a single box of the same size does that too), or, where two
distances tie, by none (a probe: a ball 1.4 under a floor of four rows at a column seam, which no test holds). Not held by a test. (12) **A box that lands TILTED over a seam** (more than
`kFlatRun` = 0.02 rad) is handed the four DEEPEST points and not the spread, which can all be at its low end; the review's oracle measured the centre of mass outside the four in most hand-made
manifolds at 0.05 rad, and the dynamics are what matters: a crate dropped at 0.03, 0.05 and 0.1 rad over places that straddle two and three cells is level and asleep within 90 ticks on tiles as on one
box (`testACrateThatLandsTiltedOverSeamsSettlesLevelAndAsleepAsOnOneBox`).

**What is pinned and what moved.** Nothing that existed: no scene has a tilemap collider, a one-way component or a moving platform, the hash folds the platform's fields only for an entity that has
the component, and the pair chain's new branch is entered only by a pair with a map. The new pins are a tile world's four checkpoints over 600 ticks (`test_tilecollision`, ending
`0x52b866576c32a77a`), and the scene `tests/smoke/tile_world.scene` (a floor, walls, a mound, a ramp, a one-way slab of four cells, a lift on a path and seven bodies), whose recording of 180
ticks has the checkpoints `e74cb6683ec8acaf 00c8bcfc6d9a22cc a137efa9511b2649 b18ad28258537230` (the last three moved once, inside the card, by its review pass: a body sunk at a seam now has a contact, and the one-way rule reads the map's own velocity; before it they were `157229081688db1a 0def2d1b51c3def9 c277219b3249e50d`, in `UPGRADING.md`), reproduced by `SupersonicHeadless` and by the windowed engine as a packaged game
alike (`tools/verify-replay.sh --scene tests/smoke/tile_world.scene`, with `--headless` or `--packaged`; they are same-machine values until another CPU agrees, and `test_tilecollision` holds where
each body of the scene ends). The `tiles` scene of `physics_bench` (a 256 x 64 map with 200 crates) prints its checksum (`69a943d4e66d9aeb`, `9368f9c545ce3110` before the review pass) and pins nothing: a timing has no pass or fail.

### 7r. Placing things in the editor: snapping, pivots, navigation, the XY grid and the drop target (S23)

The viewport used to hand the gizmo to ImGuizmo and write back what it gave (the entity's own axes, no rounding, no pivot), fly the camera with the right button and nothing
else, draw a ground grid on y = 0 only (edge-on in a 2D view, so nothing) and place a double-clicked prefab 6 units in front of the eye. Everything here is the EDITOR's: it is
not in the tick (none of the twenty steps of 8f reads it), nothing in it reaches a hash, a recording, a script or a scene, a packaged game never runs it (`BuildUI` hands a game to
`buildGameView` and returns before any of it; it is LINKED into every program that has a `SupersonicApp`, as the rest of the editor is: 24 `Supersonic::Placement::` symbols in
`SupersonicEngine` and none in `SupersonicHeadless`, measured with `nm`), and no `.spv` or `UPGRADING.md` entry moved (the card's item says none).

**What is arithmetic is not ImGui.** `editor/PlacementMath.{hpp,cpp}` is the rules with no window and no registry: `SnapValue`, `SnapMovedAxes`, `SnapActive`, `RelativeSnap`,
`PivotPoint`, `ApplyGizmoDelta`, `IsPlaneView2D`, `GizmoAxisMask`, `GridVisible`, `EmitXYGrid`, `RayPlane`, `ChooseDropPoint`, `SnapDrop` and `AabbEntryNormal`;
`editor/PlacementCommands.{hpp,cpp}` is what needs a registry (`PlaceAsset`, `LocalBounds`, `WorldBounds`, `SceneBounds`, `SelectionCentre`, `DropPointUnderRay`, `DropToGround`); and
`EditorCamera` gained statics beside `PanOffset` and `ZoomedHeight` (`AxisAngles`, `Orbit`, `DollyOffset`, `WorldPerPixel`, `FlySpeedAfterScroll`, `OrthoKeyPan`, `FrameBoundsFor`)
and the members that call them. `tests/test_camera.cpp` runs all of it (the suite count did not move). `InspectorPanel::RenderGizmo`, `EditorCamera::Update` and `EditorLayer`
only call them, and are what no suite runs: a real pointer is the local handoff's ([docs/planning/2026-12-19-s23-local-handoff.md](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-12-19-s23-local-handoff.md)).

**The gizmo.** ImGuizmo's translate snap rounds the CUMULATIVE delta from where the drag began, so an object at x = 0.37 with a step of 1 lands on 1.37, a lattice of its own and
not the grid. The gizmo is therefore given no translate snap, and the move it returns is rounded to the lattice here (`SnapMovedAxes`) on the axes the drag moved (by more than
1e-5 or by 8 ulps of the largest coordinate involved, whichever is more, so an object at x = 10000 is not frozen by the float's own rounding), in the frame of the entity's PARENT (so
the numbers the inspector shows are the rounded ones; the toolbar's World switches to the world's axes). In the world's frame (and under no parent) an axis the drag did not touch
keeps exactly the value it had; in a turned parent's frame it keeps it to the rounding of the world coordinates. A move that changed nothing returns what it was given bit for bit:
pressing a handle never jumps the object. **What the snap is, and is not:** the lattice is the parent's own, so under a parent that sits at a fractional position or is turned it is
not the drawn grid (the grid is the world's); the moved axes are those of the parent's frame (or the world's) and not the gizmo's own, so dragging along a turned object's own
arrow moves, and rounds, every axis the arrow has a component on; with the Center pivot it is the entity's ORIGIN that is rounded and not the pivot. A step with no float lattice
(its quotient overflows) returns the value as it was, never an infinity. Rotate and scale use ImGuizmo's own snap array (degrees, a factor), which is relative to the drag's start, as
the item asks of position only; ImGuizmo snaps the cumulative value, so on the click frame a scale of 1.0 under a step that does not divide it (0.3: 0.9) would resize on a bare
click, and `DragSnapGate` holds the snap back until the pointer has moved since the press. Ctrl inverts the toolbar's Snap while held; the
toolbar (Snap with a steps popup, Local or World, Origin or Center) is `EditorLayer::drawViewportOverlay`'s second row and is not saved anywhere. **ImGuizmo forces the scale
tool to the entity's own axes** whatever the space toggle says (`ComputeContext` is given LOCAL for a scale), so World changes move and rotate only.

The Center pivot draws the gizmo at the world image of the middle of the entity's local bounds (the render bounds, else its collider's box; none: the origin) and
`ApplyGizmoDelta(entityWorld, gizmoBefore, gizmoAfter) = gizmoAfter * inverse(gizmoBefore) * entityWorld` turns whatever the gizmo did into the entity's own move about it. With
the Origin pivot the gizmo IS the entity's matrix and the answer is `gizmoAfter` itself, so today's write-back is bit for bit unchanged; a gizmo that came back as it went in (the
click frame of a drag) moves nothing; a gizmo with no inverse moves nothing. A nine-slice keeps the Origin (S15's scale tool grows the box and puts the matrix's lengths back, and
a pivot at the middle of the box would move the origin). In the plane view of a 2D scene (an orthographic camera within half a degree of square to Z) ImGuizmo's axis mask hides the gizmo's axis that points into the screen
(`GizmoAxisMask(camera, localAxes, gizmo)`: ImGuizmo indexes the mask by the GIZMO's own axes, which are the world's in World mode and the entity's in Local mode and in scale, so for
an entity turned 90 degrees about Y it is its X, and for one tipped 45 degrees none), which for translate leaves the other two and the square between them, for rotate that ring only and
for scale those two (one mask serves all three; it is global state and is set on every call). A
Top view is square to Y and keeps all three axes. While Alt is held in a perspective view ImGuizmo is disabled (unless a drag is already in progress), because Alt + left drag is
the orbit.

**The camera.** `SetOrthographic(true)` squares the view to Front (yaw -90, pitch 0) unless it already is one of the six axis views, and restores yaw, pitch and position on
the way back. The axis views keep the distance to the pivot (Top and Bottom are 89.99 degrees because `CameraComponent::updateCameraVectors` has no right vector at 90): View >
Camera, Numpad 1, 3 and 7 (Ctrl for the other side), Numpad 5 flips the projection. The pivot is the selection's bounds centre, handed in every frame, else the point
`OrbitDistance()` ahead of the eye. Alt + left drag orbits (perspective only: a 2D view stays square to its plane), and starts on the CLICK with Alt already held (`EditorCamera::OrbitStarts`, with `PressEdge`), not
whenever both are down, so Alt touched in the middle of a gizmo drag does not turn the camera under it; the orbit turns the eye's offset from the pivot by the rotation
the camera actually made, so the pivot keeps its place on the screen even where the pitch stops short of the pole. The middle button pans in both projections at the
world-per-pixel of the pivot's depth and wins over an orbit; the wheel dollies toward the pivot (0.88 a notch; the depth is the pivot's distance along the view, held to 0.05..5000, else its distance from the eye when it is behind or abeam of it,
else 10, so flying past the selection does not leave a dolly of nothing) and, with the right button down, sets the fly speed (x1.2 a notch, 0.25..200,
shown in the statistics overlay and a View menu slider). Home frames everything drawn and switched on (`SceneBounds`: a visible renderable, active in the hierarchy; a scene that draws nothing falls back to every box there is), growing the far
plane when the scene is wider than it and bringing it back to the editor camera's 100 metres when a smaller scene is framed; a box with a coordinate past 10 million metres is refused
with a status line and the camera left alone (no float frames it). Home and End are also ImGui's keyboard-navigation keys, so the scene takes them only while the viewport is hovered or
focused (`SceneKeysApply`). **The W
conflict:** the 2D view's WASD pan used to need no button, so W panned the view up and set the gizmo to Translate in the same frame (the hotkeys stand down only while the right
button is down); `OrthoKeyPan` makes the pan keys need the right button and its latch, as the fly keys do. Alt + click does not pick, paint or start a collider handle.

**The XY grid.** In a plane view the ground grid draws nothing, so the editor emits one itself through `WorldShapes` (the depth-tested list the renderer consumes and clears in the
frame it draws), from the viewport half of `EditorLayer::BuildUI`: lines on the lattice of the snap step (X and Y), thinned by doubling the step until at most 64 cross the view (a
view 5000 units wide with a step of 0.001 draws a grid and not four million lines), every tenth heavier, the x = 0 and y = 0 lines coloured, at z = +0.01 toward the camera (Front)
or -0.01 (Back); where a lattice index would be past what an integer counts (the view centred 1e19 away) it draws nothing. `GridVisible(editing, gameMode, toggle, camera)` is the only gate: **editing, not a packaged game** (`BuildUI` hands a game to `buildGameView` and returns before
this half), View > XY Grid on, and a plane view. So Play, a packaged game and a `--screenshot` of a game never see a line, and `EditorLayer::GridLinesLastFrame()` is what
`tests/placement_host.cpp` prints. No shader, no blob.

**The drop target.** After `ImGui::Image`, the viewport accepts the content browser's `SUPERSONIC_PREFAB`, `SUPERSONIC_MESH` and `SUPERSONIC_TEXTURE` payloads (editing only). While
hovering, a cross in the overlay list shows where it would land; on release `PlaceAsset` puts the asset at `DropPointUnderRay`, selects it and `m_history.CommitIfChanged` takes
ONE undo step. The point is the NEARER of the physics hit (`PhysicsSystem::Raycast`, triggers off) and the first drawn entity's bounds along the ray (a plain mesh standing on a floor
is hit before the floor; a solid the ray begins inside is skipped, so an eye inside a room's volume drops on what is beyond it), else the ground y = 0 where it is met within the
camera's far plane (a ray near the horizon does not land a hundred kilometres away), else, in an orthographic Left or Right view (where the ground is edge-on), the plane x = 0, else
6 units ahead; in a plane view only the plane z = 0 counts, whatever a collider or a sprite says; a snapped drop rounds every axis but the surface's own. A prefab is placed with its root at the point, a mesh file becomes an entity with the inspector's `importMaterialOnResolve`, a texture an unlit,
transparent Quad sprite of the picture's shape (the longer side 1 unit; `ImageFile::Size` reads the header alone, and a file it cannot read is placed square). Edit > Drop to Ground (End) rests the bottom of the box round the selection AND everything that hangs from it (a group or prefab root has no box of its own; a switched-off child does not
count) on the first collider below it that is not part of that subtree, else y = 0 (down only; a second press is a no-op, and an entity sunk into a floor stays where it is). S23 adds no component and no path field, so `AssetRefs::Collect` (S31) enumerates a placed entity's files like any other, which `test_camera` holds.

**What is held and what is not.** `test_camera` holds every rule above against numbers worked out by hand (and each case was written against a stub and run red first); the
mutants of [docs/planning/2026-12-19-s23-mutants/README.md](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-12-19-s23-mutants/README.md) show which of them catch which defect. `tests/placement_host.cpp` runs the real editor with the grid and a placed
gizmo at rest and `--screenshot-ui` shows the draw (the grid-line count is 0 in Play, with the toggle off and in every view that is not a plane view), and `tools/verify-placement-host.sh`
holds that count in five runs (above 0 where the grid is drawn, 0 elsewhere, and the Play control really in Play), with eight controls and in a scratch project folder, which is the only thing that holds the one call in `BuildUI` that decides when the grid is emitted (it is not in `tools/check.sh`; the gizmo's
picture is not compared by anything automatic, because the statistics overlay prints the frame time: two mutants of the wiring survive for that reason, and the handoff's eyes steps are what stands in for them). **Not held by anything on the cloud box:**
a drag with snap on, an orbit (and Alt touched in the middle of a gizmo drag), a middle-button pan, a wheel dolly, a drop, a bare click on a scale or rotate handle under a step of 0.3,
a yawed entity's handles in a Front view in Local mode, Home and End with the hierarchy focused, Alt on a desktop whose window manager takes it, the numeric keypad, DPI, MSVC, a real GPU.

### 7s. Who is near: the spatial grid (HS1)

The queries of 7l answer about **colliders** and walk all of them. Units, projectiles and pickups are points with a radius and often carry no collider at all, and two
thousand of them asking who is near is four million tests a tick before any avoidance or targeting runs. `SpatialGrid` (`src/core/SpatialGrid.hpp`) is a uniform
grid for that: entries `{stable id, position, radius, 32-bit mask, handle}`, placed like a `NavGrid` (`NavBounds`: corner of cell (0, 0), cell size, XZ or XY plane),
filed by a counting sort on every `Build`, which replaces everything. `OverlapSphere`, `OverlapBox`, `NearestN`, `RaycastAll` and `CellWalk` (the cells a segment passes
through, for line of sight over a game's own map; a crossing within the float rounding of its two points of a lattice corner counts as through it, so two cell middles of a grid with a cell size of 0.1 walk the same cells as `NavGrid::LineOfSight` looks at) answer from it. `SpatialIndex` (`src/core/SpatialIndex.hpp`) is the registry's way in: it gathers from any range of
entities a game hands it, asks a callback for each one's `{radius, mask}` (no component is added and nothing is written to a scene), and answers in S3's vocabulary, a
`QueryFilter` in and entities and `RayHit`s out.

Three rules make it safe in a simulation. **Order is by stable id, never by insertion or cell order** (`SpatialKey`, the order of `EntityIds::Before`): every answer is
sorted by a total order over its own fields, so two registries built in different orders answer alike and fifty shuffled inputs are byte for byte equal. **Planar**: the
distances, boxes and rays are on the grid's plane and the third coordinate is ignored, so a lane or a map is one grid. **Nothing is outside**: an entry beyond the bounds is
filed in the nearest edge cell and a query is clamped the same way, so the bounds decide the cost and never the answer. It is a **snapshot** (an entity destroyed after
`Rebuild` is still in the answers until the next one) and it is in **no state hash**: it is built from hashed state by whoever uses it. The queries are `const`, so a
worker may query one built grid while others do (HS6 will), but not beside a `Build`.

Cost, measured on the cloud box by `spatial_bench` (GCC 13.3, Release, a 200 by 200 metre field in 2 metre cells; a shared machine, so read the shape and not
the number): a rebuild of 5,000 entries takes 0.1 to 0.2 ms and of 20,000 0.3 to 0.6 ms; a 6 metre radius query 1 to 5 µs; nearest-8 asked from a unit's own position 1.5 to
5.5 µs. A nearest-8 asked from far from every cluster is the dear case, 11 to 36 µs, because the search disc doubles until
it holds eight and overshoots into a whole cluster; a ring-by-ring search would be the fix if a game asks from empty ground often.

### 7t. Fast projectiles: a swept sphere a tick (HP1)

The solver integrates a body before it looks for contacts, so a body that begins a step within one step's travel of a thin collider is moved through it. At 60 Hz a 400 m/s bullet moves 6.7 m a tick. A projectile is therefore not a rigid body: a `ProjectileComponent` (`core/ProjectileSystem.hpp`) is a velocity, gravity scale, drag, radius, lifetime in ticks, layer mask, owner (`EntityRef`), pierce and bounce counts, restitution, whether triggers are hit and a push mass, and `ProjectileSystem::Update` moves it once a tick by sweeping a sphere from where it is to where it will be (`PhysicsSystem::ShapeCastAll`, so tile maps, hulls and heightmaps behave as for any other cast). It runs inside the tick's `physics` step after the solver's substeps, with the game tick as `dt`, and only for a registry that has the component: without one it creates no context entry and no pool, so nothing in an existing game, hash, replay or checkpoint moves. An entity with a parent or a dynamic rigid body is left where it is (the solver moves the second; the first has a frame the mover does not know).

**A tick of one projectile.** Gravity, then drag (`DetMath::pow`, as the solver's damping), then the sweep. With `hitTriggers` a trigger volume is a target like a solid (it is pierced or it stops the shot), with two differences, because it is no surface: nothing reflects off it, and one the shot started inside (a zone round a muzzle or a target) is reported as `Pierced` and gone through with no pierce spent. At a hit it pierces (while `pierced < pierceCount`), else reflects (while `bounced < bounceCount`, never off something it started inside; at most `kProjectileMaxBouncesPerTick` a tick, so a corner cannot hold the tick), else stops a `kProjectileSkin` short. A target it has pierced is not hit again for the rest of its life, ricochets included; of a tile map only the cell it passed, and any cell it starts inside, are left out, so a wall further along the same map is a new hit (a row of touching cells is one surface by the seam rule, 7q). The projectile, everything under it, the owner and everything under it are never hit. Two hits at the same distance are broken by `EntityIds::Before`, then the lower cell, and projectiles move in that order too, so neither depends on the registry's slots. A stopped or expired projectile is destroyed through `ScriptEngine::PendingCommands`, in the tick's `commands` step, so the layers and scripts of the tick still read it.

**Hits.** `ProjectileSystem::Hits(registry)` is this tick's list, `{projectile, other, point, normal, fraction, approachSpeed, part, isTrigger, startsOverlapping, outcome, surface}`, in the order the projectiles move. A held tick empties it, and a list made before the last scene load reads empty. A hit on a dynamic body with `pushMass > 0` pushes it (`AddImpulseAtPoint`, `pushMass` times the approach speed, along minus the normal); a trigger takes nothing.

**State.** The authored fields are in the scene and prefab (`"Projectile"`, which carries the current velocity); what a flight has made of them (`ticksAlive`, `pierced`, `bounced`, `stopped`, `passed`) is in the state hash and the Runtime checkpoint and not in the scene. A `Gameplay` save of a projectile in flight therefore restarts its counts.

**Not built.** A continuous-collision flag for dynamic bodies (the owner's decision: built if a game asks); a substep count per projectile (the path is one straight sweep a tick, so gravity's drop is integrated once a tick); events (a script spawns projectiles and reads this tick's hits through `ctx->projectiles`, 14.19); a sweep against where a moving target was, as against where the solver left it (so a target that moves farther than its own size in a tick can be missed, and a surface moving toward a shot, a platform or a door, can find it already inside and stop it, `startsOverlapping`, with its ricochets unspent); a broad phase for the casts, each of which walks every collider (HS2).

### 7u. Surfaces: what a collider is made of (HP14)

A surface is a number. `SurfaceId` (`core/SurfaceId.hpp`, `uint16_t`, 0 is "default") is a field of
`PhysicsMaterialComponent`, written to the scene as `"Surface": N` only when it is not 0, so a scene that
uses none is byte for byte what it was. It is per collider: a tile map, a heightfield or a hull is one
surface, not one per cell or triangle. A mesh collider may say more (below). It is not physics: the solver never reads it, the state hash does
not see it, and no query's answer or order moves with it. Restitution and friction of the same component
do what they always did, and an entity with a `RigidBodyComponent` keeps its own material for those two
while its surface still applies.

**Where it is carried.** Everything that says what was touched says the surface too: `RayHit`,
`OverlapHit`, `ShapeCastHit` (so a filtered query reports the surface of what passed the filter), the two
contact lists (`Contact::surfaceA` and `surfaceB`), a `ContactTracker::Event` (`surface` is the OTHER
entity's; 0 on an Exit), and a `ProjectileHit`. `PhysicsSystem::SurfaceOf(registry, entity)` answers it for
an entity a game has in its hand. A pending contact event in a Runtime checkpoint keeps it, as a twelfth
item of the event written only when it is not 0. The one `RayHit` that does not carry it is
`SpatialIndex::RaycastAll`'s (7s): it answers about a game's points and radii and not about colliders, so its
`surface` is 0, and `SurfaceOf` answers for the entity it names.

**Per triangle on a mesh collider.** `MeshColliderComponent::surfaces` is a list of `{name, surface}`
(scene key `"Surfaces"`, written only when not empty). The names are the asset's materials: a glTF material's
name, or the `usemtl` of an OBJ face. The built `TriangleMesh` keeps the name of each input triangle (a
degenerate one is dropped, so a kept triangle remembers which input it was), and it is not in
`contentHash`, since no step reads it. A ray, ray-all, overlap, shape cast and cast hook on the collider,
and so a projectile hit, report the surface of the triangle they met: the listed one, else the entity's
(an empty list, an unnamed triangle, a name not listed; a name listed as 0 reads 0). A primitive source has
no material names. The solver's contacts and the contact events still say the collider's surface.

**From a script** (14.19, the physics block): `surfaceOf`, `surfaceId` (a table name to its number; 0 where no table names it), `raycastSurface` and `shapeCastSurface` (a filtered query with the surface of what it met),
and `contactSurface` (the other side of a contact of the last solve). `contactSurface` answers with what the solver's contact carries: the collider's surface, or a compound part's, never a mesh triangle's.

**What a game does with it.** A surface table says what a number means: a JSON file, by default
`default.surfaces` in `assets/materials` (a folder an export copies; the engine's own project has no such
file), or the path a game gives `SurfaceLibrary::For(registry).SetPath`. It is read on first use and on `Reload`; a missing default file is
silent, a missing named one or one that is not usable is said once and leaves an empty table. The whole
file is refused for a bad entry, so a table is never half read.

```json
{
  "Version": 1,
  "Surfaces": [
    { "Id": 1, "Name": "metal", "ImpactEffect": "assets/prefabs/sparks.prefab", "Decal": "assets/materials/scratch.material",
      "FootstepCue": "assets/audio/step_metal.cue", "ImpactCue": "assets/audio/hit_metal.cue", "Penetration": 0.25 }
  ]
}
```

`SurfaceLibrary::Lookup(registry, id)` never fails (the entry, else entry 0, else a built-in "default" that
names nothing). The engine plays and spawns NOTHING from the table: the entries are paths and a number, and
a game's script or layer hands them to `Effects::Play`, the decal or the cue library itself, from a hit's
`surface`. `Penetration` is data only; the projectile mover does not read it. The table is not in the scene,
the manifest, the state hash or a replay, and is not watched for changes on disk (`Reload`). The inspector
edits it (the Surface combo of a Physics Material, and its "Surface table" tree) and Save writes it. Save
never writes over a file the table was not read from (`SurfaceLibrary::CanSave`): a file that was refused
or could not be read, or one put there after it was found missing, would be replaced by an empty or a
partial table, so Add and Save are off in the inspector until it is fixed or removed and reloaded.

### 7v. Curves and paths: splines and path followers (HU8)

A curve is a value (`core/Spline.hpp`): a list of points read as a polyline, a uniform Catmull-Rom spline, a
chain of cubic Beziers (anchor, two controls, anchor, ...) or a Hermite curve (point, tangent, point, tangent,
...). `SplinePath::Build` measures it once with 32 chords a segment; a distance is turned into a parameter
inside its chord and the curve itself is evaluated there, so a sampled point is on the curve and the speed
within a chord varies by as much as the curve's own parameter speed does over a thirty-second of a segment
(a few per cent on a strongly bunched Bezier). A list with no segment, or whose length overflows a float, is an
empty path; zero-length stretches and repeated points are stepped over; a list is cut at 4,096 points. The
arithmetic is IEEE `+ - * /` and square roots, so it gives the same bits on every machine, and
`tools/spline_ref.py` transcribes it to make the golden samples `test_spline` holds.

`SplineComponent` (`core/SplineComponents.hpp`) is a curve in an entity's local frame: moving, turning or scaling
the entity moves the curve (a Hermite tangent is a vector, so a move leaves it alone). `PathFollowerComponent`
moves its entity along a path: its `route` (world points) if it has one, else the spline of the entity `spline`
names, else its parent's; never its own. `PathFollowerSystem::Update` runs once a tick in the `physics` step,
after the moving platforms, so a hit-stop, a pause or a smaller time scale (fewer ticks) slows or stops it with the rest of the world, and a held tick stops it. It is two passes (compute,
then write) so that the order of the entities does not show. A kinematic body is moved by
`PhysicsSystem::MoveKinematic`, so a crate on it is carried; a static or bodiless entity has its Transform written
(in its parent's frame); a dynamic body is left to the solver with one warning; a `NavAgentComponent` on the same entity is left alone while there is a path (12d). A kinematic body UNDER a parent is written in that frame too, from the parent's own matrix composed from its locals and not the per-frame world cache `MoveKinematic` reads (which is a frame old within a frame's ticks, and would take the follower off its path by as much as the parent moved), with the velocity of its motion within the parent, as a moving platform's is. A parent with no way back into its space (a zero scale) leaves the follower where it is and at rest, its distance unmoved, until there is one. `Loop` that crosses the seam of an
open path teleports (and snaps the interpolation), and so does any distance that is past the end of the path when a tick begins (a path cut shorter under its follower, a finished `Once` follower made a `Loop`): it is put there, with no velocity; `PingPong` turns round; `Once` stops and says `finished`.
`facing` turns the entity about Y (`Yaw`: local +Z along the travel) or Z (`Angle2D`: local +X), by `DetMath`.

The follower's state (distance, direction, finished) and what a script may write (speed, mode, facing, the
spline it names, its route) are in the state hash and in the scene, so a save brings a walking unit back where
it was and `Distance` doubles as a start offset. The curve is authored and is not hashed. Unlike
`MovingPlatformComponent`, whose progress is not serialised, a follower's is.

A game feeds a navigation path to a follower with `PathFollowerSystem::FollowRoute(registry, unit,
route.waypoints, speed, options)`: the unit's own position is put first (`fromEntity`), `offset` lifts the cells'
middles to the unit's half height, and the route is walked as a polyline. There is no script ABI block for it:
a script writes the component's fields, and a game calls the native function.

With the Path tool (`P`) the editor draws the selected curve (or the path a selected follower walks) and drags its
points, controls and tangents (`editor/SplineEdit.cpp` is the arithmetic, `editor/SplineGizmo.cpp` the ImGui layer).
Nothing draws a curve in a game.

### 7w. Compound colliders: several shapes on one body (HP12)

A `CompoundColliderComponent` is a list of parts on one entity, each a box, a sphere or a capsule with its own centre, rotation, size, trigger flag, layer, mask and surface, all in the entity's local space
(`Components.hpp`). `core/CompoundCollider` is the one place that places the parts in the world and makes the body's mass, and the solver, the queries, the debug view, picking and navigation read it, so
that what collides is what is queried and drawn. The entity collides as its compound only when it has no Box, Capsule, Sphere, Hull, Heightfield, Mesh or Tilemap collider (`CompoundCollider::Active`;
those win, in the order they always did), and only the first 32 parts are used. An entity without the component is stepped bit for bit as before: `physics_bench`'s checksums and the replay pins did not move.

**One body.** A dynamic compound has the `RigidBodyComponent`'s mass, split by the parts' volumes over its solid parts (over all of them when every part is a trigger), and the inertia of each part about
the centre of mass by the parallel-axis term. It turns about that centre and not about the entity's origin: contact arms, impulses, a radial impulse, one-way tests and a joint's two ends are measured from
it, and a turn writes the entity's position so that the centre stays where the turn left it, honouring the linear locks. The parts never collide with each other, a positional correction moves all of them,
waking one wakes the body, and `physics` counts it once.

**Who was touched.** A `Contact` names the parts (`partA`, `partB`, `kNoPart` for a single collider) and a `ContactTracker::Event` the other body's `part` and the entity's own `selfPart`, with one event a pair
of entities: a solid part's touch beats a trigger part's. A part's surface is its own when set, else the entity's. A Runtime checkpoint writes the numbers only where they are set, so a world without
compounds writes what it did.

**Queries** (rays, overlaps, points, shape casts) see every part, filter by that part's layer, mask and trigger flag, and answer once for the entity: the nearest part for a ray or a cast, the deepest
for `OverlapShapeHits`. `RayHit` carries `part`. `QueryFilter::ForMover` takes the first solid part's layer and mask, and a projectile that passed a compound passes all of it.

**The rest.** The editor's inspector lists the parts (shape, centre, rotation, size, trigger, layers, surface, add and remove), a click picks each part by its own shape (a drawn entity by the box round
them), the Debug Draw view outlines each, navigation stamps each part as the single collider of its shape would be (a capsule only with `NavStampOptions::capsules`), and the scene codec writes them as
`"CompoundCollider": {"Parts": [...]}`.

**Not built.** Script ABI calls and part numbers in scripts, viewport handles for the parts (the Collider tool shows a compound and edits none of it), a `CharacterController` with a compound (it needs one
collider), hull parts, a mass or a density per part, and a friction or restitution per part (the entity's material speaks for all).

### 7x. One order for the walks a tick makes (HS18)

A view walks its pool from the back, and a destroy moves the last element into the hole (EnTT's swap and pop). So the order the entities were made in, what was destroyed and made again, and the order a slot load
remade them in all decide what `for (entity : view)` sees first. Most passes of a tick do not care, or already order what they walk by id; the ones below did, so the same ids and state could compute different
ticks. Two switches in `PhysicsSettings`, both off, both written to a scene's `"Physics"` block and folded into the state hash only when on, make those passes walk ascending by `EntityIds::Before`
(`core/CanonicalOrder.hpp`, one `Walk` that is the view's own iterators when off and a sorted copy of them when on). With both off no order changes: every pinned value, checksum and recording is what it was.

- **`canonicalOrder`**: the solver's gather (one walk a collider kind, the kinds in the order they always were), the joint list (so joints of one `solveOrder` solve by id) and the joint waking pass; the eight walks of
  the queries and `TerrainPick`'s (kind by kind and by id within a kind: a tie goes to the first kind gathered, a box before a capsule, sphere, hull, terrain, tile map, mesh or compound, and then to the lowest id of that kind, and a list comes out the same way; a `TerrainPick` tie is between terrains, so to the lowest id); the contact **Exits**, which come in the order their contacts came the tick before (the broad phase's sweep along x, by id only where two bounds start at one x, and so not by id), whatever
  `sortedContactExits` says (it sorts by handle, which is history too), destroyed partners included; what a full sprite event list drops (the highest ids); and a tie between cameras in `FindPrimaryCamera` (of one priority, or with none primary), which the camera rigs and a script's camera calls act on in the tick (the lowest id).
- **`canonicalScriptOrder`**: the order scripts run in, so which script draws first from a shared stream, reserves the next spawn's id or writes a velocity does not depend on the pool.

Ordered by id whatever the switches say: projectiles, ragdolls, root motion, hit boxes, camera rigs, the character controller's ties, orders, nav agents, formations, AI agents, vision, the spatial grid, lookups by name
and group, and the sprite event list itself. Not ordered, because no tick reads it back: particles, the effects world, decals, audio and the consumers of the animation event lists. UI hit testing among elements of one
layer and z stays in view order, which is the order they are drawn in.

**What a game does.** A layer or script that walks a view and then spends a budget, draws from a shared stream, takes "the first" or writes what another entity reads orders the walk itself, with `EntityIds::Before`. The
switches mint no ids: a world wants one on every entity (a scene saved with ids, or `EntityIds::Attach` before it is built), and an entity without one is ordered by its slot number, which is history. Turning a switch on
changes what a scene computes, so it is a re-recording of a baseline that holds it.

### 7y. Many queries over a world that is standing still: the query index (HS2)

A query of 7l looks at every collider. In a world of 2,300 of them a ray costs about 125 µs and 200 rays and 50 overlaps cost 31 ms, against a step of 0.6 ms
(`broadphase_bench`, the cloud box). `PhysicsQueryIndex` (`src/core/PhysicsQueryIndex.hpp`) is for that: `Build(registry)` files every collider's bounds in a grid,
and it has the queries of 7l as members, `Raycast`, `RaycastAll`, the four overlaps, `ShapeCast`, `ShapeCastAll` and `IsGrounded`. On the same world the build takes
0.26 ms and the same rays and overlaps 0.17 ms, so it pays for itself at about three queries.

**The answers are the walk's: element for element, in the same order, to the same bits.** It is not a second query layer. The walk was split into one emitter a
collider kind and the query bodies were written over a source of emitted shapes; the walk and the index are the two sources. The index's grid only leaves out
colliders a body would have rejected: each box it is asked with is at least as large as the test it stands in for (the ray's slab, the probe's box, a cast's swept box
grown by the tolerance of the largest coordinate filed). Terrain is asked by every query, because its bounds are no superset of its surface, and the legacy
`approximateShapes` queries ask about every collider, because the old shapes are not held by these boxes. `test_queryindex` compares the two on 1,400 random worlds
of every collider kind, byte for byte, the cast hooks' call sequence included.

**It is a snapshot, and only a caller's.** Between `Build` and the last query nothing may change a collider or where it is: no transform, collider, parent,
activation or canonical-order change, no step, nothing added or removed. What is destroyed or loses its collider after `Build` is left out and is never a crash;
nothing else is noticed. So the use is once after the step and before a tick's queries. `PhysicsSystem`'s own queries do not use one, no engine system builds one,
a script has no call for it (no ABI block), and it is in no state hash and no save.

The grid (`core/BoundsGrid.hpp`) is two-dimensional, on the two axes along which the colliders are most spread (X and Z for a map, X and Y for a side view), with
about one box a cell. A box a long way off, one over more than 64 cells and one with no finite or ordered corners are kept in lists that every query it can concern
reads. A ray is walked column by column.

### 8. Concurrency

The engine is single-threaded by default and parallel in three places. `JobSystem`
is a queue, N workers and one pending counter — no work stealing and no job
graph, because nothing here needs one and a scheduler nobody can reason about is
worse than a loop.

**The pool.** `JobSystem::Initialize(0)` asks for one fewer worker than
`hardware_concurrency`, and never fewer than one, leaving a core for the thread
that submits the work — which is also the thread that records Vulkan commands. A
second `Initialize` is a no-op, so a subsystem can bring the pool up lazily
without coordinating with anyone. `SupersonicApp` brackets it deliberately:
`Initialize` runs before `initECS`, because mesh generation already dispatches,
and `Shutdown` is the last thing the destructor does, after the renderer, device
and window, because a worker holding a reference to any of them would otherwise
outlive it. `Shutdown` drains outstanding work before it joins, for the same
reason. The statistics panel prints `Workers: N`, or `Single-threaded` when no
pool is running.

**The fence is one counter, not one per dispatch.** `Wait()` means "everything
submitted so far has finished", not "my dispatch has finished". `ParticleSystem`
exploits that on purpose — it dispatches every emitter's integration and then
waits once, so several emitters overlap instead of being handled one after
another. It is only benign because every dispatch site is on the main thread.

`Wait()` does not block or sleep: it runs queued jobs itself and yields when there
are none, so a wait from the main thread does not idle a core through a dispatch
it issued. Because the counter is global, it must never be called from inside a
job — it would spin on a counter that its own unfinished group is holding down.

**Where work is actually dispatched.** Three subsystems, in four passes, and
nowhere else. Physics, animation and pose evaluation contain no `JobSystem` call
at all.

| Site | Unit | Group | Why the writes cannot collide |
|---|---|---|---|
| `TerrainGenerator` vertex pass | one vertex | 4096 | every vertex is a pure function of its own grid index; `out.vertices` is resized up front and written by index rather than appended |
| `TerrainGenerator` index pass | one quad | 4096 | each quad owns exactly six index slots, so the winding order is identical to the serial version rather than depending on completion order |
| `MeshData::computeTangents` | one vertex | 2048 | each iteration reads its own accumulator entry and writes its own vertex |
| `ParticleSystem` integration | one particle | 512 | each particle reads and writes only itself, and the emitter fields it consults are read-only by then |

They share one shape: **the destination is sized before the dispatch, and every
job writes only at its own `jobIndex`.** No job appends, resizes or allocates into
shared storage. Where a pass cannot be written that way it stays serial next to
one that can — the tangent *accumulation* loop is untouched because several
triangles add into the same vertex slot, and particle *spawning* is untouched
because it resizes the particle vector (its draws are stateless now, `RandomService`, 8c, and no longer a shared generator). Integration
is where the cost is anyway: it touches every live particle every frame while
only a handful spawn.

**Captures must outlive the fence, and this is where the real bug was.**
`computeTangents` captures `tan`, `bitan` and `this` by reference, and all three
are gone the moment the function returns. Without the `Wait` the workers write
into freed memory and every caller reads `vertices` while they are still being
written. Nothing caught it locally, because reaching the parallel path needs
*both* a running pool *and* a range longer than one group: `Dispatch` runs inline
when there is no pool, and also when the whole dispatch is a single group, since
handing one group to a worker and then waiting for it costs more than doing it on
the spot.

**What is deliberately not parallel.**

- **Collision response.** The narrowphase loop carries an explicit
  iteration-to-iteration dependency, not a vague hazard: after a positional
  correction it writes the shifted centres back into the cached bodies so the
  pairs still to be resolved *this step* see them. A body wedged between two
  others would otherwise be pushed twice as far as it should be.
- **Command recording.** `VulkanRenderer` creates one `vk::CommandPool` and hands
  it to `MeshRegistry` and `TextureRegistry` as well; the only other pool in the
  engine is the transient one `ThumbnailCache` owns for its one-shot uploads.
  Every command buffer allocated from either is primary — there are no secondary
  command buffers anywhere. Vulkan command pools are externally synchronised, so
  this is a hard constraint rather than a preference.
- **The transform hierarchy.** `UpdateWorldTransforms` resolves iteratively and
  memoises up the parent chain — a child's world matrix is only correct once its
  ancestors are resolved, which makes iteration order a data dependency. Since S17
  each entity also remembers its own last computation (`TransformMemoComponent`),
  per entity and keyed by the bits it was computed from, so it adds no order.
- **Scripts.** `ScriptEngine::Update` iterates the `ScriptComponent` view and
  hands every script raycast, animation and UI function tables that each carry
  the registry pointer, so a script can query the physics world and mutate
  components on any entity in the middle of that iteration.

**The inline fallback is what keeps the tests repeatable.** With no pool running,
`Dispatch` runs the loop on the calling thread, so a caller never has to check
first and a headless test or a packaged tool needs no special case. No suite
except `test_jobs` and `test_meshgen` starts a pool, so every other one takes the
inline path and runs in a fixed order. `test_meshgen` starts a four-worker pool
for one case and requires that a 128×128 terrain built with workers is
bit-identical to the same terrain built without them — position, normal, UV and
tangent on every vertex, and index for index — which pins determinism rather than
merely "it did not crash".

**What `test_jobs` pins.**

| Invariant | How it is pinned | What breaks without it |
|---|---|---|
| Every item runs exactly once | 10,001 items in groups of 128 — a count deliberately not a multiple of the group size | an off-by-one at the tail silently loses a vertex |
| `Wait` is a real fence | 20 repeats, each summing the results immediately after the fence with no further synchronisation | a fence that is merely usually correct passes once and corrupts a mesh later |
| Item *i* lands in group *i / groupSize* | 1000 items in groups of 100, each recording its `groupIndex` | `groupIndex` would be worthless as a key for per-group scratch space |
| A throwing job still decrements the counter | one job throws at index 7; the pool must remain usable afterwards | a leaked counter hangs every later `Wait` — a frozen engine rather than the exception that caused it |
| Degenerate arguments are harmless | `jobCount` 0, `groupSize` 0, a null task | a zero group size divides by zero computing the group count |
| `Initialize` is idempotent and `Shutdown` is safe twice | a second `Initialize(8)` must leave the thread count alone, and the pool must then come back up cleanly | a second pool spun up while the first is still running |
| Work genuinely spreads | distinct `std::thread::id`s are counted, not elapsed time | a timing test that fails spuriously on a slow machine and passes on a fast broken one |

**Profiling across a dispatch.** `Profiler` is deliberately not thread-safe and
not nestable — its accumulator is a plain array behind a function-local static.
Every zone brackets a call made from the main thread, in `Run()` or in a phase of the driver `Run()` calls (`Physics`, `Sprites`, `GameLayers` and `Scripts` are scopes of `SimulationDriver::Simulate`), so a worker's
time is accounted to **the zone that dispatched the work and waited on it**, which
is the number that matters to a frame. `Particles` covers `ParticleSystem::Update`
including its integration jobs, and `ResourceSync` covers the terrain and tangent
passes, because `RenderSystem::SyncResources` is what reaches
`MeshRegistry::Acquire` and therefore mesh generation. Mesh generation during
`initECS` happens before the loop and is timed by nothing.

**Threads that exist but are not the pool.** `AudioEngine`'s ALSA backend spawns
its own writer thread, which pulls from `AudioMixer` while the main thread adds
and stops voices — that is the entire reason `AudioMixer` is mutex-guarded. Since
S10 the Windows backend does the same: it spawns a small feeder thread that tops
up three 10 ms buffers of one XAudio2 source voice from `AudioMixer::MixInt16`
(it used to spawn none and construct no mixer, with XAudio2 summing per-sound source
voices internally; that second implementation is gone). AAudio and CoreAudio pull
from their own callback threads. `AudioMixer` itself is
compiled on every platform — it carries no platform header, which is what lets
`test_mixer` exercise it without an audio device. `Log` is mutex-guarded too, and
its state is a function-local static specifically because a namespace-scope one
would race static initialisation against the first subsystem that logs during
construction, which on this codebase is `JobSystem::Initialize`.

**Limits, stated plainly.** One global counter means there is no way to wait on
one dispatch while another is still outstanding. There is no work stealing, so a
group that takes far longer than its neighbours is never redistributed. And
`Execute`, the single-task entry point, has no call site in the engine at all —
only `test_jobs` exercises it.

### 8b. The seam a game lives in

The engine was an application with an editor fused into it. `SupersonicApp`
owned the registry privately and the frame was a closed sequence of calls to
engine systems, so a game built on this had two options: edit
`SupersonicApp.cpp`, or express its logic through the script plugin's C ABI —
which is deliberately POD-only and is not where a simulation's own data
structures belong.

An **`EngineLayer`** is a peer rather than a subsystem. It gets the registry, it
is called at two defined points in the frame, and the engine assumes nothing
else about it.

| | when | delta | for |
|---|---|---|---|
| `OnFixedUpdate` | inside the physics loop, after the step | always `kFixedPhysicsStep` | simulation, and anything that must be reproducible |
| `OnUpdate` | after the engine's per-frame systems, before world transforms resolve | real elapsed time | interpolation, input, camera — anything keeping up with the display |

The fixed callback runs *after* physics in the same step, so a tick reads the
positions that step produced rather than the previous one's. The per-frame one
runs *before* the transforms resolve, so a layer that moves something has it
rendered this frame rather than next.

`LayerStack` runs layers in push order and detaches them in reverse — the only
safe order when they were pushed in dependency order. There are no priorities:
a game that needs its systems sequenced pushes them in sequence, which it knows
and the engine never could. The stack is walked by **index rather than by
iterator**, because a layer may push another from inside its own tick and that
reallocates the vector being walked; with an iterator the test for it hangs
rather than fails, a dangling iterator being what it is.

**Being told the scene was replaced.** A scene load, an editor undo or redo, Stop
after Play and a New scene all clear the registry and refill it from a file, so every
entity handle a layer kept now names nothing - or, EnTT recycling slots, something
else - and a layer was told nothing: only the editor was. `EngineLayer::OnSceneChanged`
is the notice, and `LayerStack::SyncScene` drives it from the registry's
`SceneGeneration` (every successful load bumps it): each layer stores the generation it
was last told, `SyncScene` calls the callback for every layer whose stored one differs,
once however many replacements there were, in push order and by index (so a layer pushed
from inside the callback is walked and handled), and `Push` records the current one
*after* `OnAttach`, so a layer is not told about the scene it was built for. The check
lives in `LayerStack` and not in `SupersonicApp` because no suite can construct the app;
the app owns the one call, once per frame before the tick loop, and that one call covers a
game's `loadScene`, a New scene, undo and Stop with no wiring at the sites that cause them.
No pre-physics hook exists (`OnPreFixedUpdate`): nothing needs one yet.

**Under a pause, a freeze or a hold.** The table above is the frame as it runs at real time. The
game's `TimeControl` dial (8c) changes how many ticks a frame runs and, for the world hold, which
parts of a tick run - never the order of what does. A paused frame runs no tick and still calls
`OnUpdate` with the raw delta, which is why a pause menu is a layer's `OnUpdate`. A held tick runs
everything except the engine's own physics, sprite flipbooks, scripts and contact tracker: the
layers' `OnFixedUpdate`, the input recording, the event queue's tick and the interpolation brackets
all still happen, so a tick-driven menu runs under a hold and can release it, and the checkpoints
of a recording fall where they always did. Two of those need a word, because the systems that make
them are the ones skipped. *Events:* scripts do not run under a hold, so a held tick delivers
nothing (`EventQueue::BeginTick(registry, held)`): `Current` is empty, what is pending stays pending
and in the hash, and `Emit` stays legal for a layer, whose events join the wait. The first tick after
the hold delivers all of it to layers and scripts alike, which is how "emit `boss_dead` and ask for a
hold in the same tick" is heard; a tick that delivered and then cleared would have shown the events to
the layers alone and thrown them away before any script could read them. *Contacts:* the tracker is
not fed (an empty list would report an Exit for every pair that is merely held) and is told the tick is
held (`ContactTracker::HoldTick`): every pair that was touching reads as a Stay, no Enter or Exit is
delivered a second time to a layer that reads it on every held tick, and the first real tick after
diffs against the pairs the hold began with. The order inside a tick is then: `RecordingSession::Step`, the
dial's `BeginTick` (what the tick runs, and `inTick`), the event queue's `BeginTick`, physics, the
clock (which counts a held tick and counts it as held), flipbooks, the contact fold, the debug view's
copy and the contact tracker (above the layers since S1: a layer reads THIS tick's events), the layers'
`OnFixedUpdate`, scripts, the queued commands, the event queue's `EndTick`, interpolation's
`EndTick`, and the dial's `EndTick`. A hold asked for in tick k takes effect on tick k+1.

**Names, groups and events.** Three things a game needs to say "every enemy" and "the door was
opened", none of which the engine had a place for (the only identity was `TagComponent`, one
display string, and the only event source was the per-entity contact list).

- *Groups.* `GroupsComponent` holds sorted, unique, non-empty names; every mutator keeps that, the
  codec writes it only when non-empty (after the tag, so a scene with no groups is the file it
  was) and its reader normalises what it reads, because a scene edited by hand or merged can
  carry `"b", "a", "b"`. They travel with a prefab and an editor duplicate (the same `Write`),
  are in every undo step, and are in the state hash (as the sorted names; insertion order is not
  state). `TagComponent` stays the name, with no rename API and no uniqueness rule, and stays
  OUT of the hash: a game that renames at run time and looks up by name registers a
  `StateHash` contributor for it, or a replay cannot see that the lookup would have answered
  differently. `EntityLookup` is the native side (find by name, find in group, add and remove);
  it scans, in the canonical order above.
- *Events.* `EventQueue` (in the registry's context, made on first use) has three rules, each
  the answer to a way delivery could depend on something that is not state. **One tick later:**
  an event emitted during tick T is delivered during T+1 to native layers and scripts alike
  and to nothing in T, because delivering it to scripts that run after the emitter would make
  what they see depend on script order, which is component-add order, which a restored world
  does not share with the live one. **A total order:** the delivered list is sorted by
  (source, target, kind, name, the value's bit patterns); sorting by source alone leaves two
  events from one source in emission order, and emit takes the source as an argument, so two
  scripts can share one; a key over the whole record has no tie that can be seen, and the price
  is that emission order is not preserved (put a counter in `value[0]`). **Only inside a tick:**
  `Emit` is legal between `BeginTick` and `EndTick`; from `OnUpdate` or the UI pass, which run
  once per frame, it is refused, counted (`Dropped`) and logged once per tick boundary (the
  "already logged" flag is re-armed by `BeginTick`, so a frame that ran no tick adds no second
  line), because an event emitted there would be delivered on a tick that depends on the frame
  rate. A source that lives in the frame (audio finished, a UI value changed, an animation
  event) latches per tick and emits from the tick, as `UIInput` latches clicks. The queue is
  bounded at 4096 events a tick (the rest dropped newest-first, counted, logged once per tick;
  which of an author's own events are kept past the bound follows the order they were emitted
  in, which is the one hazard of reaching it, but a script's queued destroys emit their
  `ENTITY_DESTROYED` in id order, so the engine's share does not follow script order); it holds
  raw stable ids and never the ABI's tokens, which carry the scene generation, and converts only
  in `at`.
- *Where the two calls sit.* `SupersonicApp` calls `EventQueue::BeginTick` once per tick
  immediately AFTER `RecordingSession::Step` (the checkpoint hash, which must see what the last tick
  emitted still pending, and the recorded or replayed input) and before physics, and
  `EndTick` after `ScriptEngine::ApplyPendingCommands`, the last thing in a tick that can emit
  (a script's queued destroy emits `ENTITY_DESTROYED`, naming an entity that is gone by the time
  it is read; a native `registry.destroy()` and `registry.clear()` emit nothing). No suite can
  construct `SupersonicApp`, so the placement is reviewed against the tick's order, and
  `tools/verify-replay.sh --scene assets/scenes/SignalDemo.scene` shows part of it: it records
  and replays a real plugin emitting and listening, and catches a corrupted checkpoint. Replaying
  the correct recording with `BeginTick` removed, or moved above `RecordingSession::Step`, diverges at tick
  60; with `EndTick` moved above `ApplyPendingCommands` it diverges at tick 120; **with `EndTick`
  removed it does not diverge, and nothing else here catches that, so `EndTick`'s placement is a
  review item** (docs/planning/2026-11-28-s6-local-handoff.md has the numbers). The replay does
  not hold the delivery ORDER of events, nor a delivery one tick late: its four checkpoints
  (ticks 0, 60, 120, 180) fall where a shift of one tick leaves the listeners' tallies the same,
  and its listeners' tallies do not depend on the order two events arrive in; `test_events` holds
  both, on the functions.
- *What is hashed.* The events emitted in the last tick and not yet delivered (`Pending`), folded
  commutatively (one mixed value per event, summed, with the count) so emission order is not
  state, and only when there are any; each entity's sorted group names. A synthesized
  `SCENE_LOADED` - the first tick after any scene replacement is told, once, by an event derived
  from `SceneGeneration` - is in neither the queue nor the hash. A scene replacement (a load, an
  undo restore, Stop) clears what is pending.
- *Ordering note.* Since S1 `ContactTracker::Update` runs BEFORE the native layers in a tick (the
  `tracker` step stands above `layers` in 8f, with the contact fold and the debug view's copy),
  so a layer reading the tracker and a script, which runs after the layers, read the SAME tick's
  contacts; before S1 the layer read the previous tick's and the script the current one. Events do
  not change that: a layer and a script read the same list.

What a layer can read from the registry's context, besides the registry itself, is listed
on `EngineLayer`: `ContactTracker*`, `SceneManager*`, `WindowControl*`,
`RenderScaleControl*`, `WorldShapes*`, `ScreenOverlay*`, `UIImageStore*`, `MeshRegistry*`,
`TextureRegistry*` and a read-only `const RenderSystem::Stats*`, each published by
`SupersonicApp` next to the comment that says why. The real registry is handed out and not
a wrapper, deliberately (below).

`SupersonicApp::Registry()` hands out the real registry. Deliberately: an ECS
whose registry is private is an ECS only its author can use, and every
alternative — a wrapper re-exporting a chosen subset, a message queue, a
component registration API — is a smaller EnTT that a game has to learn instead
of the one it already knows.

Two couplings were cut alongside it. The renderer no longer includes
`editor/Theme.hpp` or `editor/EditorFonts.hpp`; the UI style arrives as a
callback the application supplies, because the renderer is the only thing that
knows *when* fonts may be added — after the ImGui context exists and before the
Vulkan backend initialises — and is not the thing that should know what a font
is. And the editor's ground grid is drawn only when there is an editor: it sat
at the end of the scene pass with nothing in front of it, so a packaged game
opened on its own level with the grid and the origin axes drawn across it.

**Changing level.** `SceneManager` performs the load, and for a long time
nothing outside the editor could reach it: it was a private member of
`EditorLayer`, `EngineLayer` is handed only the registry, and the plugin ABI had
no scene entry. A packaged game therefore opened whatever the manifest named
and stayed there for the rest of its life — no menu to level, no level to level,
no restart on death — against a class whose entire job is to perform exactly
that transition.

It is owned by `SupersonicApp` now and published into the registry context (by `SimulationDriver::PublishContext`, once, at the start) as
`SceneManager*`, the same way `ContactTracker*` and `AudioEngine*` are, which is
how anything holding the registry reaches a service it cannot otherwise see. A
pointer rather than a value, because a scene load CLEARS the registry it would
have been stored in; `entt::registry::clear()` empties the component pools and
the entity list and leaves the context alone, and a test pins that, because a
script calling `loadScene` twice depends on it.

The load stays deferred, and the deferral is the whole design: `RequestLoad`
records the wish and `ApplyPending` performs it after the frame's iteration has
finished. A script runs inside a view over the registry, so a load performed
where it was asked for would invalidate what the caller is walking. The editor
keeps only what is genuinely its own — dropping a selection that names an entity
in a scene that is gone, and resetting an undo stack that describes one.

**Changing the window.** The size was decided once, before the window existed,
and after that only the player dragging an edge could touch it: a layer cannot
reach the `Window`, so the "Fullscreen" line on a game's options screen had
nothing to call, and neither did a resolution list. `WindowControl` is published
as `WindowControl*` beside `SceneManager*`, for the same reason and in the same
shape:

| | |
|---|---|
| `IsFullscreen()`, `WindowSize()` | what the window is now — the size in screen coordinates, which in game mode is the render resolution |
| `DisplayModes()`, `DesktopMode()` | the 8-bit-per-channel modes of the monitor the window is mostly on, smallest first, each once; and the mode it runs at now, which is what fullscreen opens at (while `SetFullscreenMode` has switched it, the desktop's mode it goes back to). Read live, so call them when a menu opens |
| `SetFullscreen(bool)` | cover that monitor at its current mode, or go back to the windowed size and position (maximised again if it was) |
| `SetFullscreenMode(w, h)` | opt-in: cover it at a mode of that size, switching the display - at the desktop's rate where the monitor offers the size there, else the highest; the desktop's own size is its own mode, no switch. Changes mode in place when already fullscreen. Refused for a size the monitor neither lists nor runs at |
| `SetFullscreenMode(w, h, rate)` | opt-in, the same with a rate: `kHighestRefreshRate` (the highest the size is offered at, the desktop's own mode a candidate at its size) or a number of Hz (exactly that, else refused as an unlisted size is). `kDesktopRefreshRate`, the default, is the call above. `RefreshRatesAt(modes, desktop, w, h)` lists what a size is offered at, for a menu |
| `SetWindowedSize(w, h)` | the windowed size; while fullscreen, the size it comes back at. Refused outside the manifest's 64..16384 |
| `SetWindowedSize(w, h, true)`, `FitWindowToMonitor(fraction)` | opt-in: the size centred on the monitor's work area, title bar kept on it (while fullscreen, the whole rectangle it comes back at); or the largest size of the monitor's own shape within that fraction of the work area, centred - a game's "automatic" window. One request with `SetWindowedSize`, the later wins. `GameManifest::fitWindowToMonitor` (set by a game's main, not in the manifest's text) fits a windowed start before the first swapchain |
| `SetPreferredRefreshRate(rate)` | opt-in, where the platform chooses the rate for the app: Android asks the activity for the display mode of that rate at the current resolution (`preferredDisplayModeId`) and, from API 30, sets the surface's frame rate, again on every new surface. The desktop takes it and does nothing (fullscreen's rate is its mode's) |
| `SetCursorVisible(bool)` | the same request as `Input::SetCursorMode(CursorMode::Hidden)`, made through it — see §6b |
| `SetPresentPreference(p)` | how frames reach the screen: `Auto` (today: Mailbox where the surface offers it, else FIFO), `Vsync`, `Adaptive`, `Uncapped`. The swapchain is rebuilt once, by the path a resize takes, and only when `p` differs from the preference it was built with; a request equal to what is in force costs nothing, so a settings row may ask every frame (alternating two every frame would rebuild every frame and draw none: the frame a rebuild happens in is not drawn) |
| `SetFrameRateLimit(hz)` | 0 (none, the default) or 15 to 1000, else refused with an error and nothing latched. Held by a sleep at the END of the iteration (after `DrawFrame`, never inside a tick); ignored under `--fixed-step` except a command line's `--max-fps`. While a limit is in force a press that falls between two polls is reported for one frame (6c) |
| `RequestedPresentPreference()`, `FrameRateLimit()` | what a game asked for last (or the start's), as asked |
| `PresentModeInForce()`, `PresentModesOffered()` | what the swapchain was built with and every mode the surface lists, empty until the app reports the first swapchain and reported again whenever it is rebuilt; for a menu that greys a row out |

The queries are live and the requests are deferred, and the deferral is the
design again: a toggle is pressed inside a tick, several systems deep, and the
swapchain and the offscreen target both have to follow the new size.
`SupersonicApp::Run` applies the requests at the top of the next frame, before
events are polled, and from there a mode change takes exactly the path a
hand-dragged edge takes: the framebuffer callback raises the resized flag
`DrawFrame` checks before it acquires, and ImGui's display size is what the game
view hands the offscreen target to rebuild at the top of the frame after. There
is no second resize path to disagree with the first. The last request before
the frame wins, a refused size latches nothing, and the latch lives in the
GLFW-free base class so a suite checks it against a stand-in window;
`NativeWindowControl` is the platform half, the split `Input` and `InputPolling`
make.

**Two latches, not one.** The present preference and the frame limit are asked of the same class and latched the
same way (the last request before the frame wins, a refused value latches nothing), but in a second latch with a
`PresentRequests` and a `TakePresentRequests` of its own, outside `Requests::Any()`, for two reasons that are the
design. `NativeWindowControl::ApplyPending` returns early while the window is iconified, and a `--hidden` run takes
and drops everything in `Pending()`: neither may hold back a swapchain choice or a limit, which are the app's and the
renderer's and need no window shown. And the platform half has nothing to apply, so the second latch has no virtual
member: both live games subclass `WindowControl` in their suites and override exactly the four pure ones, so a fifth
would not compile for them. `SupersonicApp::Run` takes the second latch right after the first, before events are
polled, hands the preference to the renderer (`VulkanRenderer::RequestPresentPreference`; `DrawFrame`'s pre-acquire
test is `IsResized() || PreferenceOwed()`) and the limit to `FrameLimiter`, and polls the swapchain's `BuildCount()`
once an iteration, after `DrawFrame`, to report the mode in force back and to tell `DynamicResolution` whether the
display now paces the loop (a limit's own sleep is not a display pace). The start values are the command line's
(`--present`, `--max-fps`), else the manifest's (`GameManifest::presentPreference`, `frameRateLimit`, set by a game's
main and not read from `game.manifest`), else today's; a later call by a game wins over both, and
`--cursor-mode` is an initial request in the same way and not a pin.

**Its other front door, `FrameRateControl`** (`core/FrameRateControl.hpp`), published into the registry context beside
`WindowControl`, is the `friction-fixed-tangent` line's name for the same thing, so that a game written against that line builds
and behaves: `Available`, `RequestCap(int)`, `AppliedCap`, `RequestedCap`, `PresentModeName`. It has no limiter of its own: its
request goes into `FrameLimiter` once a frame (`applyFrameRateRequest`, after `WindowControl`'s requests) and `AppliedCap` reads
that limiter whoever set it. Of two requests before one frame the one asked last wins, whichever door it came through: both
stamp theirs from one counter (`NextFrameLimitAsk`), and a newer limit from `WindowControl` drops an older one waiting in
`FrameRateControl`. It keeps one rule of its own, the one it came with: it applies nothing
in a reproducible or a `--hidden` run (`LaunchOptions::AllowsFrameCap`), where `SetFrameRateLimit` is refused only under
`--fixed-step`.

**The frame limiter.** `FramePacer` (`core/FramePacer.hpp`) is the arithmetic and sleeps never: the first call after a
reset waits for nothing, each deadline is the previous deadline plus one interval (no drift from a sleep that
overshot), a frame late by less than an interval waits for nothing and keeps the schedule, so the next wait is shorter and
the rate holds, one later than that respaces from now (no burst of unwaited frames), and the
guard (how early to stop sleeping) is 1.25 times the median overshoot of eight 1 ms calibration sleeps plus 0.2 ms,
floored at 0.3 ms and NOT capped below the measurement, with a machine whose guard is 0.9 of the interval or more
spinning the whole wait. `FrameLimiter` joins it to a clock, `src/platform/PreciseSleep.hpp` (a Windows high-resolution
waitable timer, written from memory and never compiled, `sleep_for` elsewhere) and a yielding spin on the SAME clock
the deadlines are on, so a wait overshoots by a clock read and cannot undershoot. It runs at the end of the
iteration because a sleep in a tick would hold up the world and let what a tick computes depend on the wall clock;
at the end it only moves when the next iteration begins, and the accumulator pays the ticks that owes by the real
elapsed time, so the limit changes how many frames are drawn per second and never what a tick computes. Under `--fixed-step` only a command line's `--max-fps`
limits, so captures and replays do not slow to real time; the start rules (`GameRuntime::ResolveStartLimit`,
`GameLimitIsHonoured`) are pure and held by `test_gameruntime`. The floor is 15 Hz because 10 Hz is the length of the longest frame the app lets the
simulation see (0.10 s), so any overshoot at 10 would be a dropped frame. A `--frames` run that had a limit logs
one line: `Frame limit 60 Hz: 601 frames in 10.096 s from the first frame to the last, mean 16.826 ms, calibration
0.32 ms, spinning no`, the span at least (frames - 1) / limit.

**The limit and the dynamic resolution.** The controller is fed the whole iteration, the wait included, because the GPU
draws during the wait and the time without it shows room that may not be there. It is told the limit
(`DynamicResolution::SetFrameCap`, from `followFrameCap`, whoever set it) and judges every speed against at most 0.95 of
it: a 30 fps cap is not a GPU that cannot hold 58. Under a lowered target an untiered controller's emergency speed is at
most 0.75 of that target (the lower tier keeps the game's own), and a cap with no room above the current tier's target
turns the relaxed rise off, as a loop the display paces does, so under a cap a size once lost may not come back. The
limiter's wait is inside the frame time, so under a cap below about 70 the tier probe predicts nothing from it either. A
limit changed while playing starts the automatic picture again (`restartDynamicResolution`), as the perf overlay's Auto
preset does; a held size stays.

Fullscreen is at the monitor's *current* mode, which GLFW recognises and does
not switch: no black screen while the display resynchronises, and leaving is as
quick as entering. The price is that a game in fullscreen renders at the
monitor's resolution. `GLFW_AUTO_ICONIFY` stays at its default, minimising on
focus loss, because GLFW keeps a fullscreen window topmost and without it an
alt-tab would leave the game drawn over whatever was switched to. A game can
also *start* fullscreen: the manifest's `Fullscreen` key or `--fullscreen`,
overridden for one run by `--windowed`, applied before the swapchain is first
built so it starts at the monitor's size.

Under `--hidden` none of it applies. The window is created with `GLFW_VISIBLE`
off and nothing shows it: `SupersonicApp` takes a game's requests every frame
and drops them instead of calling `ApplyPending`, because GLFW's Win32 restore
is `ShowWindow(SW_RESTORE)`, a maximise of a visible window is another
`ShowWindow`, and `glfwSetWindowMonitor` switches a display nobody asked to
switch. The startup fullscreen and fitted window are skipped for the same
reason, by `GameRuntime::ResolveStartWindow`: pure, so `test_gameruntime` holds
the hidden cases, and the answer a game repeating the engine's decision should
ask for (the three-flag `ResolveFullscreen` does not know `--hidden`). Cursor modes are inert on it: GLFW captures the cursor only for a
focused window, and a window never shown is never focused. Its input is not:
GLFW's Win32 cursor position is `GetCursorPos` whatever has focus, and XInput
reads a pad for anyone, so `SupersonicApp` turns on
`Input::IgnoreLiveDevices`, under which `Input::Update` takes a snapshot with
nothing held and the pointer away, whatever the polling layer hands it, and
`Gamepads` lists no pad. Keys, buttons, the wheel and characters arrive as
window messages, which a window never shown does not get. The ImGui backend's
`glfwShowWindow` and `glfwFocusWindow` are for secondary viewports, which the
engine never enables.

Two things it does not do. A toggle moves the window's origin, so the frame
after one reports a pointer delta of however far the pointer moved relative to
the window — `Input` rebases the delta only when the cursor mode changes. And
`SetFullscreen(true)` never runs at another resolution: a list of modes is for
a windowed size, for a game's own scaling, or for `SetFullscreenMode`, the
opt-in exclusive mode of a game whose original switched the display. That one
does switch, with the resynchronising black screen that comes with it; GLFW
puts the desktop's mode back when the window leaves the monitor or is
iconified on losing focus, and the platform keeps the desktop's mode while the
monitor reports the switched one, so `DesktopMode()` still names the way back.
`ChooseFullscreenMode`, pure, both refuses a request when it is made and picks
the mode when it is applied, so the two cannot disagree.

Still fused: the scene target lives in `EditorLayer`, and the scene pipeline is
built against its render pass. A game needs that target too — it is the HDR and
bloom chain — so this is misplaced ownership rather than a missing feature.

### 8c. Simulated time, and proving a run reproduces

Nothing here had a notion of simulated time. Everything that needed a clock read
the frame delta — the real, variable, machine-dependent time the last frame took
to draw — and accumulated it. `ScriptComponent::elapsed` did exactly that and
drove `std::sin` off the result, so every scripted motion in the engine was a
function of how fast the display was keeping up.

That was measured rather than suspected: three runs of one binary over one scene
produced three different images. It is also what stopped the shadow-pass cache
from being tested end to end — a rendered frame could not be compared against
anything.

**`SimulationClock`** is a tick counter in the registry's context, advanced once
per fixed step. Its seconds are *derived* — `tick * fixedDelta`, computed fresh —
rather than summed: a float added sixty times a second drifts, and drifts
differently depending on where the sum started, which would put the problem back
where it was found. There is a test that runs both for a hundred thousand ticks
and shows the summed one has left.

**`StateHash`** reduces the simulation to one number, so "it reproduces" stops
being a claim nobody can check. A screenshot cannot do this job: it compares
what was *drawn*, which is lossy and quantised to eight bits, so two runs that
have already diverged can photograph identically. Three decisions in it are
load-bearing:

- Floats are compared **by their bytes**. A tolerance would be a decision about
  how far two runs may drift before it counts — the exact question the test
  exists to answer, so it cannot also be the test's parameter.
- It is **order-independent**. EnTT iterates in an order that comes from how
  components were added rather than from the state, and folding them in sequence
  would report that as a divergence.
- Each entity's contribution is **seeded by what the entity is**, so two crates
  swapping positions is a different world even though the set of positions is
  unchanged. An entity with a stable id (§3b) is seeded by that id; one with none
  by its EnTT index, as it always was. When the registry has handed out ids the
  allocator's counter is folded in as well, because the next spawn reads it.

Sleep state is in the hash. A body asleep on one machine and awake on another
has not diverged yet and will on the next thing that touches it.

**`--fixed-step`** feeds the simulation a constant delta. The simulation was
already deterministic given a tick count; what varied was how many ticks fit
into a frame, because the accumulator is fed real time. Pinning the delta pins
the tick count, and five runs of one scene then produce one image. Only the
simulation is pinned — the profiler still measures real elapsed time per zone —
and it stays opt-in, because a game that ignores how long a frame took plays in
slow motion the moment it drops below its target rate.

**`--screenshot-every <N>`** writes every Nth frame of such a run beside
`--screenshot <path>`, as `<stem>_f<frame><ext>`, so a check of something that
moves takes one launch rather than one per frame. The capture sits at the top of
the frame loop, where the frame count is the number already drawn, and before
the `--frames` exit test — after it, the last multiple of N would be skipped by
the break — so the last stamped frame and `<path>` are two readbacks of the same
presented image, through one function in the same loop iteration. Which
frames and under which names are `LaunchOptions::CapturesFrame` and
`ScreenshotPathForFrame`, pure for the reason `ResolveWindowSize` is. Without
`--fixed-step` the flag warns rather than refuses: the frames are still
pictures, but frame N is no longer N ticks of game time. The readback does not
perturb the simulation — the first measurement took Magic Portals' level 1-01
at N = 30 over 420 frames, and frames 270 to 420 matched separate runs stopped
at each frame byte for byte — but it stalls the queue, so the profiler's worst
frames in such a run are the readback's.

The three things this section used to end by listing as not done are done, and
each was a separate confusion rather than a missing feature:

- **The game tick is an authored rate.** It was the physics step, because there
  was one loop and therefore one number, so "how often does the world think" and
  "how often does the solver integrate" could not be asked separately. A scene
  writes `Simulation.TickRate` and the loop runs physics as substeps underneath
  it — a 20 Hz tick runs three 1/60 steps — so choosing a tick rate does not
  quietly change how every collision in the project behaves.
- **A frame is drawn between the last two ticks**, by the overstep fraction the
  tick loop could not consume. Without it a 20 Hz simulation is drawn at 20 Hz
  however fast the display runs and looks exactly like that. The fraction is
  written after the loop and is deliberately not readable from inside a tick:
  a tick that read it would depend on the frame rate, which is the whole thing
  this section exists to prevent.
- **Time the loop cannot run is counted rather than vanished.** It is still
  dropped, and dropping is right — catching up under sustained load never
  catches up. What was wrong was the silence: a machine that could not keep up
  ran every mission timer short and told nobody. `droppedSeconds` records both
  sources, the tick loop hitting its ceiling and the older `kMaxFrameDelta`
  clamp, which is the easier of the two to miss.

**`TimeControl`, a dial that paces the loop and never changes what a tick does.** The game's
time scale, pause, hit-stop and world hold live in one struct in the registry's context
(`core/TimeControl.hpp`), and the accumulator they act on is `TickPacer` (`core/TickPacer.hpp`),
which `SimulationDriver::Simulate` drives (`BeginFrame`, `NextTick`, `BeginTick`, `EndTick`,
`EndFrame`; HU17 C3 moved the tick out of `Run`) and a suite can run without the app. The rule
everything below serves: **it changes how many ticks run per second
of real time, never a tick's length, input or order**, so a run reproduces itself tick for tick
under any pacing and nothing about it is written to a replay. Scale 0.5 is half as many ticks, not
a stretched step (which would change what physics computes); the frame is drawn between ticks by
the overstep fraction, which holds still while the world is stopped, so slow motion is smooth and a
paused frame does not shimmer. A hit-stop is *real* seconds, used up by the wall clock even while
paused; a stop keeps only the fraction of a tick, exactly (`std::fmod`), so resuming never bursts.
Above a scale of 1 the per-frame cap is `ceil(5 * scale)` and the ticks past the base five are cut
off after 25 ms of wall time, so 16x on a heavy scene slows down instead of freezing; that budget
reads the clock between ticks and never inside one, is off for `--fixed-step`, and is never
consulted at a scale of 1 or below, where the pacer is the old loop to the bit (held to it by a
copy of that loop kept in `tests/test_timecontrol.cpp`). The engine's per-frame animation and
particles advance by the dial's `worldDelta`, so they freeze and slow with the world; audio does
not follow it.

Three rules are enforced, because each is a way for a pacing request to make a replay fail or hang.
*A request that changes what ticks do (a hold) is accepted only inside a tick:* a hold asked for from
`OnUpdate` would make tick content depend on frame timing, and a replay has other frames; inside a
tick it is a function of tick state, which a replay reproduces. *A stop a tick could never undo is
refused inside a tick:* `SetPaused(true)` is refused and a scale below 1/16 is raised, because no
tick runs while stopped and only per-frame code could resume. *A script can only make requests that
expire by themselves* (section 6, 14.2). What remains is a layer's `OnUpdate` pausing from
simulation state ("the player died") in a way a hidden replay cannot undo; a `--frames` replay
stopped that way for 600 frames fails with its own message (8e). A layer branching on
`Stopped()` or the scale inside `OnFixedUpdate` is the one way left to break a replay, and a read
cannot be refused, so it is documented and not enforced. Pacing state - scale, pause, hit-stop and
the published deltas - is deliberately outside the state hash and the snapshots: two valid runs of
one recording differ in them. The **world hold** is the one piece that is state (it decides what a
tick does and a later tick reads it), and is folded in only while it is non-zero, so no hash that
existed before it moved; the clock counts a held tick and counts it again as held (`heldTicks`),
and a script's elapsed time is read from the world's clock, so an oscillator does not jump when a
hold ends. A held tick delivers no events and keeps what is pending (8b), so a signal sent as a hold
began waits for the world and is heard when it resumes. Paused discards the input queued meanwhile (a pause menu's keys must not reach the world
when it closes); a hit-stop and a scale of 0 keep it, so a press made during a freeze is buffered,
as a fighting game expects. The editor's Step is exactly one tick, at any display rate, through a
game-level pause; the toolbar names what the dial is doing and has a time-scale slider. A scene load
resets the dial and keeps `unscaledSeconds`.

What that leaves is §8e: the inputs, which are the last thing a run needs to
reproduce and the only one that cannot be derived from the scene.

Two things the hash learnt later, both found by asking what a replay would fall
through. It was seeded on `entt::to_integral` — the whole EnTT handle, which
packs an index with the recycle counter `registry.clear()` bumps — so **the same
scene loaded twice hashed differently**, and every determinism claim was
implicitly scoped to one process that had loaded exactly one scene. And it
opened on `view<TransformComponent>`, which put the *count* inside the filter
too, so an entity without a transform was invisible twice over and a scene of
scripted HUD elements hashed identically to an empty registry. Both are fixed;
both had tests that could have been written at any point and were not.

A third is the index itself. It is a slot, and slots are reused: build A, B and C,
destroy B, create D, and the live indices are A0 C2 D1 while the same world read
into a fresh registry is A0 C1 D2 (read from EnTT's storage code, then pinned by
`test_determinism`). Two registries holding one world hashed differently, so a
save-game, a rollback or a replay made in one process and read in another could
not agree with the live one. Loaded back into the same registry the slots return,
which is why Play and Stop were never affected. An entity with a stable id is now
seeded by it, and the hash of a world restored from its own snapshot equals the
live one, **provided the live registry already holds the `PhysicsSettings` a scene
load installs**: the hash folds them in only when the registry's context has them,
and a load always installs them, so a registry built by hand that never loaded a
scene has none and differs from its own restored copy by that fold alone
(`test_determinism` gives its live registry the defaults first, and says so). To
do, for a game that wants live equal to restored (a save-game is the case): put
the defaults into a hand-built registry before hashing it
(`registry.ctx().insert_or_assign<PhysicsSettings>({})`), or load a scene into it
first, which is what the app's registry has had by the time it has loaded one. A
registry with no ids (a suite's raw one) hashes as before. A registry
that mixes the two hashes its id-less entities by index, so for those the defect
remains: the engine mints ids for the entities it creates in an in-use registry
and not for a game's own `registry.create()`.

**Random numbers (`RandomService`).** The engine's only generator used to be the particle system's
`std::mt19937{12345}` behind a `std::uniform_real_distribution<float>`: a function-static shared by every emitter
and never reseeded (so a second Play continued from the first), outside the hash, and library-defined in everything
above the raw 32-bit words - the distributions are not specified to the bit, so libstdc++, libc++ and the MSVC STL may
each turn one state into a different float. Nothing a simulation drew from it could have been replayed, on one machine
or two. `core/RandomService.hpp` replaces it with one primitive, SplitMix64: a 64-bit state moved by one odd constant,
and a finaliser of two xor-shift-multiplies and a last xor-shift. Integer arithmetic only, so the bits are the same on
every compiler, library and CPU, and the same finaliser applied to `key + counter * gamma` is the stateless draw
(`Hash(key, counter)`) used where a count of draws would depend on the frame rate. The conversions are the engine's own
and exact: `Unit()` is `(u32 >> 8) * 2^-24`, a multiple of 2^-24 in [0, 1) and never 1.0f; `UnitDouble()` is the same on 53
bits; `Range(a, b)` is `lo + Unit() * (hi - lo)`, closed (the sum can round up TO `hi` and never past it, because `Unit()` is
never 1.0, so there is no clamp: `test_random` holds it at the highest draw over 400,000 pairs of bounds; a span past `FLT_MAX`
is a precondition violation, and an infinity or a NaN whose payload the hardware picks is what it gives) and drawing nothing
when the bounds are equal; `IntRange` is inclusive and unbiased over the whole of `int` (Lemire's
multiply-shift with his rejection threshold, and the span of 2^32 is one word to one value); `Chance` always draws exactly
one value; `Shuffle` is Fisher-Yates over those. `tools/random_ref.py` is a transcription in Python (arbitrary-precision
integers masked to 64 bits, floats rounded to float32 after every operation) that generates the golden tables `test_random`
and `test_particles` pin; it asserts the generator's published vectors before it prints a row, and `tools/check.sh docs`
fails if a table in a test differs from what it prints now.

**A stream is named, and optionally salted.** `RandomService::Get(registry)` is a service in the registry's context
(the engine never creates one itself). A stream is made on first use at `Mix64(rootSeed ^ key)`, the key coming from
FNV-1a of the name and the salt, so it is a function of (root seed, name, salt) and not of when it was first asked for. The
salt separates one entity's stream from another's of the same name, which is what per-entity randomness needs: draws from
a SHARED stream follow the registry's view order, a property of how components were added and removed and not of the world,
so a refactor of spawn order changes every draw from one. `EntitySalt` is the entity's stable id (3b) when it has one and
2^62 + slot + 1 when it has none. NEVER the handle: a handle packs a slot and a version, and `registry.clear()` bumps every
version, so a handle-salted stream would be a function of how many scenes the process had loaded, the bug `StateHash`'s own
seeding had. The slot is not safe either, and that is now a measurement and not a reading of EnTT: `test_random` loads a
scene, destroys an entity and creates another, loads the scene again (what Stop does) and pins that EnTT 3.13.2 hands the
slots back in another order, while the ids come back as the file wrote them. A per-entity stream keyed by id therefore
survives a Stop after a run that destroyed and created entities, an undo and a save; a game that needs that numbers its
entities first (`EntityIds::AssignIfInUse`; a scripted entity is numbered the moment it is handed to its script).

**In the hash once drawn from, and restarted by a scene load.** `StateHash::Compute` folds the root seed, the stream count
and the SUM of one mixed (key, state) per stream (so the order streams were created in is not state), after the world hold
and the pending events and before the game's contributors, and only when a stream exists. A registry with no service, or one
nobody has drawn from, hashes as it always did: `kCanonical`, every recording and every game's baseline did not move. The
claimed and pinned flags stay out, because they say how the seed arrived and not what a tick will draw. The fold order every
later card follows is: entity walk, id counter, `PhysicsSettings`, the world hold, the pending events, the random streams,
the game's contributors; each term is guarded by "only when non-zero" and independent of the others, and the ORDER is pinned:
`test_determinism` holds the hash of one small world that has a hold, a pending event and a stream at once, and swapping any
two of the three terms moves it (before that, no test held two of them together, and all three swaps passed every suite). A scene load drops every
stream and keeps the root seed, in the place it gives the clock a fresh start (outside the `Simulation` key's `Has()` check,
as the clock's is: a scene written before the block must not keep the last scene's streams), so Stop then Play, a level change
and a replay's second launch draw what the first did; Play snapshots the scene text and needs no snapshot of the service
(`ToBytes` and `FromBytes` exist for a save-game or a rollback, sorted by key, with the root seed, the claimed seed and the
flags). Draws belong to the tick, single-threaded by contract: a `JobSystem` job that drew from a named stream would make the
result depend on thread timing. **A stream lives until the next scene load**: nothing drops the stream of a destroyed entity (ids
are never reused), so each stays in the hash fold and in `ToBytes`, at a node and a mix per checkpoint. A game that spawns and
destroys many entities that each draw per entity, or builds stream names from a counter, grows that with the run; keep the names
a small fixed set, give a crowd of short-lived entities a shared stream, or draw statelessly (`Hash(key, counter)`). Dropping a
destroyed entity's streams would be a deterministic engine rule and would change the hash of every run that destroys one; it is
not done and is recorded as open (the S8 fix pass entry of UPGRADING.md).

**The run seed.** The root seed is 0 until something sets it: determinism is the default. A game that wants a different run
each time calls `ClaimRunSeed(entropy)` once, in `OnAttach`, and uses the number it is GIVEN BACK; it takes effect only while no
stream exists and nothing has claimed or pinned a seed, and otherwise changes nothing, says so once and returns the seed the run
was claimed with (a game that keeps its own copy of what it asked for will use a seed the engine is not). `Reseed` sets the root and
drops the streams at any time, for a game that reseeds from simulation state, or that derives each level's root from its claim:
the service keeps the CLAIM (`ClaimedSeed()`) apart from the root, because the claim is what a recording keeps and what a replay's
`ClaimRunSeed` is handed back, and a game that derived its root from a root would derive twice. A recording carries the claimed seed
(8e) and a replay pins it before any layer attaches. No `--seed` flag and no scene key: a flag is a decision for the games, whose launch options this is, and
a seed is a property of a run and not of a level.

**Engine particles do not draw from a stream.** They run per frame, on the frame's delta, after the tick loop, so how many have
spawned by a given tick depends on the frame rate: a hashed stream drawn from there would make the state hash a function of how
many frames were drawn. So the k-th particle an emitter spawns is born with a velocity that is a stateless function of (the root
seed, the emitter's `EntitySalt`, k) - three hashes, in the order x, y, z, which the old code left to the compiler (they were the
arguments of one constructor call) - and the emitter counts spawns in a runtime-only `spawnCount` that a scene load restarts. The
seed is read from the service if a game made one and never created. Particles stay cosmetic and out of the hash.

**An emitter since X6: a shape, a direction, bursts, a run, a seed.** `ParticleEmitterComponent` carries what a particle's birth is (`shape`: Point, Sphere, Hemisphere, Cone, Box, Circle in the XY plane, Rectangle, Edge, with `shapeSize` and `shapeShell`; `direction`: Legacy, Outward, Axis or Spread, with `directionAxis`, `coneAngle` and a speed in `[speedMin, speedMax]`), when it happens (`emitRate` over the run's time, and a list of `EmitterBurst {time, count, cycles, interval}`; a `duration` of seconds with `loop`; `prewarm`; `playOnAwake`) and which fountain it is (`seed`: 0 is the engine's, keyed by the run seed and the entity as it always was; any other number is that number's fountain in any scene on any entity). **Spawning is a pure function** (`ParticleSystem::SpawnParticle`): of the integer key `DrawKey` made, the spawn's number, the emitter's authored fields and its world placement (the origin and the orientation of its world matrix, scale not applied; `TransformSystem::CurrentWorldMatrix`, which is why a parented emitter's particles are now born at its WORLD position and not its local one). A Point shape with the Legacy direction draws exactly the three `3k + j` draws it always did; anything else draws eight counters a spawn from a second key (`ShapeDraws`), so no existing emitter's fountain moved. The arithmetic is integers, the keyed hash, IEEE `+ - * / sqrt` and `DetMath`, with floating-point contraction off, so one seed is one fountain on every compiler and machine BY CONSTRUCTION; measured on GCC 13.3 and Clang 18.1.3 on x86-64 only (a fuzz of 300 random emitters gave identical pools from the two compilers' libraries), with MSVC, arm64 and the laptops' CPUs not yet run (rows V1 and V2 of [docs/planning/2026-12-18-x6-local-handoff.md](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-12-18-x6-local-handoff.md)). **What an emitter is doing** is `playState` (Idle, Playing, Paused, Stopped), `systemTime` and `pendingBurst`: runtime, unhashed, unsaved and in no undo step, advanced by the FRAME's delta after the tick loop like the pool. A burst fires in the half-open window `[t0, t1)` of the run's time that a frame carries, so it is spent once however the frames fall; `Play`, `Pause`, `Stop`, `Clear` and `Burst` write those fields and nothing else, which is why they may be called by the inspector's preview row, by a script (the emitter block of script ABI 14.13, writes only: nothing a script could read back lets the frame rate into simulation state) and by a game, and none of them can move a hash or a recording. `PlayMode::Play` starts every emitter over (`ResetRuntime`), so what the Edit-mode preview left in a pool never reaches a run. The editor previews the SELECTED emitter that has been started (`ParticleSystem::Preview`, `EmitterInspector::EmitterPreview`); an emitter nobody started is never stepped, and a switched-off one (or one under a switched-off parent) is not either, as `Update` skips it (the call site in `EditorLayer` is eye-only: no suite constructs an editor layer, so the handoff's V3 holds it). A seed-0 emitter's preview is the fountain of the editor's registry (its run seed, 0 when there is no `RandomService`), which is not necessarily the run's; set a `seed` to see the run's. `prewarm` plays the first `particleLifetime` seconds of a run at once, serially (`ParticleSystem::PlanPrewarm`: at most ten minutes, in at most 600 steps, cut to fewer when steps times the pool's slots would pass 2^25, so a million-slot pool is 32 coarse steps and not a frozen editor). A frame that has no record left for a particle (`RenderSystem::ParticlesThatFit`) counts it in `Dropped draws` and `Stats::particlesDropped` and says so once.

### 8e. Replay

Determinism on its own is a property nobody can spend. §8c can prove one scene
stepped N times lands in one state — but a *run* is not only a scene and a tick
count, it is also everything the player did, and that had nowhere to be written
down. So a bug a player hit could still only be described, which is exactly what
determinism was supposed to stop being necessary.

(What a replay does NOT carry is what the player chose outside the run: their window, volumes, language and rebound keys. They are a file the game
reads before the run, they reach no hash and no recording, and a replay of a game whose ticks do not read them gives the same result under any of them; 8j, "Settings are not state", names the three ways a setting does reach a run.)

`--record <path>` writes every tick's input and a state hash every second.
`--replay <path>` feeds it back and checks it, printing the first tick that
disagrees and exiting non-zero. The two are refused together: a run recording
the input it is being fed writes a file that agrees with itself by construction.

**A recording has a length.** The reader refuses a file of more than `InputRecording::kMaxTicks` (2^22 ticks, about nineteen hours at 60 Hz) or
`kMaxWidgetLevels` widget levels, so the recorder stops taking ticks there, and earlier at `--record-limit <ticks>` (or `RecordingSession::SetRecordLimit`,
before `SetUp`). The run goes on reading its devices, one warning is logged, and what was kept is written when the run ends. Such a file replays on its own
and holds the periodic checkpoints and none at its end (one taken at the top of a tick would be compared after a replay's last frame, another moment), so its
last up to 59 ticks are not checked. A run that ends within the limit writes the file it wrote before.

**What is recorded is what the tick was handed, not what the devices did.** The
obvious alternative — store the keys and stick positions, re-derive the rest —
cannot work, and the reason is easy to miss: some of what a tick reads is
computed per *frame*. A mouse delta is the clear case and a UI click is the one
that surprised us. A frame running three ticks hands the same delta to all
three; a frame running none hands it to nobody. Re-deriving that where the
frames fall differently produces different numbers from the same file. Freezing
the resolved value also makes a replay survive a rebind for free: the file says
the player moved, not that they held W.

Getting there meant moving three more channels off the frame and onto the tick
first — `wasReleased`, the contact list, and clicks. Each was found by asking
which channel was next, and that enumeration *is* the list a recording has to
serialise, so it was a prerequisite rather than a detour.

**A tick is fed by a provider (S26, step 1).** The `input-phase` step is still the one statement of 8f's table, `RecordingSession::Step`, and what it hands the tick comes from a `TickInputProvider` (`core/TickInputProvider.hpp`), which the session asks once, after its own hash half (the exhausted check, a scene load that fell due, the checkpoints, the claimed seed). Four providers: `LiveInputProvider` hands nothing (the devices stand: a plain run), `RecordingInputProvider` writes down what the tick was handed, `ReplayingInputProvider` hands the file's tick and answers false past its end, and `QueuedInputProvider` hands the tick that was pushed for this run tick (first push wins, at most 1024 waiting, never a tick that has run) and answers false, counting a `Missed()`, when none was, so the tick is abandoned exactly as a replay's last is and the pacer is not charged. They share ONE function, `FeedTick`, which feeds a tick in the order the session fed it before there were providers (the devices, the clicks, the values, the viewport), and a source-text case holds that no other statement in `src/` feeds a tick by hand. The recording and replay files are untouched: the provider changed where the statements live and nothing a run computes.

**A networked run is recorded from what the queue fed.** A game installs its queue with `RecordingSession::SetRecordableInputProvider`; on a session that is recording, the session wraps it in a `RecordedInputProvider`, which appends the `TickInput` the queue handed, not a capture of the devices (a composed tick may name axes nothing binds on this machine, and a capture reads the contacts live). The checkpoints, the claimed seed and the recording's limit are the session's as before; at the limit the run goes on with the queue. A tick the queue refused is in the file once, when it runs, with the checkpoint of that attempt. The format carries an axis's level until a tick writes it again, so an axis the file has named and a fed tick does not is written as 0, which is what it read. The file replays with no network and no session: a replay refuses the call, which is the game's cue to start none. A provider says whether it can be recorded (`Recordable`), and a turn session's cannot: its orders travel beside the input, and `CommandSession`'s log is its replay.

**A bad link, a clock and a lockstep session (S26, steps 3 and 4).** Four more modules in `core/net`, and the tick is the same twenty steps (8f's table is unchanged): a `LockstepSession` stands beside the `input-phase` step and fills the `QueuedInputProvider` that step already asks, so the simulation sees a replay whose file arrives over a wire.
- `LinkSimulator` is a `Transport` that wraps a `Transport`, and impairs what its own endpoint SENDS. Its generator is a SplitMix64 of its own (`NetRandom`; never `std::uniform_*`, whose output a standard library is free to change), and every datagram it accepts takes exactly seven draws in a fixed order (the burst chain, the burst loss, the uniform loss, the jitter, the reorder, the duplicate, the copy's jitter) whatever becomes of it, so a profile's rates never move each other's sequence. The pipeline is the MTU, the loss, the bandwidth cap with its bounded queue (the time a datagram occupies the link rounded up to a microsecond; a wait over the queue limit is a tail drop), then the latency and jitter and the reorder delay, then a duplicate made after the bottleneck with its own jitter; what is held is released by `Pump()` in (release time, send order). Seven named presets (`perfect`, `lan`, `broadband`, `wifi`, `mobile`, `congested`, `hostile`) are all integers (microseconds and parts per million), and each has ONE pinned hash of what it delivered: they are equal on GCC and Clang and to the Python model in [docs/planning/2026-12-21-s26-mutants/link_model.py](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-12-21-s26-mutants/link_model.py), which is written apart from the C++.
- `NetClock` is the four-timestamp exchange of NTP, in integers: `rtt = (t3 - t0) - (t2 - t1)` and `offset = ((t1 - t0) + (t2 - t3)) / 2`, truncated toward zero, over the last sixteen samples, with the sample of least round trip as the estimate (the newest of equals). A sample that cannot be true (my receive before my send, the peer's answer before its receive, a held time longer than the whole trip, a time past 2^60) is refused and counted, never clamped. `SuggestInputDelay(rtt, jitter, tick)` is the one-way trip, the jitter and one frame (a datagram that arrives just after a frame looked is read by the next), in whole ticks, 1 to 32; `PlanStart` is the host's start tick and the host time at which every peer begins, which each peer reads through its own offset. A clock error is bounded by half the difference of the two legs of the path, which the suite shows exactly (legs of 40 and 20 ms give an error of 10 ms, the same for both ends and in opposite directions).
- `SyncPacket` is the second sealed kind (header byte 0x21: version in the low nibble, kind in the high one; the input packet is 0x11 and is byte for byte what it was): the ack (the first tick not held, with everything below it held), the sender's clock and, when it has received one, the echo of the last sync of the other side, so that a round trip needs no third packet.
- `LockstepSession` is the rule and its bookkeeping. THE RULE: a tick is composed, and handed to the provider, only when EVERY player's payload for it is held, in tick order, and with each player's own bytes; nothing substitutes an input for a player who has not sent one, and a peer that goes silent is REPORTED (`StallReport::silentSlots`) and never replaced by the exchange itself (the one way out is the agreed drop of 12g, which slot 0 starts). Each remote player has a ring of 256 ticks indexed by tick and tagged with it; a datagram counts only if the address it came from is the one that slot was given (the slot in a packet is its sender's own word and the seal is a checksum, not authentication); the first copy of a tick wins and a differing repeat is counted and never applied; a tick before the start, behind the run or 256 ahead is counted and dropped. Sending is redundancy (the newest window of ticks every time there is a new one or the resend interval has passed with something unacked, cut to fit a datagram from its old end, and an oldest-gap window, once an interval, so that a long loss closes) with the ack carried in the sync packet, and the local stream may be at most 255 ticks ahead of what the peers acked and the run composed. The local input delay is per player and nobody agrees on it: ticks `startTick` to `startTick + delay - 1` are neutral and sent like any other.
- THE WALL CLOCK decides only WHEN a tick runs, never what it computes. The session reads a `NetTimeSource` for intervals (resend, sync, ack, silence) and for the stall report, and nothing the simulation computes is a function of it: a tick's inputs are a function of the tick. `test_netlink` runs a real `TickPacer`, `TimeControl`, `QueuedInputProvider` and session per player over a `LinkSimulator`, with machines at 30, 60 and 100 frames a second and clocks a quarter of a day apart, and holds every executed tick to an oracle that is independent of the session.
- WHAT THE RULE DOES NOT COVER (the review pass of round 2, measured against the real driver by `test_simdriver`'s `testAStallHistoryChangesWhenATickRunsAndNotWhatItComputes`, held and not repaired). The session makes a tick's INPUT a function of the tick; it cannot make the WORLD a function of the ticks alone, because the engine's frame still reaches a tick or a checkpoint in three ways. (1) HU17's H1: a collider under a parent that moves reads the parent's cached world matrix as the last FRAME left it, so the same ticks run in other frames (a refused tick, a burst of catch-up ticks, a machine at another frame rate) are another world: on `tests/smoke/driver_parented.scene` every one of six stall histories gave another hash at some tick, and `MainScene`'s hash at every tick was the unstalled run's for all of them. A world with such a collider is NOT lockstep-safe until H1 is repaired, which is a Behaviour change that re-pins the corpus's K9 to K12 and is no part of S26. (2) HU17's H3: the hash after a frame (`SimulationHost::Hash`, a run's final checkpoint) reads the drawn pose of an interpolated entity, which is the last frame's alpha, so two peers that agree at every tick can differ after their last frame: compare checkpoints taken inside a tick (a layer's `OnFixedUpdate`, the recording's checkpoint lines), never a hash taken after `RunFrame`. (3) A tick the provider REFUSES has already spent the frame's latches (`contacts-clear`, `interp-begin`, `input-latch`: `testARefusedTickHasSpentTheFramesLatches`), so the local player is sampled from LEVEL reads (`Input::IsDown`, `GetAxis`) for the tick that is pushed and never from the latched edges of a tick that may be refused; the session reads no device, so the one test is the driver's and no case pairs it with a session.
- THE PACER IS UNCHANGED, and what it does while a provider keeps saying no was measured, not assumed: `TickPacer::NextTick` only reads, so a refused tick (the driver `break`s) leaves the owed time in the accumulator; the frame that finally has the input runs up to `kMaxTicksPerFrame` (5) and `EndFrame` writes the remainder off (`Dropped()`, in `SimulationClock::droppedSeconds`, which is not in the state hash). A stall of up to five ticks is caught up whole; a longer one costs game time, counted. A machine can therefore run at most `min(5, dA + dB + 1)` ticks in a frame (its own input delay plus the other player's, and for more players its own plus the smallest of the others'; the same `2 * delay + 1` when the delays are equal), so a slow machine's pace is the slowest's: NO TICK IS SKIPPED AND NO INPUT IS LOST, and the slow machine writes wall time off through `Dropped()` (the proof's `a slow machine` leg asserts that it does: about a second over the run).
- WHEN A DATAGRAM ARRIVES depends on how often the link is pumped, and what becomes of it does not. `LinkSimulator` hands a held datagram to the inner transport at the first `Pump()` at or after its release time, and the inner transport stamps its own latency from that moment: `Receive` pumps first and a `Send` pumps after it HOLDS a datagram (a Send that drops one does not), so a link pumped only by the traffic through it rounds every delay up to a frame. The stall figures of the proof are for links pumped every millisecond from outside the session; a leg of its own measures the same presets with no outside pump (`lan` 2 frames and 34 ms, `wifi` 148 and 167 ms, `hostile` 368 and 1,067 ms), with bounds of its own. A game that wants the delays it asked for pumps its links at least as often as it wants them exact.
- THE SESSION'S OWN LIMITS, measured and written down in `LockstepSession.hpp`: it knows no path smaller than the 1,200-byte datagram, so a window of payload times redundancy that does not fit the path's MTU is lost whole and the run never completes a tick (size the two against the path, or lower the redundancy); a start tick of 1,024 or more costs one counted stall frame at the start, because the provider's window begins at 0 and follows the run only when the run asks; and the echo of the clock exchange is the newest sync by the peer's own stamp, so a stamp that is not a time (past `NetClock::kMaxMicros`) is never the echo and one such sync cannot pin it, while a peer whose clock is set back inside the range is not echoed until it passes the old stamp (a peer that starts over is a new session, round 3's handshake).
- Round 3 (below) adds the socket, the one file that may read a clock, the handshake that agrees the start tick and the end-to-end proof. Not here: join or leave, desync recovery, a pause agreement and rollback.

**Real UDP, a reliable channel, a handshake and the end-to-end proof (S26, steps 5 and 6).** Seven more modules in `core/net`, no thread, and the tick is still the same twenty steps: the network layer ends where it began, at the queue the `input-phase` step asks.
- `UdpTransport` is a `Transport` over a non-blocking IPv4 datagram socket, drained once per frame from the main thread: `Receive` never waits and `Send` never blocks (a datagram the system will not take is counted in `errors` and lost, as UDP loses it), so no thread's timing reaches a simulation and nothing is added to the tsan list. `SocketRuntime` is the one owner of `WSAStartup` and `WSACleanup` (Windows links `ws2_32` on `SupersonicCore`, privately like `xaudio2` and its neighbours); nothing is opened until a game constructs a transport. `Open` takes the address to bind and returns null with a sentence for what it could not do (no permission, an address in use, an address that is not this machine's); the engine's tests and the two-process run bind `127.0.0.1` and port 0 only, a non-loopback bind is a game's decision (the Windows Firewall may ask: recalled, not checked), and the engine adds no Android permission (a game without `INTERNET` gets a null transport and the system's sentence, never a crash). An empty or oversize datagram that arrives is dropped and counted; an ICMP port-unreachable that comes back is not an error of the transport (Windows reports it as a failed receive unless `SIO_UDP_CONNRESET` is switched off, which `Open` does).
- `WallClockTime` is the ONE file of `core/net` that names a clock or a sleep (`std::chrono::steady_clock`, microseconds since its own construction, so two processes' clocks have two origins, which is what `NetClock` exists for). A scan in `test_netwire` holds it from the other side: no other file of the folder names a clock or a sleep, no file but the two `UdpTransport` files names a socket, and no file anywhere creates a thread.
- `TransportDemux` shares ONE socket between the input exchange (kinds 1 and 2: `LockstepSession`, unchanged) and the control channel (kind 3): it reads the transport and hands two `Transport` views, each with a bounded queue, and drops any other kind, counted. A view reads the socket only until its own queue has something, so a reader of one never takes what the other has not read.
- `ReliableChannel` is a minimal reliable ORDERED message channel to one peer, for the handshake and for control and for nothing else (inputs ride the unreliable packets with redundancy, because a reliable stream would hold a tick's input behind a lost older one). Messages are numbered; every packet (`ReliablePacket`, kind 3, header byte 0x31, the same seal and the same one-encoding rule as the others) carries a cumulative ack and up to 32 messages from a first number; the sender repeats the OLDEST window every `resendMicros` until acked, on whatever `NetTimeSource` it is handed, and carries fewer messages in a packet for each repeat that goes unanswered (a link whose MTU is under a full packet drops a big datagram whole, every time) and a full window again after an answer; the receiver delivers each message once and in order, holds up to 32 that arrive early and stops taking messages while its owner has not read the 64 it holds. A window of 32 unacknowledged messages is the flow control, and a channel with something unacknowledged that has made no progress for `timeoutMicros` is `Dead()`, for good, which is how every bounded wait here ends. It does not read the transport (its owner hands it each datagram of its peer and the transport to send on), and it refuses a datagram from any other address than its peer's: the seal is a checksum, not authentication.
- `HandshakeHost` and `HandshakeClient` deliver what `LockstepConfig` took by hand in round 2, over that channel: a slot for each player (joiners in the order their `Hello` arrived), the table of addresses, the agreed start tick and the instant to begin on each machine's OWN clock. A joiner offers the hash of the world it loaded (the game's number; a joiner whose hash differs is rejected by name and takes no slot: two peers that did not load the same world would run the same ticks into two worlds), takes `pingRounds` clock samples from the host one at a time, and reports its round trip and jitter; when every joiner has reported, the host chooses the start with round 2's `PlanStart` and sends `Start`, and each joiner converts it with `NetClock::LocalFromRemote`. A joiner is Done when it holds `Start`, the host when every joiner has acknowledged it, and both go on being stepped, since the channel is also how a late repeat of `Start` is acknowledged. THE WALL CLOCK DECIDES ONLY WHEN EACH PEER BEGINS TO RUN TICK `startTick`. A wrong protocol id, a full game and a late joiner are not answered (they time out); every wait ends in a Failed state with a sentence. It is a handshake and not a lobby: no join after the start, no leave, no reconnect, no NAT traversal, no relay, no authentication.
- THE END-TO-END PROOF is `test_netproof`: real `SimulationHost`s of `MainScene` (two, three in one case), each on its own endpoint behind its own `LinkSimulator` and `TransportDemux`, find one another through the handshake over the bad link and then run N ticks taking turns by frame (option B of round 1). The hash INSIDE every tick (never after a frame: H3) is every peer's and is the hash of one lone host fed, from a queue filled in advance, exactly the inputs the players sent (the oracle, which shares no code with the session): on every preset, with machines at 30, 60 and 100 frames a second and one at 10, clocks six hours apart, a run that begins at tick 50, and the same peers over real UDP in one process (with a `wifi` `LinkSimulator` on the wall clock over the sockets too). The NEGATIVE CONTROL flips one byte of one player's input on its way into one peer: that peer's trail is the damaged oracle's, the other's is the pristine one's, and the first mismatch is exactly that tick. A peer whose world is one tick behind is refused by name. One more case runs the same claim on a world `MainScene` does not have: a heightfield collider read from a heightmap file (one peer from the PNG, the other from the same samples as raw) and a published nav grid the players' input writes (`NavSystem::RegisterContributor`), with one extra write or one changed terrain file as the difference that must be found. `tools/check.sh net` (`tools/verify-net-udp.sh` over `tests/net_peer_host.cpp`, RunHeadless with a layer) runs the same claim through two and then three PROCESSES on real sockets, plain and over a lossy link, and the negative control, with the judge's own controls first; the plain pair's trail is also held to the pinned oracle's digest (two processes that agree with each other prove nothing about a defect they share), and the lossy pair to a link that was in the path and damaged datagrams.
- WHAT THE REAL PROCESSES FOUND, both in the test-support glue and neither in the engine, both held: a peer that pushed its local input only from inside a tick deadlocked, one run in four, at tick 255 (`PushLocal` answers false for a stream a ring ahead of the slowest ack, which is flow control, and with the tick waiting for this player's input nothing pushed again: the glue now tops up after every `Pump`, and `LockstepSession.hpp` says so), and a host that pumped the session after `RunHeadless` had returned composed into the provider the host had freed (a crash at exit: the linger now runs in `OnDetach`).
- WHAT THE LAYER GUARANTEES: a tick runs only when every player's input for it is held, each player's own bytes, so two peers that load the same world and run the same ticks hold the same world at every tick; a datagram that is lost, doubled, late or out of order costs a stall and never a different tick; a peer that goes silent stalls the run and is reported, never substituted (12g's agreed drop ends its stream at one tick for everyone). WHAT IT DOES NOT: rollback, prediction, replication, lag compensation, interest management, a lobby, NAT traversal or relay, encryption or authentication (a hostile peer that knows the protocol id can join), and lockstep between machines whose arithmetic differs: arm64, Apple and MSVC are unmeasured, and the two-process proof is x64 under GCC and Clang. A world with a parented collider under a moving parent is not lockstep-safe until HU17's H1 is repaired.

**Levels persist and edges do not**, which is the rule the encoding turns on.
Held actions and axis values carry until a line changes them; press, release,
click and the mouse delta belong to exactly the tick that names them. A format
that held a press the way it holds a key-down would report one keystroke on
every following tick — undoing, in the file, the latch that exists to give a
keypress to exactly one tick. Most ticks repeat the one before, so holding a key
for three seconds is two lines rather than a hundred and eighty.

**A click is recorded as a key, and the key is the button's stable id.** A click
used to name its button by EnTT index. An index is a slot and slots are reused, so a
process that had churned entities before it loaded the scene put the button at a
different index than a fresh one did, and the same recording clicked another
button there. The key is the button's id (§3b) when it has one, and otherwise
2^62 plus its index, so the two cannot collide (ids are at most 2^53 - 1); the
latter keeps the old caveat, that nothing may have churned before the load. The
file's version follows its content: the writer emits the lowest version that can
say what it holds, so a session recorded against a registry with no ids is still
version 2, byte for byte as before, and an id key makes it version 3. A version 3
file's click entries are keys; a version 1 or 2 file's are plain indices, which
the reader reads as the index keys they were. A key that is neither an id nor a
flagged index is a corrupt file and refused, as is a version above 3. The same
grammar is where every later key of the format lands, and the number is the
newest the reader knows.

**Which pads were connected travels with each tick (S12).** A tick carries `padMask` (bit i for slot i, 0 by default), written as a
`pads <hex>` level like `down`: absent means unchanged and both sides start at none, so a run in which no pad was ever connected writes
no such segment and is the version 2 file it always was, byte for byte (the corpus compare and the headless pins hold those bytes). A
`pads` segment is a version 3 key: the writer says version 3 when some tick has a mask, `Parse` refuses a `pads` segment in a version 1
or 2 file with its line number, and a mask with a bit past the four slots is a parse error that names the line. The card drafted "always
write version 3"; the format was already at 3 (the seed line), and always writing it would have moved every recording's first line.

**A toggle's and a slider's value is recorded, and the file says so only when there is one (S14).** A widget moves in the frame's UI pass and not in a tick, so the tick is handed its
value as it is handed a click (§10h): a `uiv` segment on a tick line, `t 12 uiv t5=00000001*,s5=3f400000,t9=-`, one entry per widget: a kind letter (`t` toggle, `s` slider), the key in
decimal (the click key above), `=`, the level in eight hex digits (a slider's float bits; a toggle's 0 or 1), a trailing `*` for the tick's CHANGE EDGE, and `-` for a widget that is gone. The
level is a level and is delta-encoded like an axis (written when it differs from the last one written for that widget, or the widget is new, so the first tick writes all); the `*` is an edge
and is written whenever the tick owns one, even when the level did not move (a value pushed away and back between two ticks), and a level that moved with no edge (moved while nothing ticked)
is written without one. Entries are in a canonical order (toggles by key, then sliders by key), so one state writes one file. The segment is a version 3 key, the writer emits it only for a
recording that holds a widget (a session without one is the file it was, byte for byte), and a reader refuses it in a version 1 or 2 file, a second one on a tick, an entry with no `=`, an
unknown kind, a key that is neither an id nor an index key, a level that is not hex or a toggle's other than 0 or 1, a widget named twice and a `-` that carries an edge or names a widget that
never had a level. On a replay the value and the edge come from the file and never from comparing levels, and a widget the file does not name keeps its value and gets no change. A widget named once is carried through every later tick of the file, so a small file can describe a great many (widget, tick) levels: the reader
counts them before it builds a tick and refuses a file over `InputRecording::kMaxWidgetLevels` (2^26: three hundred widgets for an hour at 60 ticks a second fit), as it refuses a file of more than `kMaxRecordedTicks` ticks.

**The run seed travels with the recording.** A game that wants a different run each time takes its seed from entropy
(`RandomService::ClaimRunSeed`, 8c), and a replay has no entropy: the file is the only place the numbers the run drew can
be asked for again. A recording of a run that claimed a seed carries one `seed <16 hex digits>` line, straight after the step
line, which is a version 3 key; a recording that never claimed one is the version 2 file it always was, byte for byte. `Parse`
gates the keyword on the version the FILE declares (a `seed` line in a version 1 or 2 file is refused with its line number, as is
a second one, a token that is not sixteen hex digits, and one after the first tick). The recorder takes the seed on the first
tick, after every layer's `OnAttach` and before anything has drawn, once (while the recording has no tick, not on `tick == 0`,
which a scene load starts over), and it records the seed the game CLAIMED, not the root in force: a game that derives its level's
root from its claim has the derived root in force at the first tick, and a replay that pinned that would hand it to the game's
claim, which would derive from it again. A claim made after the first tick is not recorded, and a game that reseeds mid-run does it
from simulation state, which a replay reproduces. The replayer pins it from `SupersonicApp`'s constructor (`RecordingSession::SetUp`),
before any layer is pushed, so the game's own claim yields to it and is handed the recorded seed back. Both are two lines of
`RecordingSession` since HU17 (the capture in `Step`, the pin in `SetUp`; `test_replay` runs them), and the order the app calls them
in against a layer's `OnAttach` is the part no suite can construct (`InputRecording::CaptureRunSeed` and `PinRunSeed` are what the suites call);
`tools/verify-seed-probe.sh` runs them through the real app with a layer that claims a seed from the clock, and removing either
fails it.

**A recording indexes by the RUN's tick, and a scene load is a line of the file (S19).** `SimulationClock::tick` is the SCENE's: a load installs a fresh clock (a
script's elapsed time must not depend on what the process ran before, 8c), so a recording that crossed a load used to index its input, take its checkpoints and end
its replay by a number that had started again. `SimulationClock::runTick` counts the ticks of the RUN: the `clock` step increments it beside `tick` (held ticks too),
the scene loader copies it from the clock it replaces on every kind of load (a file, a New scene, an undo, a redo, Stop), and it is in no hash and no file. The
recording session reads it everywhere it used to read `tick`: the recorded tick's index, the checkpoint cadence (`runTick % 60`), the end of a replay
(`ReplayExhausted`), `Finish`'s final checkpoint and its "reproduced N of M", the stall guard, and the headless host's `ticks=`. For a run that never loads after its first
tick `runTick == tick` at every moment, which is why no recording, replay pin or corpus trace of such a run moved. The load itself is a header line, in the same version 3
grammar as `seed`: `load <tick> <replace|switch|new> [<path>]` (the path is the rest of the line; a New scene names none), written after the `axis` lines and before the
checkpoints, one per applied load in the order they were applied, at the run tick the load was applied at: the number of ticks that had run, so the first tick of the new scene is
the recorded tick with that index. A recording that never loaded is the version 2 file it always was, byte for byte. `Parse` refuses the key in a version 1 or 2 file and after
the first tick, a missing path, a path on `new`, an unknown mode, loads whose ticks go backwards, and a load past the declared tick count (one AT it is a load after the last tick,
as a checkpoint is). `SimulationDriver::ApplyPendingSceneLoad` tells the session of every load that succeeded (`RecordingSession::NoteSceneLoaded`, which reads the `SceneLoadInfo`
the scene manager published: from, to, mode and generation); a failed load is not one. A replay diverges AT THE LOAD when the world does not make the loads the file lists:
a load the file does not list, one in another mode or a New scene where the file has a load, one on another tick (the divergence is at the earlier of the two ticks), or a listed
load the run never made by its tick (found when `Step` reaches it, or in `Finish`); the verdict line is `Replay diverged at tick T: <why>` in words, with no pair of hashes, because
none was compared (`tools/verify-replay.sh` greps `diverged at tick`, which both forms keep). A PATH that differs is a warning only (the scene may have been renamed, the hash is the
proof). A replay that ends before a listed load (a `--frames` prefix) did not get there, and is not a divergence.

**Floats are written as their bits.** Nothing here writes a decimal float that
reads back bit-identical — `ComponentCodec` uses the iostream default of six
significant digits — so a decimal axis value would not be the value the tick
saw, and the run would diverge slightly and intermittently for a reason that is
not a bug in anything.

**The tick count is written twice**, at the top and at the end, and that is not
redundancy: delta encoding makes half a file syntactically perfect. The reader
would carry the last levels forward, hand back the number of ticks the header
promised, and report success on half a session. Nothing in the data can reveal
that, so the file has to say where it ends.

Checkpoint zero is taken after the load and before the first tick, so a mismatch
there says *this is not the scene that was recorded* rather than letting the run
diverge for four thousand ticks and reporting the symptom. It is necessary and
not sufficient — the hash covers what a tick can change, not everything a scene
load establishes.

**A game's own state is in the oracle too, and had to be opened for.** Everything
`StateHash::Compute` walks is a registry, and a game built on an `EngineLayer` —
which is the shape this engine recommends — usually keeps its authoritative state
in a C++ object graph instead. Wolf Brigade's is a match, its units and a map of
resources, owned by a layer; none of it is components. So the oracle would have
walked a registry containing none of it and returned a number that agreed with
itself perfectly: a replay reproducing the *engine* and reporting success while
the *game* diverged on tick one.

`StateHash::RegisterContributor` closes that, mirroring `ComponentCodec`'s
registration — which was opened to a game's own components much earlier, and the
asymmetry was the bug. A contributor is handed a `Mixer` rather than returning a
number, so a game cannot accidentally use a different fold; contributions are
seeded by name and **added**, so the order they were registered in cannot change
the answer, which is the entity walk's argument about EnTT's iteration order one
level up. With none registered the hash is byte-for-byte what it was before any
of this, because a recording made earlier has to keep comparing against the
engine that made it.

**One number is written down, and it is the only test here about a machine
rather than about the code.** Every other determinism test compares two hashes
computed in one process, so a build whose floats behave differently agrees with
itself perfectly and passes all of them — reproducibility that holds within a
binary and not between two, which is the same failure one level up. So
`test_determinism` pins the hash of four seconds of the fixture scene as a
constant, and **it is one number across C runtimes**: MSVC 14.50 on the UCRT
and GCC 13.3 on glibc 2.39 both gave `6794834318059694172` (`881310125714727098`
before the face-bias fix in the SAT details, which changed how the scene's boxes
come in to land). The friction rewrite then moved it three times, to
`9336017844395371136`, which has been measured on GCC 13.3 and on Clang 18.1.3 (libstdc++), both
on glibc 2.39 (28 November), on GCC 15.2.0 on the owner's Linux PC (28 December), and by MSVC's Debug build in CI (27 December). The random generator is pinned by its own legs:
golden tables generated in Python (`tools/random_ref.py`) and a physics-free soak of twenty hashes that no
solver change can move; both agree on GCC, on Clang and on MSVC (Debug), and neither has run on arm64, macOS, libc++ or
Android (the table of legs is [docs/planning/2026-11-28-measured-determinism-legs.md](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-11-28-measured-determinism-legs.md)).

It used to be one number per runtime. The Windows toolchains all linked the
UCRT and agreed with each other, while GCC and clang on glibc gave
`7854318744396420989`.

Measuring the split found it was entirely libm, one ulp at a time: the first
disagreement was an `atan2f` in `EulerFromRotation` on tick 29. On every
sampled case the UCRT was correctly rounded and glibc was not. Nothing in the
C standard asks either to be.

So the simulation path stopped calling libm. `DetMath.hpp` computes sin, cos,
asin, atan2 and pow in double from + - * / and sqrt and the exact functions,
rounds once to float, and is correctly rounded on every input sampled.
Contraction is off engine-wide. `test_detmath` pins DetMath's bits against a
table produced independently of any C++ compiler, so a toolchain that
reorders or fuses an operation fails a named row instead of a replay.

When the constant fails it is a decision rather than a chore:
- **The simulation changed**, and every recording on disk has stopped
  comparing.
- **The platform differs**, and that is now a finding about the platform, not
  a second number to write down.

Updating the number without deciding which is how the test stops meaning
anything.

One measured caveat worth keeping. Replaying the demo scene reproduces, and that
proves less than it looks: **nothing in `MainScene` reads input inside a tick**,
so changing a recorded mouse delta and replaying it produces an identical hash.
The claim that recorded input actually drives state is carried by
`test_replay`'s last few cases, which run a simulation that reads input and
check that changing one tick of it moves the world. An end-to-end run is only as
strong as the scene it is run against.

**Pacing is not in the file, and `--frames` counts frames.** A recording holds what each tick was
handed, and the game's time dial (8c) changes only how many ticks a frame runs, so a replay supplies
its own pacing and reproduces a run that slowed, froze and held. It also means `--frames N` draws N
frames, not N ticks: a run that stops time draws fewer (`TimeStutter` records 105 ticks in 180
frames), and `--fixed-step` keeps a run reproducible without making frame N tick N once time can
stop. The one way to stop a hidden replay is per-frame code pausing the game with nothing to resume
it; a `--replay` run with `--frames` that has been stopped for 600 frames in a row with recorded
ticks left logs the tick, ends and exits non-zero (`SupersonicApp::ReplayStalled`, read by `main()`
beside `ReplayDiverged`), where it used to end as "Replay reproduced X of N" with exit status 0.
A replay without `--frames` is a person's to resume and is never failed.
`tools/verify-replay-stall.sh` runs it for real through `tests/replay_stall_host.cpp`.

**When a replay disagrees (HS17).** A checkpoint says that two runs differ by tick N, in two 64-bit numbers. `StateHash::Breakdown`
(`core/StateBreakdown.hpp`) says where. It is the same walk as `Compute` with a watcher that is told of every byte after it has been
mixed, so it lists each entity's hash and fields (`Transform.position.x`), each of the world's terms and each contributor, and
`Recompose` adds them back to `Compute`'s number: a field that is hashed and not listed cannot exist. Two flags write it to a text file,
and nothing changes without them:

1. On the machine that disagrees: `--replay run.replay --state-dump there.dump`. The file is written at the first divergence. It holds a
   ring of the last 600 ticks' hashes (one line per tick and per 64 entities) and the breakdown of the state at that checkpoint.
2. On the machine that does not, with the tick the first file's headline names: `--replay run.replay --state-dump here.dump
   --state-dump-tick <n>`. A replay reproduces the run, so this is the other side of the same tick.
3. `diff here.dump there.dump`. The first ring line that differs names the first bad tick, which may be up to 59 ticks before the
   checkpoint; dump both sides again with `--state-dump-tick` at that tick, and every line that differs names its entity and field.

In code the same is `RecordingSession::SetDivergenceHook`, `StateHash::FirstDivergence` and `HashRing`. A dump sees exactly what the
hash sees: what `Compute` leaves out, a dump leaves out. A contributor's writes are numbered (`#3`) unless it names them with
`StateHash::Mixer::Named`.

### 8f. The tick's twenty steps, the frame's phases, and three behaviours that depend on the cadence

HU17 moved the tick out of `SupersonicApp::Run` into `SimulationDriver::Simulate` (`src/core/SimulationDriver.cpp`), statement for statement and in the order it had.
The tick is **twenty named steps in a fixed order** (a step may be two or three statements), and the NAMES are the hook points: a card or a change that must say where
in the tick it acts names the step, and never a line of `SupersonicApp.cpp` (the tick is not there any more, and every line number older than HU17 describes nothing).
S1's "tracker before layers" was an edit that moved `tracker` above `layers` AND `contacts-fold` with it (the tracker reads `m_contacts`, which holds only the substeps before the last until `contacts-fold` has
appended the last one: `tracker` moved alone is fed a list without the last substep, an empty one at one substep a tick; `debug-contacts` went with them so the debug view keeps seeing the
whole list), made in the commit that says so; S26's other input source is in `input-phase`
(`RecordingSession::Step`, whose end-of-replay rule is one function, `RecordingSession::ReplayExhausted`); S19's load lines are written and compared at frame scope, where the load is
applied (`SimulationDriver::ApplyPendingSceneLoad`), and `input-phase` only reports a listed load that the run never made; S6's events are `events-begin` and `events-end`; S7's dial is
`plan` and `pace`; S11 and S22a name theirs the same way. The table is held to the code by `tools/verify-tick-steps.sh` (run by `tools/check.sh docs`, with its own
controls): every row of THIS section has to be the only row of its name, each statement it quotes has to be on exactly one line of `SimulationDriver::Simulate` once its
comments are removed (`//`, `/* */` and `#if 0` count as comments), the statements have to be found in the order of the rows, and every top-level statement of the tick's
loop has to contain one that a row quotes, so a step added without a row fails (a statement added inside a step's own block belongs to that step and is not read). It reads
spelling and order, never meaning. `tests/test_simdriver.cpp` holds the same order as source-text markers (`driverPhases`: twenty-six of them, which are the twenty steps
with `input-latch` counted as its two statements, and the frame's five around them, `BeginFrame`, the frame's contact list cleared, the loop's head, `EndFrame` and the stall guard; the
"twenty-six" of that suite is that count and not a second count of steps), with mutants, and the frozen transcription of the old frame (`LegacyFrame`) holds it by behaviour.

| Step | Calls | What it does, and why it is where it is | Statement(s) |
|---|---|---|---|
| `contacts-clear` | `m_contacts` | Clears THIS tick's contact list. Per tick and not per frame: a frame that ran two ticks used to hand the second one the first's contacts, so Enter, Stay and Exit were a function of how many ticks the frame ran. | `m_contacts.clear();` |
| `interp-begin` | `InterpolationSystem::BeginTick` | Puts the authoritative pose back into the hashed `TransformComponent` before anything moves (the frame before drew the interpolated one). | `InterpolationSystem::BeginTick(m_p.registry);` |
| `input-latch` | `Input::BeginTickInput`, `UIInput::BeginTickClicks` | Hands this tick the key and click edges nothing has consumed yet: a frame that runs no tick keeps the press, a frame that runs three reports it to one. | `Input::BeginTickInput();` and `UIInput::BeginTickClicks(m_p.registry);` |
| `input-phase` | `RecordingSession::Step` | Writes this tick's input down, or feeds a recording back and compares its checkpoints. It returns false for a replay that has run out of ticks, and that is the tick's FIRST exit (`break`): after `contacts-clear`, `interp-begin` and `input-latch`, before `plan`, so an abandoned tick is never charged to the pacer. Since S19 it is handed the RUN's tick (`clock.runTick`), which a scene load does not restart, and not the scene's (`clock.tick`): a replay that crossed a load is indexed, checkpointed and ended by the number of ticks it has run (section 8e). | `if (!m_p.recording.Step(m_p.registry, clock.runTick)) break;` |
| `plan` | `TickPacer::BeginTick` | The dial's tick begins: it marks the tick as running and returns what the tick runs (`TimeControl::TickPlan`: physics, sprites, contacts, scripts, `held`). The plan is the dial as the tick began, so a hold asked for during tick k takes effect on tick k+1. | `m_p.pacer.BeginTick();` |
| `events-begin` | `EventQueue::BeginTick` | Moves the pending events to the list this tick's layers and scripts read, sorted by a total key, and makes `Emit` legal. After `input-phase` (the checkpoint must see what the last tick left pending); a held tick delivers nothing and keeps what is pending. | `EventQueue::BeginTick(m_p.registry, tickPlan.held);` |
| `physics` | `PhysicsSystem::Update`, once per substep | The solver at `physicsStep` (the tick shared out at the scene's `solver.stepHz`, §7a, READ HERE, every tick, right before the solver and not once a frame: at the default 60 Hz a 20 Hz tick runs three 1/60 substeps and a 60 Hz tick runs one); every substep but the last appends its contacts to `m_contacts` (the last waits for `contacts-fold`), and EVERY substep appends the pairs the solver saw coming (`outApproaching`, S1) to `m_approaching`, which this step clears (inside its own block, so no statement of the tick's loop is a step of its own for it). Not run when the plan holds the world, and the step's contact lists are then cleared. **S35's `MovingPlatformSystem::Update(registry, gameTick)` is the first statement of this step's block** (once per tick, before the substeps, `MoveKinematic`'s `dt` the game tick: 7m, 7q), so a held tick moves no platform and the step list stays twenty; it is not a step of its own and the check reads no row for it. **HU8's `PathFollowerSystem::Update(registry, gameTick)` runs right after it** (the same: once per tick, before the substeps, a held tick moves no follower: 7v). **HP1's `ProjectileSystem::Update(registry, gameTick)` is the last statement of the block** (once per tick, after the substeps, so a layer reads this tick's hits; a held tick moves no projectile and clears the hit list: 7t), likewise not a step of its own. **HP8's `RagdollSystem::Tick(registry, gameTick)` follows it** (once per tick, after the substeps: rest, freeze, a blend's clock and the bodies of a gone character; a held tick runs none of it), likewise not a step of its own, as is its `RagdollSystem::Drive(registry, gameTick)` before the substeps, beside the movers, which puts a partial ragdoll's anchors where the animation has them. | `PhysicsSystem::Update(m_p.registry, physicsStep, &m_stepContacts, &m_stepApproaching);` |
| `clock` | `SimulationClock` | `++clock.tick`, advanced once per tick and never from the frame delta, and a held tick is counted again as held (the world's own time does not advance for it). Since S19 the same step counts `++clock.runTick` between the two: the RUN's tick, which the scene loader carries across every kind of load where it installs a fresh clock (`tick` starts again, by design), counted for a held tick too, and in no hash and no file; it is what the recording session is indexed by. | `++clock.tick;`, `++clock.runTick;` and `if (tickPlan.held) ++clock.heldTicks;` |
| `sprites` | `SpriteAnimationSystem::Update` | Sprite flipbooks on the tick, before the layers, so a game that reads a sprite's frame in its own `FixedUpdate` reads this tick's. Since S18 the same block does two more things: `SpriteEvents::Collect` runs just BEFORE the flipbooks (the cells the step they are about to take enters, read from the state they are about to advance, so the tick's list is complete when the flipbooks have run) and `TweenSystem::Update` just after them, so a tween is held with the world and read the same way; a held tick clears the sprite event list (8g). Since S27 the block ends with `AnimationFeedback::DispatchSprite`, which acts on the tick's sprite events named `cue:` (a sound cue request) or `fx:` (an effect spawn queued for the `commands` step, 8h). Since HP5 `SimAnimationSystem::Tick` moves the clocks of the animators marked `simulated` here too (after the tweens), and a held tick calls its `Hold`; since HP13 it also steps the animation graph of one that has one (8n). Since HP6 `RootMotionSystem::Tick` follows it, moving the bodies of the simulated animators that have a `RootMotionComponent` over the stretch of the clip the clocks just covered (8o); a held tick calls its `Hold`. | `SpriteAnimationSystem::Update(m_p.registry, gameTick);` |
| `contacts-fold` | `m_contacts`, `m_frameContacts` | Adds the last substep's contacts to this tick's list, then folds the whole tick into the frame's running total (the editor's contact count). One place decides what a tick's contacts are, and `debug-contacts` and `tracker` read the list this step completes, so they stand after it. Since S1 this step, `debug-contacts` and `tracker` stand ABOVE `layers` (they were below it, and a layer read the previous tick's events while a script read this one's). | `m_contacts.insert(m_contacts.end(), m_stepContacts.begin(), m_stepContacts.end());` and `m_frameContacts.insert(m_frameContacts.end(),` |
| `debug-contacts` | `DebugContactMemory::OnTick` | The physics debug view's own copy of this tick's contacts, EVERY tick whatever the view's switch says (`tests/test_debugdraw.cpp` reads this statement's place in `src/core/SimulationDriver.cpp`). | `m_debugContacts.OnTick(m_contacts);` |
| `tracker` | `ContactTracker::Update` (`HoldTick` under a hold) | Turns the tick's contacts into Enter, Stay and Exit, and hands it the tick's approaching pairs for the closing speed of a pair the solver braked before it touched (S1). Held, it is told so and fed nothing, or it would report Exit for every pair that is touching. It is fed `m_contacts` as `contacts-fold` leaves it (that step appends the LAST substep's contacts), which is why the two moved above `layers` together in S1: `tracker` moved alone would read a list without the last substep, an empty one at one substep a tick. A layer's `FixedUpdate` therefore reads THIS tick's Enter, Stay and Exit, as a script does. | `m_p.contactTracker.Update(m_contacts, m_approaching);` |
| `layers` | `LayerStack::FixedUpdate` | A game's simulation, on the game's tick, after physics and after the tracker (S1: a layer reads this tick's contact events). They run under a hold too (they read the tracker through the registry). | `m_p.layers.FixedUpdate(m_p.registry, gameTick);` |
| `scripts` | `ScriptEngine::Update` | The built-in and plugin scripts, on the game tick; not run under a hold. | `ScriptEngine::Update(m_p.registry, gameTick);` |
| `commands` | `ScriptEngine::ApplyPendingCommands` | The spawns and destroys the script pass queued, applied inside the same tick, so a spawn exists before the next tick runs; (the `fx:` spawns that a sprite event queued this tick are among them, S27, 8h); then, in the same block and behind the same `runScripts` gate, the audio ledger's tick (S11) and the 2D camera rig's step (`CameraFollowSystem::Update`, S16, section 5c) and then the 3D camera rigs' step (`CameraRig3DSystem::Update`, HU18, section 5e), which therefore read the world the scripts and their commands left. Last in the block, and behind no gate, the hit zones' history (`HitboxSystem::Record`, HP7, 8m): where every zone is at the end of the tick's moves, held ticks included. | `ScriptEngine::ApplyPendingCommands(m_p.registry);` |
| `events-end` | `EventQueue::EndTick` | The tick's events end after the last thing that can emit (the commands just applied emit `ENTITY_DESTROYED`): what was delivered is cleared and `Emit` is refused until the next `events-begin`. | `EventQueue::EndTick(m_p.registry);` |
| `interp-end` | `InterpolationSystem::EndTick` | What this tick produced is what the next frames interpolate towards; after the scripts, so it holds the tick's whole result. | `InterpolationSystem::EndTick(m_p.registry);` |
| `input-end` | `Input::EndReplayedTick` | The recorded input stops standing in for the devices here and not one line later: the rest of the frame is per frame, and the editor camera must not read a replayed mouse delta. | `Input::EndReplayedTick();` |
| `pace` | `TickPacer::EndTick` | The pacer counts the tick (and the perf sample's tick count is read from it by `Run` after the call). | `m_p.pacer.EndTick();` |
| `load-break` | `SceneManager::HasPending` | The tick's SECOND exit, after `pace`: a tick asked for a different scene, a restored save slot, an additive scene or the unload of one, so the frame runs no more ticks of this one (the load itself is at frame scope, below the editor's UI, in `ApplyPendingSceneLoad`). | `if (m_p.sceneManager.HasPending()) break;` |

What is not a step: before the loop `Simulate` begins the frame (`BeginFrame`, the frame's contact list cleared) and after it ends it (`EndFrame`, `clock.alpha`, and the
stall guard that ends a replay nothing will resume); `gameTick`, `physicsSubsteps`, `physicsStep` and the `clock` reference are taken ONCE per frame, so a layer that
edits `clock.fixedDelta` mid-frame changes the next frame, not the next tick. The same function is reached by `SupersonicApp::Run` (between the editor's two gates) and
by `SimulationDriver::RunFrame` (the headless composite); there is one tick and two callers.

**The frame's phases, as one table.** `SupersonicApp::Run` keeps the order and the window; each phase that needs no window, device, audio or editor is a call of the
driver, made at the statement where the phase stood. `RunFrame` is the same order written once more for a caller with no window, and a source-text case in
`tests/test_simdriver.cpp` requires the two lists equal modulo exactly the omissions in the last column.

| Phase | Function | `Run` | `RunFrame` | Left out of `RunFrame` and why |
|---|---|---|---|---|
| frame delta | `ComputeFrameDelta` (`core/FrameTiming.hpp`) | yes | no (the host is handed its delta) | no wall clock in virtual time; a delta that is NaN, infinite or negative is a frame of 0 seconds, said once |
| devices | `InputPolling::Poll` | yes | `Input::Update(RawInputState{})`, a snapshot of nothing | a window has the devices |
| camera input | `EditorCamera::Update` in edit mode, `CameraSystem::Update` in Play | yes | no | per frame and window-driven (a mouse delta); no window, no pointer |
| input discard, `SyncScene` | `SimulationDriver::PreSimulate` | yes | yes | |
| the tick | `SimulationDriver::Simulate` (the twenty steps above) | between the editor's two gates | yes | the gates (`ShouldSimulate() \|\| stepping`, not rewinding) are Run's |
| interpolation | `SimulationDriver::Interpolate` | yes | yes | |
| audio, animation, particles, the time-travel record | `AudioSystem`, `AnimationSystem`, `ParticleSystem`, `TimeTravelDebugger` | yes | no | no audio device, no frame-clock animation (an animator marked `simulated` runs on the tick instead, HP5), nothing hashed or traced by them |
| the layers' `OnUpdate` | `SimulationDriver::UpdateLayers` | yes | yes | |
| world transforms, pass 1 | `SimulationDriver::ResolveWorldTransforms` | yes | yes | |
| the viewport and the camera's aspect | `EditorLayer::BuildUI` (a window) / `PublishVirtualViewport` (the host, from `--window`) | `BuildUI` | virtual view | equal at equal `--window` (the windowed trace host and the headless one agree on both columns) |
| a pending scene load | `SimulationDriver::ApplyPendingSceneLoad` | yes | yes | |
| edit-mode clears, click discard, tracker republish | `ClearContactViews`, `SimulationDriver::CloseFrameInput` | yes | `CloseFrameInput(true)` | the edit-mode clears are the editor's |
| `ImGui::Render`, material sync, the sprite uv apply, the UI input pass | the editor and the renderer | yes | no | no window or device |
| world transforms, pass 2 | `SimulationDriver::ResolveWorldTransforms` | yes | yes | |

**Three behaviours that depend on the cadence, found by the characterisation and not repaired** (the corpus pins them on the old code, so a later change that moves one
is a recorded one and not an accident; each is a Behaviour card's, not HU17's).

- **H1, the parent's world matrix a tick's physics reads is the one the previous frame left.** `TransformSystem::UpdateWorldTransforms` runs twice per frame, after the
  ticks and never inside one, and `PhysicsSystem` reads a parent's matrix from the `WorldTransformComponent` it fills (its own comment says "one step stale"). So a
  parented collider under a moving parent simulates from a value that depends on how many ticks the frame ran and on what the last frame left: the same tick of
  `tests/smoke/driver_parented.scene` hashes `767c2846df990bac` at one tick a frame (corpus line K9) and `dfc65f02ab21ca51` at 0.04 s (K10). No pinned scene reaches it (the
  only parented entity of `MainScene` has neither collider nor body), which is why no pin ever showed it.
- **H3, the final checkpoint of an interpolated world hashes the drawn pose.** `InterpolationSystem::BeginTick` restores the authoritative pose before every tick, so every
  in-loop checkpoint hashes it; `finishRecording` (now `RecordingSession::Finish`) hashes after the last frame's `Apply`, which depends on alpha. `MainScene` with every
  entity interpolated has the in-loop checkpoint `a2a03d74d31e2069` at tick 120 as without (K11a, K1) and a different final one at alpha 0 (`dc4a67859e950593`, K11b). Where
  H1 and H3 meet, a body under an INTERPOLATED parent reads the parent's drawn pose of the previous frame (K12), which depends on the previous frame's alpha.
- **H7, a replay run past the end of an interpolated recording diverges at its final checkpoint.** The extra frame's `BeginTick` restores the authoritative pose and
  `Apply` at alpha 1 draws it, where the recording's last `Apply` at alpha 0 drew the pose before the last tick: K16a and K16b exit 1 with `Replay diverged at tick 120`, and a
  headless replay given `--frames` past the recording's end does the same (`tests/test_simdriver.cpp`). A headless replay with no `--frames` stops at the recording's
  last tick (the exhaustion test is at the top of `RunHeadless`'s loop) and does not meet it.

The cases that hold them are `test_simdriver`'s `testTheParentMatrixThePhysicsReadsIsTheOneTheLastFrameLeft`, `testTheFinalHashIsOfTheDrawnPose` and
`testAChildUnderAnInterpolatedParentReadsTheDrawnPoseOfTheLastFrame`, the K9 to K12 pins of `tools/check.sh replay` and `headless`, and the corpus lines K16a and K16b.
Nothing here says the behaviour is right. Until S17 `InterpolatedTransformComponent` was added at run time and no scene held it (Magic Portals adds it in code, which is why the
findings were reported to the owner: UPGRADING, the HU17 entries); since S17 a scene can opt an entity in and `PhysicsSettings::interpolateDynamicBodies` can interpolate every dynamic
body, so H3 and H7 are reachable from authoring, not only from a game's code.

**S17 step 5, the repair of H3 and H7, is written and HELD, because it moves pinned values the item did not list.** Making the final checkpoint authoritative takes eleven lines
(`InterpolationSystem::RestoreAuthoritative` called at the top of `RecordingSession::Finish`, so both the record and the replay side hash the authoritative pose), and a test that fails
today without them: an interpolated MainScene recorded at a frame time that changes every frame (1/60, 1/45, 1/90, 1/30, 1/144, 1/22, 1/75, 1/50 s) and replayed under `--fixed-step`
diverges at its final checkpoint (`Replay diverged at tick 190`), and reproduces with the repair. With the repair applied, five corpus recordings and traces move at their LAST line only
(K11a `5ad917664ecb9e2a` to `f53110626d660e0e`, K11b `dc4a67859e950593` to `a2a03d74d31e2069`, K11c `f15c249421da6486` to `0cf8dd6dbe44e09b`, K11d `5cc1cf55bf80b724` to `9aeeb8985b0e3984`,
K12 `6bebd6f7cb43fb22` to `90d01406ccc295e8`), K16a and K16b exit 0 instead of 1 (H7 gone), the interpolated pin of `tools/check.sh replay` moves, and `test_simdriver` has 27 failures
(the K11a, K11b and K12 pins, the frozen `LegacyFrame` oracle's interpolated worlds, the headless H7 case). No periodic checkpoint and no non-interpolated line moves. The rule for the step was not to land it
if it moved any of those, so the test, the fix and the old and new values are kept in [docs/planning/2026-12-18-s17-held/](https://github.com/IvanCvetanovic/Supersonic-Engine/tree/v0.9.0/docs/planning/2026-12-18-s17-held) (`README.md`, `step5-failing-test.patch`, `step5-fix.patch`)
for the owner's decision; landing it re-pins frozen files.

### 8d. Saving a game's own components

`ComponentCodec` is the single reader and writer for an entity, and it named
eighteen engine components and could not be opened to anything else. That is a
hard limit on what can be built here: a mid-match save and a rollback snapshot
are made of a game's own component types, and neither could be written by the
thing that writes every other component. A game's options were to fork the codec
or keep a second serializer beside it — and two writers over the same data always
drift, which is the argument this file was created to make.

A game registers a key, a writer and a reader. The writer emits only the
**value**; the codec owns the key, the indentation and the punctuation, so a
game cannot produce a file that fails to parse by forgetting a comma.

Everything registered is written inside a single `"Game"` member rather than
beside the engine's own keys. Not tidiness: it makes a collision between a
game's component name and an engine one impossible, now and for every component
the engine ever adds. A game naming something `Transform` is unremarkable and
must not be a scene-corrupting mistake.

Written **before** `HasRenderable`, which is the engine's last member and the
only one emitted without a trailing comma — that contract is what lets the
caller close the object.

Registration is global rather than per-registry, because it maps a *type* to its
format and a type does not mean two different things in two scenes.

**A game's writer is held to the engine's guarantees.** It is handed a scratch
stream so the codec can drop a component that wrote nothing, and that stream used
to be a bare `std::ostringstream`: no finite-number guard, the process's global
locale, the default six digits. One NaN in a game's component therefore made the
whole scene unreadable — the failure `FiniteNumbersOnly` exists to prevent, one
layer out — a program that had set a decimal-comma locale wrote `1,5`, and the
editor's full-precision snapshot (the nine digits that make Stop exact) rounded
exactly the floats a game keeps its state in. The scratch stream now takes the
destination's locale and precision. A saved scene is byte-identical to before: the
default precision, the classic locale, and no non-finite value to substitute.
`test_codecextension` pins all three.

**Describing a component instead of coding it.** Most components are a short list
of plain fields, and for those the codec pair and the inspector section are the
same list written three times. `RegisterDescribedComponent<C>("Key",
ComponentFields::Field("name", &C::member), ...)` (`core/ComponentFields.hpp`) takes the list once
and registers both: the codec writer and reader, and an inspector section with Add
and Remove Component. Fields may be `bool`, `int`, `float`, `std::string`,
`glm::vec2`, `glm::vec3`, `glm::vec4` or `EntityRef`; anything else is a compile error naming the
type, because a component half-saved is worse than one the author was told to write
by hand. An `EntityRef` is a reference to another entity: it stores the stable id (§3b), not
a handle, so it is written as a number, read back as the same number and turned into a live
entity by `Resolve(registry)`, with no second pass over the scene; 0 is no reference, a number
that is not an id reads as none, and a destroyed target resolves to nothing, not to whatever
took its slot. The inspector shows the id and whether it resolves (`FieldVisitor::Entity`, which
has an empty default so a visitor written before it still compiles). A tag (no data) is a compile error too, and field names are the keys in the
file, so an empty or repeated one refuses the registration. Registering again after
`ClearRegisteredComponents` works: an inspector entry the codec no longer holds is
stale and is replaced, not mistaken for a duplicate. The reader starts from a default-constructed component, so a key a file
does not mention is what the type says it defaults to — adding a field later does
not break a scene saved before it — and one bad value degrades that field alone.
It is deliberately not reflection and does not touch the engine's own components,
which keep their hand-written code for the units, ranges and asset pickers a name
and a pointer cannot say. What the inspector is offered goes through a
`FieldVisitor`, so a test can see every field, its type and the order without a
window; only the ImGui widgets behind it need one.

Prefabs are parsed once and cached by path. Every spawn used to open the file,
read it and run the whole parser to produce a document identical to the last
one. Saving a prefab drops it from the cache, a prefab that failed to parse is
never cached — remembering a failure would make it stay broken until the editor
restarts — and prefab files are watched from startup so an external edit
invalidates them. A prefab is one of two layouts, told apart by an `Entities`
array: the FLAT layout (one entity's components at the top level, `"Version": 2`),
and a TREE (`{ "Version": 3, "Entities": [...] }`, section 3d). Both are cached as
the parsed document; a tree is validated, whole, on every instantiate, before
anything is created. Saving writes the root of a prefab at its world placement
when it hangs from a parent that has a transform, because the file carries no
parent: the resolved world matrix is decomposed back into a position, a rotation
and a scale and written in place of the local transform (a root with no parent is
written as stored, byte for byte, because the decomposition re-derives the Euler
angles and is not an identity on every triple).

### 8g. Animation events, tweens, easing and sockets (S18)

Four things a game wants from animation that the engine did not have: to hear that a flipbook or a clip reached a cell or a moment, to move a value along a curve, to know that a one-shot is over, and to put a sword in a hand. They share one rule, which is which clock each runs on, and the rule decides what a game may do with each.

| | Clock | In the hash | In the replay | Simulation may read it |
|---|---|---|---|---|
| sprite events, `finished` | the tick | derived from state the hash holds | reproduced from any checkpoint | yes |
| tweens, easing | the tick | folded while a tween exists | reproduced | yes |
| skeletal events, `finished` | the FRAME (`AnimationSystem::Advance`); for an animator marked `simulated`, crossed on the tick and listed by the frame (8l) | no | no | **no**, and no script is given them: a layer reads them in `OnUpdate` |
| sockets | the frame, after the pose | no | no | **no** |

#### Animation events

An event is something an animation says happened. It is read by QUERY, not delivered: `registry.ctx().find<AnimationEvents>()` (`core/AnimationEvents.hpp`) holds two lists, each entry an entity, a kind (`SpriteFrame`, `SpriteFinished`, `SkeletalKey`, `SkeletalFinished`), an interned name, the cell or the key time and, for a skeletal one, the clip. The `EventQueue` (S6) is not used, for two reasons that are the design: a queued event is delivered in the NEXT tick, so a footstep would sound a tick after the cell it names; and a pending event is state the hash folds, where this one is a consequence of state the hash already holds. The list is made when an entity has an authored track and not before, so a scene with none costs nothing and hashes as it did.

*Sprite events* (`core/SpriteEvents.hpp`). `SpriteEventsComponent` is a list of `{frame, name}` keys beside a `SpriteAnimationComponent` (a component of its own, scene key `SpriteEvents`, written only when non-empty; `frame` is counted from the run's first frame as `SpriteAnimationComponent::frame` is). `SpriteEvents::Collect` runs in the tick's `sprites` step BEFORE `SpriteAnimationSystem::Update`, from the sprite's state as the last tick left it. It does not touch `SpriteAnimationSystem::Advance`, whose every bit Magic Portals depends on: `SpriteEvents::Advance` is Advance's loop again on a COPY, recording each cell it enters, and `test_sprite` shows the copy ends where Advance ends, bit for bit, over a dense sweep of rates, steps, run lengths and loop modes. An event fires when a step ENTERS its cell, so one on cell 0 of a looping run fires each lap and not when the run begins, and a frame count of one (a still) enters nothing. `SpriteFinished` is the tick a non-looping run STOPS: a one-shot arriving at its last cell is still `playing` (Advance stops it on the step that would leave), so it is reported the tick after the last cell is entered, once, and `SpriteEvents::IsFinished` (not looping, not playing, on the last cell of more than one) is the same fact as a state a script reads after the event is gone. A held tick advances nothing and so clears the list. Switched-off entities (S2's activation) say nothing.

*Skeletal events* (`core/ClipEvents.hpp`). A glTF clip carries no events, so they come from a sidecar beside the model, `<model path>.events.json` (`hero.glb` -> `hero.glb.events.json`), read where the rig is (`AnimationLibrary::Acquire` and `Reload`, so a re-export that rewrites the sidecar is read again): `{"events": [{"clip": "Walk", "time": 0.35, "name": "footstep"}]}`. An entry naming a clip the model lacks, a time outside the clip, or no name is dropped with a warning; a clip keeps 256 keys, sorted by time. `AnimationSystem::Advance` moves an animator's clock once a frame and `ClipEvents::Crossed` says which keys that move went across, so however a stretch of time is cut into frames a key is reported once per pass over it (the interval is open at the start and closed at the end; a key at time 0 fires when a loop WRAPS and not when a clip starts there; a looping advance that went round more than four laps reports the last four and counts the rest in `dropped`). The outgoing clip of a cross-fade fires nothing. `AnimatorComponent::finished` is the clock arriving at the end of a clip that plays once; that arrival is listed as a `SkeletalFinished` entry whether or not the model has a sidecar (only a clip that LOOPS and has no keys is skipped, and so makes no list and no context). **This list is valid from `AnimationSystem::Advance` to the next one, on the frame clock, outside the hash and outside the replay, and the headless host does not run animation at all**: it is for a footstep sound and a dust puff, and a game that decides a hit or a score from it has made its simulation a function of the frame rate. (Skeletal animation on the tick is a different and larger change, not part of S18.)

*Reading them.* A layer calls `FindAnimationEvents(registry)`: in `OnFixedUpdate` for the sprite list, in `OnUpdate` for the skeletal one, the frame's callback, which is the only place that list is the frame's own. A script calls `ctx->animationEx->spriteEventCount/At` (14.12, below) and gets the sprite list only. **A script is given no skeletal read, on purpose** (the review pass of S18 took the three it was first given out of the block): a script runs inside a tick, so what it read of the skeletal list was the list of the frame BEFORE, which a frame that ran no tick showed to nobody, a frame that ran two showed twice and a headless run did not have, and a sound or a spawn it decided from that entered the audio ledger and the hash (`test_scriptabi` runs the footstep script of the old header over two worlds the hash cannot tell apart and holds the hashes equal). A footstep from a model's clip is a layer's. Each list holds at most 4096 entries at a time and counts what it refused. The sprite list is in the entities' own order (`EntityIds::Before`: by stable id, an id before none) and one entity's events in the order they fired, never in EnTT's view order, so a script that acts on the n'th event acts on the same one in a world made in another creation order (`test_sprite` builds three flipbooks in each of the six orders); when the list is full, which entries were refused is still the walk's.

#### Easing and tweens

`core/Easing.hpp` is 31 curves, `kind` 0 linear and `1 + 3 * family + mode` for ten families (Quad, Cubic, Quart, Quint, Sine, Expo, Circ, Back, Elastic, Bounce) in three modes (In, Out, InOut). A tween is part of what a replay reproduces, so a curve may not call libm: every one is `+ - * /`, `sqrt` and `DetMath::sin`, `cos` and `pow`, evaluated in double and rounded to float once at the end, the ends are exact (`Evaluate(k, 0)` is 0 and `Evaluate(k, 1)` is 1 for every kind, so a tween lands on its target to the bit), and `tests/test_tween.cpp` pins the bits of every curve at 22 inputs against `tools/easing_ref.py`, which transcribes the same operations and the three DetMath functions into Python (`python3 tools/easing_ref.py --check`, run by `tools/check.sh docs`). The numbers are the script ABI's and never change; a new curve is appended after kind 30; a kind past the table reads as linear.

`TweenSystem` (`core/TweenSystem.hpp`, data in `core/TweenComponent.hpp`) moves a position, a rotation (Euler radians), a scale, a material tint (RGBA), a camera's `orthoHeight` or a number in a script's state (`ScriptComponent::state`, by name) from `from` to `to` over a duration, Once, Loop or PingPong. It runs in the `sprites` step after the flipbooks and adds the FIXED step per tick, never a frame delta, so a run reproduces at any frame rate; S7's dial changes only how many ticks happen (a world hold stops it, a time scale of one half halves its speed) and there is no unscaled variant. `Start` writes the first value at once and refuses what cannot work (no such entity, a target whose component the entity lacks, a non-finite number, a negative duration, a looping tween of duration 0, a state value with no name, sixteen already running) by returning 0 and writing nothing. A tween that finishes is visible, `finished`, to the layers and scripts of the tick it finished in, and removed at the start of the next tween step that runs its entity (the step skips a switched-off entity, so a finished tween on one stays finished until the first tick after it is switched on); the `TweenComponent` goes with the last tween, and an id counts from 1 again for the next one (an id is unique among the tweens an entity holds, not for its life). `Start` belongs in a tick (a layer's `OnFixedUpdate`, a script): from `OnUpdate` the tick it begins on depends on the frame rate, and the engine does not refuse it. A tween is something a script STARTED: the component is runtime only, not in the scene, a prefab, undo or the Play snapshot, and a Stop or a load discards it. It IS state a tick writes and the next reads, so it is in the hash, folded under `kTweenDomain` only for an entity that has a `TweenComponent`, so a scene that never tweens hashes exactly as it did.

**A tween and a camera rig on the same camera** (found by the Wave 3 integration review; documented, not changed): the tween writes in the `sprites` step and the rig's step in `commands` comes later in the same tick, and for a camera that carries a `CameraFollowComponent` the rig writes `camera.orthoHeight` from its own zoom (and the camera's position from its goal) every tick, so a tween of `OrthoHeight` or of the position on a RIGGED camera is overwritten by the end of the tick it was written in. Zoom a rigged camera through the rig (`setZoom`, section 5c); tween `OrthoHeight` only on a camera with no rig. It is deterministic, so no recording differs; the tween's value is simply never seen.

One sharp edge, which `ScriptPluginApi.h` also says: after the last script of a pass `ScriptEngine::Update` writes every scripted entity's context values to its transform, so a tween on the position, rotation or scale of an entity THAT HAS A SCRIPT races that write-back: the first value of a tween started in a pass lands one tick late, and a script that tweens a channel of itself must not also assign that channel. Tween an entity with no script, or a channel the context does not carry (the tint, a state value). Starting a second tween on the same target does not replace the first (both run, the later writes last): stop the old one first.

#### Sockets

`BoneAttachComponent` (`core/SocketSystem.hpp`, scene key `BoneAttach`) makes an entity ride a named joint of a skinned entity: its world matrix becomes `world(skinned) * joint model matrix * offset`, the offset being the component's translation, Euler rotation (radians) and scale, the same TRS a `TransformComponent` has; its own transform is not read while it is attached and its children follow. `skinned` is a stable entity id (`core/EntityIds.hpp`) or, empty, the entity's hierarchy parent, which is the form for a prefab. The joint matrix is `AnimationSystem::JointModelMatrix`, the joint's transform in the skinned entity's own space at the pose this frame drew, which is what `ComposePose` composed (held equal to a reference built from the clip's own keys).

**Why it is presentation, and the one mechanism that makes it so.** A pose exists once a frame on the frame clock, after the frame's ticks, so a socket's matrix is a function of the frame rate, and a tick that read it would be too. The tick reads world matrices (a parented collider reads its parent's, the cache H1 describes in 8f), so `SocketSystem::Apply`, which runs immediately after `AnimationSystem::EvaluatePoses` (which itself follows `RenderSystem::SyncResources`), REMEMBERS every matrix it is about to replace and `SocketSystem::Restore`, at the top of the next frame before anything runs, puts each back bit for bit. The tick sees the matrices a world without sockets would have had, the next transform pass recomputes everything as it always did, and the renderer and the debug view, which read after `Apply`, see the prop in the hand (the debug view's collider outline is therefore the prop's collider in the hand, not where the solver collided it). The editor's gizmo and picking read in `BuildUI`, before the poses exist, so they act on the prop where the transform pass put it. Nothing that is simulated may depend on where a socket is; a game that wants a hit at a muzzle computes it from the tick's own state. `tests/test_skeletal.cpp` holds that a frame's `Restore` returns the world matrices to the bit and the app's own order (`Restore` at the top of the loop, `Apply` after the poses after `SyncResources`, once each) in its text.

What it leaves alone, once-logged by name: no target, a target with no rig or whose rig has not been evaluated, a joint the skeleton does not have, a non-finite matrix, a switched-off prop or target, and every member of a cycle of sockets; the prop stays where the transform pass put it. Attachments are placed in dependency order whatever order the entities were made in, so a socketed prop may carry a socket of its own.

**An owner that is not drawn animated (HK1, HK3).** A socket reads the evaluated pose, which every active skin has; the renderer may draw something else. An owner at an `unskinned` level of detail is drawn as that level's static mesh, and one left out of a full joint palette is drawn in its bind pose, and in both cases the prop, and an emitter that rides it, still follows the animated joint: it moves apart from a body that stands still. Nothing here reads the draw decision (`Apply` runs before the renderer chooses a level and gathers the palette), and a static level has no joints to follow. A game that sees it hides the prop past the level's distance, gives a unit that carries one no `unskinned` level, or raises `SkinPaletteMatrices`. Whether the engine should do something about it is the owner's (the local testing queue, Section 5).

#### Driving a rig: start phase, asking for a joint, turning one (HK2)

Three things a game wants from a rig beyond playing a clip, all on the FRAME, none in the tick, the hash or a scene's replay (the start phase applies to a simulated animator too, 8l).

**Where a switched-to clip starts.** A switch used to start the new clip at 0. `AnimatorComponent::startPhase` (a fraction of the clip, wrapped if it loops and clamped if not, `0` by default) says where, and `keepPhase` starts it at the OUTGOING clip's phase instead, so walk to run does not skip a foot. Both are written to a scene only when set. The first adoption of a clip keeps the `time` a game set, as before.

**What a layer may read, and when.** A layer's `OnUpdate` runs before `AnimationSystem::EvaluatePoses` of the same frame, so `jointMatrices` there, and in `ParticleSystem::Update` (which runs before the layers), are LAST frame's pose. `SocketSystem::JointWorld(registry, entity, joint, offset)` answers where a joint is in that pose (the rigs are the ones the app publishes in the registry's context as `const AnimationLibrary*`; a headless host publishes none and the answer is nothing). It is for a muzzle flash, a camera that looks at a head, a decal on a hand: **a shot's origin comes from tick state, the flash from the frame**, and a number read here never goes into the simulation. For the same reason an emitter that rides a socket, or hangs under an entity that does, takes its spawn point from `SocketSystem::SocketedWorld` (one frame behind, like the query) instead of from its own transforms, which put it nowhere near the joint; every other emitter is placed as it was. One that a tick made this frame, with no world matrix yet, is placed the same way. **Before a rig has been posed** (the first frame after a scene load, or while its mesh is still loading) there is no joint to ask, so a socket emitter spawns, and one that prewarms does its prewarm, at its own transforms; the particles are gone within a lifetime. A light on a socket follows it anyway, because the renderer reads the world matrix after `Apply`.

**Turning a joint over the clip.** It lies over a clip: an animator that names none the rig has stays in bind pose (and says so once), and a rig with no clips gets no animator, so it cannot be turned. A `JointOverrideComponent` (up to 8 rotations by joint name, `Additive` over the clip's rotation about the joint's own axes or `Replace`, each with a weight) is applied by `EvaluatePoses` to the sampled and cross-faded pose before `PoseToLocals`, so the drawn mesh, the sockets on those joints and the widened bounds follow with no further code. A layer writes it in `OnUpdate`, so this frame's pose has it; an aim that must be the same in every run is gameplay state the game keeps itself and copies into the override. It is in the joint's LOCAL space: a rig whose torso axis points sideways needs the angle converted by the game (a model-space override is not built: it waits on the owner's eyes).

#### The script ABI (14.12)

`ctx->animationEx` (`SupersonicScriptAnimationEx`, an opaque and 11 slots, 12 pointers, appended after `widgets`) holds `tweenStart/Stop/IsActive/IsFinished` (id 0 meaning "any tween of the entity"), `spritePlay/Stop/Restart/SetFrame/IsFinished` and `spriteEventCount/At` (which fills a 32-byte `SupersonicAnimationEvent`), and the easing and target numbers as constants. Every call is tick scope; there is no skeletal call (above). Every slot taking an entity converts its token and does nothing for one that names nothing, and a context with no animation block (an older engine) is tolerated by the sample plugin, whose `AnimationDemoScript` drives a tween of each target and a flipbook's events (`assets/scenes/AnimationDemo.scene`, its replay pin `PIN_ANIMATIONDEMO` in `tools/check.sh`, recorded at the commit that added it). Layout, tick-versus-frame scope per call and the refusals are in the header.

#### Editing

The Inspector's Sprite Animation section edits the event keys (a frame and a name each; a key past the run is kept and flagged; the list's component is made with the first key and removed with the last), a Bone Attach section picks the skinned entity and offers the joints of ITS skeleton (a joint the rig does not have is kept and flagged, since the rig can arrive a frame after the scene is read) with the offset, and a read-only list shows the tweens running on the entity. `tests/test_skeletal.cpp` draws the real panel in a headless ImGui frame over each; what a click does is for a pointer on a real window ([docs/planning/2026-12-18-s18-local-handoff.md](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-12-18-s18-local-handoff.md)).

### 8h. Feedback and juice: effects, cues and the glue (S27)

A hit wants a spark, a footstep wants a sound that is not the same sound twice, and a puff wants to be gone a moment later. Four pieces make that cheap, and they share one rule, which is which clock each of them lives on.

| | Clock | In the hash | In the replay | Simulation may read it |
|---|---|---|---|---|
| an effect's ENTITIES (the root, its children, `TimedDestroyScript`'s state) | the tick | yes: they are entities | reproduced | yes |
| an effect's particles, colours and counts | `TimeControl::worldDelta` (the frame's delta, set to 0 while the world is stopped, held or in a hit-stop and scaled by the time scale) | no | no | **no** |
| a cue's pick (`SoundCue::Resolve`) and a voice | the counter the caller gives (a tick or a frame) | no | no | **no** |
| an animation event's cue request (`PresentationCueQueue`) | drained on the frame | no | no | **no** |

#### An effect is a hashed entity with a lifetime in ticks

`Effects::Play` (`core/Effects.hpp`) instantiates a prefab (`PrefabSerializer::InstantiatePrefab`, the whole subtree), puts its root where it was asked and applies three optional parameters to what was made: a tint (every emitter's start and end rgb, its two alphas multiplied), a count scale (every emitter's capacity, rate and burst counts, `Effects::ScaleCount`: nearest, a half rounding up, never 0 from above 0, at most `ParticleSystem::kMaxParticlesPerEmitter`) and a lifetime. The entities are simulation state: they have stable ids, they are in the state hash, and they are made and destroyed in the `commands` step of a tick, exactly as a script's `spawnPrefab` does. So their lifetime is counted in TICKS and nothing else. The mechanism is a built-in script, `TimedDestroyScript` (parameter `Lifetime` in seconds, read as `Effects::LifetimeTicks(seconds, fixedStep)` ticks: the nearest whole tick, never fewer than one, a NaN, zero, negative or infinite value one, at most 2^24): its run count is script `state`, which the hash folds, so the entity is destroyed on exactly the Nth run, a world hold and a switched-off entity do not age it, and a replay from any checkpoint agrees. A script-less root is given the script when a lifetime is asked for; a root that has it has its `Lifetime` replaced; a root with another script keeps it, the request is logged and refused, and the other parameters apply (an entity has one `ScriptComponent`). `Effects::Stop` stops every emitter of the subtree and ends the root `Effects::StopTicks(longest particle lifetime, fixed step)` ticks later through the script's optional `TimedDestroyAt` state (a second stop never lengthens the first, and a sooner `Lifetime` still wins).

Scripts reach both through the effects block of ABI 14.15 (`ctx->effects`: `playEffect(prefab, position, params)` and `stopEffect(token)`). The calls are QUEUED like a spawn (`ScriptEngine::QueueEffect`, `QueueEffectStop`, `PendingCommands`): `playEffect` reserves the stable id the root will have and returns it as the token at once, the effect is made in the `commands` step of the tick that asked, the stops are applied after the spawns in id order and once each (two scripts that stop one effect leave the same end tick whichever ran first), and the 256-a-tick cap is shared with `spawnPrefab`.

**The clock decision.** An effect lives on two clocks, and they agree about the dial. Its ENTITIES age in TICKS (the script's run count): a hold counts the tick and runs no script, so it does not age the effect; a hit-stop passes frames and no tick, so it does not either; a time scale only changes how many ticks a second there are. Its PARTICLES are presentation (X6, in no hash) and age by `TimeControl::worldDelta`, the dial's number that 8c says freezes and slows the engine's per-frame animation and particles with the world (`ParticleSystem::Update(registry, timeControl.worldDelta)` in `SupersonicApp`; `TickPacer` sets it to 0 while the world is stopped, held, in a hit-stop or paused, and to the scaled feed otherwise). So a hit-stop freezes the spark it made along with the entity that carries it, and a half-speed world ages both at half speed. What differs is the grain: the entities end on a whole tick and the particles on a frame's delta, so the particles still alive when the entities end are cut with them (`Stop` waits the longest particle lifetime so a stopped effect fades instead), by at most about a tick of the clock. Frame pacing alone moves neither the entities, nor the hash, nor the tick an effect ends on: `test_feedback` runs a timed effect through the real driver at four frame cadences, under a hold, a hit-stop and a time scale, and holds the end tick and every tick's hash equal across the cadences. (The first form of this paragraph said an effect follows the frame delta and ignores a hit-stop; it does not, and the review pass of S27 corrected it.)

#### The cue and the presentation stream

`PresentationRandom` (`core/PresentationRandom.hpp`) is a STATELESS draw, `Draw(key, drawIndex)`, built on `RandomService::Mix64` and keyed by (cue id, a counter the caller supplies, a caller key, an ordinal), so a pick is a pure function of its inputs, no generator is advanced and no simulation stream is touched (a hundred sounds leave every hash where it was). `SoundCue` (`core/SoundCue.hpp`, the `.cue` file: `Mode` `Random`, `Shuffle` or `NoRepeat`, `Clips` with weights read in 1/1024 integer units, `Volume` and `Pitch` ranges, `Cooldown`) resolves to a clip, a volume and a pitch by `SoundCue::Resolve`, which is pure but for the cue's own memory (`SoundCueHistory`: the last clip, the plays, the last time) that the three history-dependent features read; that memory is presentation, not in a replay, and a replay resumed from a checkpoint does not reproduce a shuffle's position (audio is in no hash, so nothing diverges). `tools/cue_ref.py` is a second transcription held bit for bit by `test_feedback`. An `AudioSourceComponent` may name a cue (`Cue`): the audio system resolves it when a voice starts and keeps the effective clip in a runtime field, so `soundFile` and the restart rule are untouched.

#### The glue: an animation event names a cue or an effect

An event whose NAME starts with the exact lower-case prefix `cue:` or `fx:` and a path (`core/AnimationFeedback.hpp`) is read as a request; every other name is what it was. The two lists of 8g are on two clocks and the glue respects both.

- A SPRITE event is a function of hashed state, produced inside the tick's `sprites` step. `AnimationFeedback::DispatchSprite(registry, clock.tick)` is the last statement of that block (so a held tick, which runs none of it, dispatches nothing). `fx:` queues a spawn through `ScriptEngine::QueueEffect` at the entity's world position as the tick stands (with NO parameters: a plain `InstantiatePrefab`, so no tint, count scale or lifetime, and the prefab must end itself, with a `TimedDestroyScript` in it or an emitter that destroys itself; a prefab that fails to instantiate logs `spawnPrefab failed`), so the effect is made in the `commands` step of the SAME tick and is simulation state: the layer of the next tick sees it, and its id and lifetime script are in the hash. `cue:` pushes a request onto `PresentationCueQueue` (the path, the position, the TICK as the counter, `RandomService::EntitySalt` of the entity as the key), which `AudioSystem::Update` drains in the same frame. A sound started from sprite state never enters `AudioLedger` (the ledger is the simulation's shadow of the sounds a tick SCRIPT started, folded into the hash while it is active): it is a reaction to hashed state, heard, and nothing a tick can branch on.
- A SKELETAL event is frame-clock state, produced by `AnimationSystem::Advance` once a frame outside the hash and the recording, and the number of frames a machine draws depends on the machine. `AnimationFeedback::DispatchSkeletal` follows the advance in the frame. `cue:` goes through the same queue marked as a frame request (the drain gives it the audio system's frame count as its counter) and is heard one frame later, because the audio update runs before the animation advance in the frame. `fx:` is REFUSED, once-logged and counted: an entity made from frame state would make the state hash a function of the frame rate. A game that wants a puff on a footstep plays it from a layer's `OnFixedUpdate` or a tick script (`Effects::Play` is a call of the tick, and a tick that makes it makes it on a tick), or authors the footstep as a sprite event. `OnUpdate` is the frame's half, outside the tick, and an effect made there would be made on a tick that depends on the frame rate: it is not the place for it.
- The drain (`AudioSystem.cpp`) resolves each request against its cue, starts a one-shot in the Sfx group at priority 128 from where it fired with the distance model of an `AudioSourceComponent`'s defaults, and puts the cue's memory back if the engine did not start it. A sound past the maximum distance starts no voice and the cue counts it all the same, so the variation does not depend on where the listener stands. Two sounds of one cue and key that one TICK asked for differ by their ordinal (a sprite request's counter is the tick, and the drain counts the ordinal per cue, key and tick, so a tick's sound is the same variant whether a frame batched one tick or twelve; a skeletal request shares the drain's frame count and is counted per cue and key). **Only the sprite-event route is tick-keyed**: the `AudioSource` `Cue` route is keyed by the frame (`SoundCueHistories::frames` as the counter, the source's own `cueStarts` as the ordinal) and `Shuffle`, `NoRepeat` and `Cooldown` read the cue's own memory and the audio clock (`SoundCueHistories::now`, the sum of frame deltas), which are presentation and frame-ordered by design: a cue's variation there depends on the frame, as `PresentationRandom.hpp` says of a counter the caller picks. The queue is bounded (256, the rest counted), and it is filled the same with or without an audio device, so the simulation does not branch on there being one; a headless host drains nothing.

**Whose it is** (14.19). `Effects::SetOwner(registry, root, owner)`, or a script's `ctx->effects->setOwner` (queued with the effect, applied after the stops), puts a `FogOwnerComponent` on an effect's root: a
game's `FogHider` then hides the effect and everything under it with the unit (8t), and keeps the last answer once the owner has gone, so a muzzle flash of an unseen unit does not appear when the unit dies. An
owner of nobody clears it. It is presentation: in no scene, save, checkpoint or hash, so a restore loses it, and nothing but a `FogHider` reads it.

There is deliberately no `playCue` in the script ABI: a tick script that wants a sound uses the audio block and the ledger it already has.

#### Pooling

Measured, and not built (`tools/bench/spawn_bench.cpp`, Release, GCC 13.3, a shared box with a software Vulkan device not involved): `Effects::Play` of a two-entity effect prefab (a root with an emitter and `TimedDestroyScript`, a child with another emitter) with a tint, a count scale and a lifetime, and its destroy, costs 5.8 us and 34 allocations, three runs within 0.5 percent; the card's gate is 100 one-shot effects a second, which is 0.58 ms a SECOND (0.010 ms of a 60 Hz frame, a twentieth of a percent of a core). Reuse, the best case of a pool (an instance switched off and on, its document re-applied), makes the four-entity instantiate-and-destroy of the first measurement 1.16x to 1.29x faster in the runs made (16.0 us against 13.3 to 13.8 us, 69 allocations against 41), where the plan's gate for a pool is 2x. An effect is cheap enough that a game plays several hundred a frame before the spawn shows in the profile, and what a pool would still not save is the particles' own storage, made by the first `ParticleSystem::Update` of an emitter and in no measurement here (presentation, bounded by the emitter's capacity). A game that does want to reuse an instance follows the recipe of 3d: switch it off instead of destroying it and keep its own free list.

### 8i. Scene switching, and what a level change keeps (S19)

A load used to mean one thing: `registry.clear()`, then the file's entities. A game that wants the player, the camera and the HUD to survive a level change had nothing to say that to. Five small pieces say it, and every one of them is off until a game asks, so a scene, a hash, a replay and a corpus trace of a game that never does are what they were.

**Which load it was.** `SceneManager::ApplyPending` leaves a `SceneLoadInfo` (`core/SceneLoadInfo.hpp`) in the registry's context after every load or New scene that SUCCEEDED: the scene that was open, the one that is, the `LoadMode`, whether it was a New scene, the `SceneGeneration` the load produced and the load's message. `EngineLayer::OnSceneChanged` stays the ONE notification of a replaced scene and `SceneGeneration` the one counter; a layer reads the info inside the hook and compares generations (`info->generation == SceneGeneration.value`: the replacement it was told about was that load; anything else was an undo, a redo or Stop, which publish no info). A load that fails publishes nothing and bumps nothing; `SceneManager::LastLoadFailed()` and `LastLoadMessage()` are the answer to "did the load I asked for happen". The info is in no hash and no file. It is published by `SimulationDriver::ApplyPendingSceneLoad`'s call to `ApplyPending`, before `SyncScene` can run, and the tracker clear, the debug contacts clear and `UIInput::ResetNavigation` still follow it in the order they always did (`test_simdriver` holds the order).

**The run's tick.** Section 8e: a recording is indexed by `SimulationClock::runTick`, which a load does not restart, and a load is a `load <tick> <replace|switch|new> [<path>]` line of the replay file. `clock.tick` still starts again at every load, by design (a script's elapsed time must not depend on what the process ran before).

**What a Switch is.** `SceneManager::RequestLoad(path, LoadMode::Switch)` (a script reaches it through the ABI of 14.16, below). The mode is the REQUEST's: the default is `LoadMode::Replace`, every existing call is one, and a later request replaces an earlier one with its own mode. Stop, Undo, Redo, a New scene and the Play snapshot go through `DeserializeFromString` or a New scene, which are always a Replace: `PersistOnLoadComponent` is authored data that travels in a snapshot like any other, and Stop gives the snapshot's world back, so a kept entity of the play world is not in the edit world. `core/SceneSwitch.hpp` carries the rules; in order, inside `SceneSerializer`'s one reader (`applyScene`):

1. The file is parsed and validated BEFORE the world is touched, exactly as a Replace's is, so a Switch that fails (a missing file, a repeated id, a scene from the future) destroys nothing, publishes nothing and leaves the open scene as it was.
2. `SceneSwitch::MakePlan`: the kept set is every entity that carries `PersistOnLoadComponent` and every entity with such an ancestor (the parent chain is the only hierarchy link: `HierarchyComponent` has a parent and no child list; a Parent ring a hand-edited scene can hold stops the walk at the first entity it has seen). An EMPTY kept set is a Replace: the loader then takes its Replace path whole (the id counter goes back to the file's, `registry.clear()`), so a game may ask for a Switch on every level change and pay for a destroy loop only when something is kept.
3. `SceneSwitch::MakeRoom`: a kept entity whose parent is not kept becomes a root where it stood (`TransformSystem::CurrentWorldMatrix` before the link is cut, `SetWorldMatrix` after, one log line naming it). The placement is the SIMULATION's and not the frame's: a load is applied after the frame drew every interpolated body at its alpha (`Run`: `Interpolate()` before `ApplyPendingSceneLoad`), so the chain is first given back the pose the tick left (`InterpolationSystem::PutWorldPoseBack`) and the entity continues from the pose it was given (`InterpolationSystem::AdoptPose`: its authoritative current and previous poses are the placed one, so the next `interp-begin` has nothing to put back over it). Without that, a platform that was interpolated and a child that was kept put a number into the hash that depended on how the frame boundary fell, and a replay at another frame step diverged. A transform is a position, a rotation and a scale and nothing else: a rotated child of a parent scaled unevenly has a sheared world matrix, the re-root keeps the nearest TRS (the rule of `TransformSystem::OnParentDestroyed` for any parent that is destroyed) and says so in one warning naming it, so a game that scales a parent unevenly and keeps a rotated child of it should keep the parent too; a kept joint whose `connectedBody` is not kept lets go of it (one log line) and hangs from the world anchor as a joint with no other end does; every other entity is destroyed one at a time in the registry's own view order (collected first, since a view is not walked while it is destroyed from). That order is the history's: the free list it leaves decides which slot the file's first entity takes, so a recording that repeats the history repeats the handles (`test_scenemanager` pins that the file's entities take the destroyed slots in creation order, and that one history switched twice leaves the same handles, ids and hash).
4. `EventQueue::Clear`, and the file's entities are created and linked by `EntityListCodec::ReadArray`, as for a Replace. A kept entity keeps its stable id, and the counter is never put back: a Switch does not put it back to the file's (`EntityIds::ResetForLoad` is a Replace's), it raises it to the larger of the file's and the current one, so an entity the file does not number is minted past every id handed out so far. That is not "no id is reissued": the id of an entity the Switch destroyed is withheld from nobody, so a file that carries it explicitly gives it to one of its own entities (a number a save or a script kept for the destroyed entity then names the new one: `EntityIds`' own rule, that "never reissued" holds only while the scene stays loaded, is the same here), and only an id a kept entity holds, or still names, is withheld and renumbered as below. The file's entity whose id a kept entity holds, or whose id a kept entity's own reference still names (a camera rig whose target the switch destroyed: an id means the entity that holds it, so an incoming entity must not capture it), is not placed; it is given the next id from the counter, and every `EntityRef` of the FILE'S entities that named the old number (a camera rig's `target`, a socket's `skinned`, every EntityRef field of a described component: `SceneSwitch::ForEachReference` is the one list of where a reference lives) is rewritten to the new one, with one log line. A reference of the file's to an id no entity of the file holds is left as written: it may name a survivor, which is how a level points at the entity that persists. The cost of this pass is one visit to every described component of every incoming entity, and only when an id collided.
5. `++SceneGeneration`, then `applyPhysicsSettings` as for any load: a fresh clock (`tick` back to 0, `runTick` carried), `TimeControl::ResetRequests`, `RandomService::ResetStreams`, `AudioLedger::Reset` (the ledger is the simulation's shadow of the sounds a script started, not the sounds of kept `AudioSource` components, which keep their voices: the `on_destroy` hook stops the voices of destroyed sources only), the animation event lists and `CollisionExceptions` emptied. A kept interpolated entity and camera are asked to cut (`InterpolationSystem::Snap`, a request that writes nothing: the first tick's end makes the cut, so no frame slides an entity from the scene that was left to the one that opened, and the hash does not move). The first tick after it is told once by a derived `SCENE_LOADED`, so a kept script that listens sees it; a kept script's own state survives the load and the scene it was written for does not, so it re-finds the world by name on `SCENE_LOADED`. A script TOKEN does not survive (it carries the generation), and the advice is to re-find by name or keep the stable id.

**What a Switch does not do.** It does not de-duplicate: a scene that authors its own copy of a kept entity gets two and one warning (`SceneSwitch::WarnAboutCopies`), and the game destroys one. It does not touch a kept entity's components (but for a decal's `born`, which carries what the decal has lived over the clock that starts again, 8q): a kept camera rig whose target was destroyed holds the camera still, as an unresolved reference does today.

**What a Switch costs.** `spawn_bench` (its fifth measurement; Release, GCC 13.3, a shared four-core box, three runs) loads a ten-entity file into a world of 5,000 entities (1,250 four-entity units, one of them tagged) twenty times each way: a Replace takes 0.46 to 0.57 ms (the world is cleared in one call), a Switch 2.37 to 2.46 ms, so **a Switch costs about 1.8 to 2.0 ms more than a Replace in a world of 5,000 entities, 0.37 to 0.40 microseconds for each of the 4,996 entities it destroys one by one**, once, at the load, and in a frame that is already a load frame. About 0.66 to 0.68 ms of that is `SceneSwitch::MakePlan` (who stays) and nearly all of the Switch's 21,000 extra allocations are the plan's: one vector and one set for each parented entity's walk up its chain. A game whose level change is a 50,000-entity world pays ten times that and should read the number on its own machine; hoisting those two containers out of the walk is the first thing to change if it matters, and nothing else in the path scales with more than the entities destroyed.

**Whether an entity is kept is state.** `PersistOnLoadComponent` is an empty tag authored like `InactiveComponent`: `"PersistOnLoad": true` is written only when set (a scene with none is the bytes it was, a prefab and a duplicate carry it, the Inspector shows a checkbox beside Active, an undo step and the Play snapshot keep it), and `StateHash` folds it with its own domain word only while some entity carries it (`PersistOnLoad::Any`), so no recorded hash moves until a game tags something.

**What outlives a level: the globals.** A level change replaces the world, and a game has things that are in no entity and are not the next level's to start again (the score, the lives left, which door the player came through). Kept in a static of the game's own they are invisible to the hash (a replay that reads one diverges where it was set differently and says nothing), Stop does not put them back and no save can write them. `GlobalState` (`core/GlobalState.hpp`) is the registry's own store of named floats and named strings, made on the first set, and the rules are the header's:

- **A load of any kind leaves it alone** (Replace, Switch, a New scene, a load that fails): that is what it is for. Stop and Undo are different: they restore a SNAPSHOT, and a snapshot is the truth about the store.
- **It is in the editor's snapshots, and in no file.** `SceneSerializer::SerializeSnapshot` (the Play snapshot and every undo step) writes a `"Globals": { "Floats": {...}, "Strings": {...} }` block ahead of the entities, only while the store is not empty and sorted by name (so the same store is the same text, which EditHistory compares), at the digits that read a float back to the bit. `DeserializeFromString` puts the block's entries back and removes every other; a snapshot that has no block EMPTIES a store that exists (it never makes one), which is how Stop forgets what a play session set. `restoreGlobals = false` is the one exception, and the New scene is its only caller: its text is no snapshot of anything. The scene writer (`SerializeToString`, `Serialize`) never writes the block and a file load never reads one: a level is not where a score lives, and a file that carried one would make "load level 2" mean "load level 2 with somebody's score". A hand-edited block loads what it can, one warning (category `GlobalState`) says how many entries it skipped.
- **It is state.** `StateHash::Compute` folds it in a guarded term of its own, `GLOBALST`, after the audio ledger and before the game's contributors (the fold order every card shares), only while the store holds an entry: each entry is mixed alone and the results added, so the order set in is not state, and a number and a string of one name are two entries. `test_determinism` pins one world with a random stream, two globals and a registered contributor, so two of those terms trading places moves a number.
- **It is bounded,** because a snapshot is text written on every undo step: a name is 1 to 64 bytes with no control character, a number is finite, a string is at most 1024 bytes, at most 256 of each kind. A set that is refused changes nothing and returns why (`GlobalState::SetResult`), and a script's call logs it once (ABI 14.16, step 5).
- **What it is not.** A value that belongs to one entity belongs on a component; the rewind debugger does not rewind it (it restores transforms and velocities only, and has no history of the random streams either).

**What a script reaches (ABI 14.16).** `SupersonicScriptContext::globals` (`SupersonicScriptGlobals`, `core/ScriptGlobalsBlock.cpp`) is the store and the two kinds of load, for a plugin. Seven calls: `hasGlobal`, `getGlobal(name, fallback)`, `setGlobal` (numbers), `getGlobalString` (copied the way `snprintf` copies: at most `outSize - 1` bytes and a zero, the FULL length returned, -1 and an empty string for no such string), `setGlobalString`, `loadSceneMode(path, mode)` and `lastLoadFailed`. **The store's calls act at once**, where a spawn waits for the end of the tick: a global is state the next statement of the same pass may read, in the order the pass runs its scripts, which a replay repeats (the pass is the entity walk of section 8a, and its order is part of the state hash's argument already). Nothing about them needs the `commands` step, so they are in none of the tick's twenty steps' names: they happen inside `scripts`. A refused set (a bad name, a number that is not finite, a string too long, a full store) changes nothing, answers 0 and says why ONCE per reason per registry (category `ScriptGlobals`). **A load is queued** as `loadScene` always was: `loadSceneMode(path, SUPERSONIC_LOAD_REPLACE)` and the void `loadScene(path)` are the same request, `SUPERSONIC_LOAD_SWITCH` keeps what is tagged, a mode that is neither is refused with a line (a typo must not choose the kind of load that keeps entities), the last request of a frame wins with its mode, and the SceneManager applies it after the frame's last tick (`SimulationDriver::ApplyPendingSceneLoad`), so the next level's scripts first run on the frame after and READ what the last level's wrote. `lastLoadFailed` is `SceneManager::LastLoadFailed()`: the answer to the request, a frame later, for a game that shows a message and stays on its menu. The sample is `LevelSwitchScript` over `assets/scenes/LevelSwitchReplace.scene`, `LevelSwitchSwitch.scene` and `LevelSwitchNext.scene`; `tools/check.sh replay` and `headless` pin the two recordings (`PIN_LEVELSWITCH_REPLACE`, `PIN_LEVELSWITCH_SWITCH`), each of which holds a `load 46 ...` line made by a script inside the run.

### 8j. Where a game writes, and why a player's settings are not state (S20)

Three kinds of file leave a running game, and they have different owners. **A scene, a prefab, a material and a `.meta`** are the editor's, written by `AtomicFile`. **What belongs to the player** - a settings file, a save, the controls they changed - is written by the game, into a folder that is theirs and not the game's install. **A recording** (8e) is a log of a run. This section is the second kind: the folder, the layer that writes into it and reads from it, and the one rule that keeps it out of the simulation. Round 1 of S20 built the folder, the layer, the JSON writer and the settings; the save envelope and slots (step 4) and the checkpoint contract (step 5) are planned for round 2, on the merged tree after S19, and are not here.

**The folder.** `UserDataDirectory(application)` (`src/platform/ExecutablePath.hpp`) is `%APPDATA%\<name>`, `~/Library/Application Support/<name>`, the Android internal path or `$XDG_DATA_HOME/<name>` (only when absolute, else `~/.local/share`), the name cleaned by an allow-list, the folder made, and an empty path when it cannot be. `--user-data <dir>` (`LaunchOptions::userDataRoot`, made absolute when the line is parsed) and then `SUPERSONIC_USER_DATA` REPLACE THE PLATFORM ROOT and the cleaned name is still appended, so two games in one hermetic run never share a folder; an override that is relative or unusable returns an empty folder and never falls back to the real one, so a run that was told to be hermetic cannot touch a real save, by construction. Both mains, `SupersonicApp`'s constructor and `RunHeadless` apply the flag (`LaunchOptions::ApplyUserDataRoot()`); a game that resolves its folder in `main` before an app exists calls it itself after `Parse`. `UserDataFile(application, relative)` adds the guard a save needs to move between machines: relative, `/`-separated, every part 1 to 100 bytes of `[A-Za-z0-9 ._-]`, no `.` or `..` part, no trailing dot or space, no Windows device name (`CON`, `NUL`, `COM0` to `COM9`, `LPT0` to `LPT9`, also with spaces before the dot) and none of the suffixes the file layer makes (`.tmp-...`, `.bak`, `.bad-N`, in any case, since a case-insensitive file system makes `Settings.BAK` the file `Settings.bak`). A game whose own name is a device name has no folder (`UserDataDirectory("CON")` is empty): `%APPDATA%/CON` is the console.

**The write** (`src/platform/UserFile.hpp`, standard library only). `WriteAtomic(path, bytes, options)` makes the parent folders, reserves a UNIQUE temp by exclusive create (`<name, at most 48 bytes>.tmp-<token>`: creatable whenever the target is, and never shared by two writers), writes the bytes in two halves (the seam a killed-writer test stops at), flushes and `fsync`s it (`_commit` on Windows, `F_FULLFSYNC` where macOS has it), optionally copies the previous file to `<name>.bak` through a temp of its own, copies the permission bits, renames over the target (retrying a few times on Windows, where a scanner can hold the file for a moment) and `fsync`s the folder. Any failure removes the temp and leaves the target as it was, with one sentence that names the step and the system's reason; **there is no in-place fallback here**, where `AtomicFile` keeps its own on purpose (an editor that used to save and now refuses is a regression, a player's save that cannot be atomic is a failure to report). `AtomicFile` took the unique temp and the sync, so its name changed from `<file>.tmp` to `<file>.tmp-<token>` and a killed editor write no longer shares a temp with the next one. A temp left by a killed write is named for its file, never read by anything, and removed by the next good write of that file once it is a day from now in either direction (a clock that was wrong dates one ahead): `UserFile::SweepStaleTemps`, which `WriteAtomic` calls on every write and `AtomicFile` calls after the first good save of a file in a run (the import's bulk `.meta` writes opt out, since a listing of the folder per file would cost more than the writes). **A symlink where the file should be is written THROUGH** (the temp is made beside what it points at and replaces that, so a dotfile manager's or a synced folder's link stays a link): a policy, not an oversight, because planting a link needs write access to the player's own folder, and whoever has that can replace the settings file outright. `MoveAside` moves the link itself. A game with a stricter policy checks `std::filesystem::is_symlink` before it calls. What the layer costs a write is two `fsync`s (the file and the folder): measured here on a VM's `/tmp`, 0.33 ms a small file against 0.01 ms for a plain stream write (a 34 times difference of two small numbers; [docs/planning/2026-12-19-s20-local-handoff.md](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-12-19-s20-local-handoff.md) asks for the owner's disks). `AtomicFile` pays them for a scene, a prefab or a material, and a `.meta` pays them too, since it carries the guid and cannot be regenerated; only the sweep is skipped for it.

**What it guarantees, and what it does not.** A process killed at any point (the test kills a child between the halves with `SIGKILL`) leaves the old file whole or the new file whole, and the next write succeeds. A full disk, a read-only folder, a folder standing where the file should be and a name too long for the file system each fail with a sentence and leave the target alone. On Windows a whole path is 259 characters at most: the engine does not ask for long path support (no `longPathAware` entry), so a longer target is refused with a sentence. A temporary's name is up to seventeen characters longer than a short file's, so the layer names its temporaries and sweeps them in the extended `\\?\` form when they are past that: a target that fits is not refused because its temporary does not. It does NOT guarantee durability across a power cut on a file system or drive that acknowledges `fsync` without flushing (`FlushFileBuffers` and `F_FULLFSYNC` are asked for; what they are answered with is the hardware's), and it cannot protect a file somebody else is deleting under it. **What was exercised, and where:** exclusive create, `fsync` counted, rename over an existing file, the killed child, the read-only folder (as root by dropping to `nobody` for the call) and the full disk (`RLIMIT_FSIZE`) ran on Linux only; the Windows legs (rename over a file a scanner holds open, `FlushFileBuffers`, `fopen "wbx"` under MSVC, a profile folder that is not ANSI, a path past 260 characters, a process ended with `TerminateProcess`) and macOS's `F_FULLFSYNC` are written and NOT RUN, and are the steps of the handoff.

**The read.** `ReadWhole` reads to end of file, never trusting a size taken first, compares size and write time before and after, and retries a read that changed, and an open or a read refused with `EACCES`, `EBUSY`, `EAGAIN`, `EINTR` or `ETXTBSY` (what a scanner's sharing violation looks like), 4 attempts 25 ms apart, before it answers `Unstable` or, for a refusal that lasted, `Unreadable`. `MoveAside` renames a refused file to `<name>.bad-N` (first free N of 1 to 16, then the one moved aside FIRST is replaced, so a stuck bug cannot fill a disk: the move stamps the copy with its own time) and does the same for a DIRECTORY standing where a file should be. `ReadRecovering(path, accepts)` is what a store calls: the primary; if the caller's `accepts` refuses its text (truncated, empty, zeros) the primary is moved aside and `<name>.bak` is tried. A primary over `maxBytes` is NOT damaged (a newer build, or a person's own hand, can make a whole file that is larger): it is never moved, cut or replaced by the read, only passed over for the `.bak`, and whoever writes over the name next keeps a whole copy of it first (`PlayerSettings::Save`, which refuses to replace it when the copy cannot be made). A MISSING primary is a first run and the `.bak` is not read; an unreadable one is not moved aside, since it may be a permission and not damage. **A store loads before it saves**: `.bak` copies the file being replaced, so a store that saves twice without loading could replace a good backup with a bad primary, which `backupIf` (the file must itself read as the store's own document) and the move-aside both guard.

**The writer.** `Json::Writer` (`core/JsonWriter.hpp`) is streaming, never throws, and sets `Ok()` false on misuse (a value where a key is due, an end that closes nothing, a key written twice in one object, a second top-level value) and then writes nothing more, and `Take()` returns the document only when it is whole. A number is the shortest text that reads back and always uses a point, whatever the locale (a float is checked against the reader's own double-then-cast route, and the 2 floats of the 2^32 where that rounds twice are written with nine digits); a number that is not finite is `null`; a string or key that is not UTF-8 is written with U+FFFD for each bad byte (and two keys that clean to one are a key written twice); nesting past the parser's 64 is refused, so what it writes always reads. The reader takes `\u` as exactly four hex digits and a surrogate pair as one character. It replaces hand-built text for new writers; `InputMap` and `ComponentCodec` keep theirs.

**PlayerSettings** (`core/PlayerSettings.hpp`) is a plain struct a game opts into from a layer's `OnAttach` and from `main`; the engine never calls it. Video (fullscreen, a windowed size, a fullscreen mode with its refresh rate, the present preference, a frame limit, a render scale, a UI scale), audio gains by group NAME (so a game's own `DefineGroup` names persist with no new code), a language tag, the player's controls and a game's own keys are all optional and written only when stated. **The read is tolerant per field**: a wrong type, a number that is not finite, a window size that `IsUsableWindowSize` refuses, a refresh that is not 0 or 1 to 1000, a gain outside [0, 1] or a scale outside [0.25, 4] drops THAT field, with one warning that names its path (`Video.WindowWidth: ...`), and the rest is kept; a width with no height drops the pair. **Only a document that is not an object, not JSON, over 1 MiB or an object with no member (`{}`: this engine writes a `Version` into every file) is refused whole**, moved aside, and its `.bak` read. The limits: a game's own top-level keys and the unknown keys of each section are kept up to `kMaxKeptKeys` (1024), and the volumes up to the 16 group slots as a merged set; the rest are left out with one warning. A name is UTF-8, and a warning names a key with `\xNN` for a byte that is not printable. `Load` MERGES into what the caller set, so a field the file lacks keeps the game's default, and a whole-document failure leaves every value alone. **Unknown keys are kept and written back** (a game's own keys at the top level, a newer build's field inside `Video` and `Audio` as a private copy) and `Version` is 1: a larger one reads what it knows, warns, and is written back as it was. `Serialize` writes only what reads back without a warning and names what it left out, so one bad value from an options screen costs that value and not the player's file; a document over 1 MiB is written without its layout, and is not written at all when it is over then (the reader would refuse it whole, every start). `Save` is `WriteAtomic` with a `.bak`.

`Apply` asks the engine for what is stated, through the objects it published: `WindowControl` (a windowed size, then fullscreen; a fullscreen mode the monitor does not list - a file from another monitor - falls back to the same size at the highest rate offered, then to `SetFullscreen(true)`, as `WindowControl.hpp` prescribes), the present preference and the frame limit, `RenderScaleControl`, `ShadowQualityControl` (the shadow maps' sizes and the cap on the sun's reach), `UIScaleSettings::userScale`, the audio gains through `AudioVoiceControl::SetGroupGain` (a ramp; `GroupByName` finds the slot) and the live bindings; it returns a report of what it asked and what it skipped and why, and every request is deferred like any `WindowControl` request. `ApplyToManifest` sets what exists before a window does (width, height, fullscreen, present, frame limit, the shadow map sizes; it clears `fitWindowToMonitor` when the player chose a size, which would override it). A command-line flag still wins, because the manifest is second in the order flag, manifest, default. **The controls are the player's difference from the authored map**, in `controls.inputmap`'s own format (`ExportPlayerControls`, `ImportPlayerControls`, beside `SaveControlOverrides`, which calls the first): refused while a replay feeds the ticks, as `ApplyMapKeepingBinds` refuses. A game that keeps `controls.inputmap` (6e) leaves `Controls` out of its settings: one home per game; when both exist the settings file's is applied later.

**Settings are not state, with three doors that are the game's or the cadence's.** Nothing here reaches `StateHash`, a snapshot, a recording or a replay, and none of it runs inside a tick step (8f): the files are read and written only by code a game calls from a layer or `main`. What a setting can still do is reach the run from the other side, by something a tick reads. The table says which, and `tests/test_savegame.cpp` holds each row it names.

| | Where it lives | In the hash | In the replay | Simulation may read it |
|---|---|---|---|---|
| the settings file and its backups | the player's folder | no | no | **no**, from the file |
| window size, fullscreen | the window | no | the VIEW of each tick is recorded (`t N view`) | only as the view a camera rig is fitted to: a live run of CameraFollowDemo hashes differently at 1000x300 than at 320x180, and its recording made at one replays under the other |
| frame limit, present mode | the pacer, the swapchain | no | no | not directly, but they change how many ticks a frame runs in a real-time run, and a world where that shows (a parented collider reads the matrix the previous frame left, H1; an interpolated entity's final checkpoint hashes the drawn pose, H3) replays only at the cadence it was recorded at: a recording of the parented world made at 1/60 does not reproduce at 0.04 |
| render scale | the renderer | no | no | no |
| UI scale | `UIScaleSettings::userScale` | no | no | **yes, through one door**: the script ABI's `widgets.uiScale` returns it, and a script that moves anything by it makes the player's setting part of the run; a layer that does the same shows a recording made under one scale diverging under another |
| audio gains | the mixer (audio is outside the hash) | no | no | no |
| the live bindings (`Controls`) | `Input`'s map | no | no: a recording stores RESOLVED input values by name | no: a recording replays under any bindings (the apply is refused during a replay) |
| a setting a game reads INTO its own state (a difficulty) | the game's components | yes, because it is then state | only if the game records it | yes, and that is the game's decision |

So the claim is not "a replay gives the same result under any settings file". It is: **a replay reproduces under any settings file for a game whose ticks do not read one**, and a tick reads one through the last row, through `widgets.uiScale`, through the view when the world reads it (the recording carries that one), and through the cadence when the world is one of the cadence-dependent ones (parented colliders, interpolated entities). The suite holds each half: the same run of MainScene under two `--user-data` folders holding different settings, and under none, has the same hash and the same tick and a recording made under one replays under the other; a recording that carries presses of an action replays to one hash under two players' bindings and under none, and to another under a different set of presses; and the controls that show the harness can see: a layer that reads a setting into a transform, one that reads the UI scale, a camera world at two window shapes and a parented world at two cadences each change the hash or fail the replay. A game that reads a setting into the simulation puts it in its own state at the start of a run and records it with the run.

#### Save slots, rotation, migration and restore (S20, steps 4 to 6)

A save slot is a file, `<folder>/<name>.sav`, made by `SaveGame::Write` (`src/core/SaveGame.hpp`, namespace `Supersonic::SaveGame`) over the file layer above. Nothing here runs unless a game calls it: the engine never writes a slot, the sample plugin is unchanged, and the script ABI stays at 14.16 (no block, no function, the context is still 208 bytes). A game that never calls it records, replays and hashes exactly as before, and every pin is where it was (`test_savegame` holds that with a run that calls nothing and a run that only writes a slot: both record the version 2 file, byte for byte, and hash alike).

**The envelope.** `{"Version": 1, "Slot": {"Name", "PlayTime", "Scene", "EngineVersion", "SavedAt"}, "Globals": {...}, "Snapshot": {...}}`, written by `Json::Writer`, in that order, so that `List` reads the head of a file and never a snapshot. `Snapshot` is `SceneSerializer::SerializeSnapshot` (an entity reference in it is an X2 stable id, never a handle or an index) without its own `Globals` member; the store's S19 block is lifted to the envelope's `Globals`, only while the store holds an entry, and put back in the snapshot when the slot is restored. A slot with no `Globals` member EMPTIES the store on restore (S19's rule: absent, null or not an object empties it), so a slot written before the game used globals does not inherit the player's current ones. `PlayTime` and `SavedAt` are numbers THE GAME gives (`SaveGame::RunSeconds(registry)` is the run's ticks times the step): the engine reads no clock for either, because a wall clock in a slot is the one value a replay of a run that restored it could not reproduce, and the same world with the same words is the same file, byte for byte (a test writes it twice). `EngineVersion` is the script ABI's major.minor (`14.18`) unless the game says another, is information, and gates nothing. Text the game supplies is capped (name 128 bytes, scene 512, version 32), made valid UTF-8 (`Json::detail::CleanUtf8`), and a `PlayTime` that is negative or not finite is written as 0 with a warning.

**The name.** A slot name goes through `SaveGame::CleanSlotName` before it is joined to anything: `[A-Za-z0-9 ._-]` is kept, every other BYTE becomes `_`, spaces are trimmed at both ends and dots at the end, a leading dot becomes `_`, a name Windows reserves (`CON`, `NUL`, `COM1`) gets a `_` in front, and the result is cut at 48 bytes. What comes out always satisfies `IsSafeUserRelativePath("saves/<name>.sav")`, so `../../x`, `a/b`, `C:\x` and a name of dots are written INSIDE the folder (a test looks for the file where the traversal pointed and finds nothing), and an empty name is refused before the folder is made. Two names may clean to one, and on a file system that ignores case `A` and `a` are one slot: a game's menu names its slots with names that are already clean. `SaveGame::SlotFolder(application)` is `<UserDataDirectory>/saves` and is empty (with a reason) where the user-data folder is not available.

**The write and the rotation.** `Write` composes the envelope and holds it to what `Read` accepts BEFORE anything is written: an envelope over `kMaxSlotBytes` (32 MiB) is refused, one over `kMaxValues` (4,000,000 values) is refused (a slot the reader calls `TooLarge` would otherwise be written, and a recovery would then answer the player's newest save with an older one), each with a sentence that names the number and the limit; a `WriteOptions::maxBytes` above the default only warns that the engine's own `Read` would refuse the file. It also refuses a slot file that is a symlink (`WriteAtomic` writes through a link and names the backup after its target, so the generations would be split over two folders: a symlinked FOLDER is fine) and a primary that is itself from a newer build (`Version` above this one's: an older build must not rotate a newer build's save out of its window after two more saves). It hands the bytes to `UserFile::WriteAtomic` with `keepBackup` on (for two generations or more) and the shift of the older ones in its `backupIf` callback; the hooks the kill tests stand in are `afterFirstHalf` and `beforeCommit`, which round 2 added to `WriteOptions`. A slot keeps N generations (default 3, 1 to 8): `x.sav` is the newest, `x.sav.bak` the one before, `x.sav.bak2` the one before that. The shift is oldest first, one `rename` per generation, and EVERY older generation moves up one name, the oldest onto a SPARE name (`.bak<N>`, which holds nothing in a slot at rest), so that nothing is overwritten until the new file is in place; only the run of generations from `.bak` to the first gap moves. Then `WriteAtomic`'s own backup puts a copy of the current slot at `.bak` (through a temp of its own, so a `.bak` is never half written); all of it runs after the new bytes are complete in their temp and right before the final rename, so a process killed at ANY step leaves every generation where it was or one place older and never fewer than N whole ones (`test_savegame` forks a child, raises `SIGKILL` from the write's own step hook at each of seven steps (`temp-half`, `rotate-2-3`, `rotate-1-2`, `rotated`, `commit`, `committed`, `pruned`) over a three-generation slot, and reads what is left: the newest whole generation reads as a slot every time, and the next write succeeds). **A save that does not land puts the generations back**: if the final rename fails, the copy of the old slot cannot be made, or a rotation rename fails halfway, the shifts already made are undone (a test makes the commit fail and compares the folder before and after), so a failed save costs no generation. A primary that is not whole (the cheap check is a balanced, string-aware scan of its text, which also refuses text over the value cap) is NOT rotated: it is overwritten, so a run of saves over a damaged file cannot push its good older generations out of the window. A smaller N than the last write removes the generations above it, after the commit. A write that fails (a read-only folder, a file held where the slot goes, a full disk) leaves the old slot alone and says which step failed. **What the kill test is, and is not:** a killed PROCESS (`SIGKILL`); a power cut between two renames, where a file system may make the second visible before the first, is argued from the order (the new bytes are fsynced in their temp before any rename, and the directory is synced after the last) and not tested, and the handoff says so.

**The read.** `Read` never throws and answers `Ok`, `Missing`, `Damaged`, `TooLarge`, `TooNew` or `Unreadable`, with the migrated envelope and a sentence. The text is first scanned (depth 64, at most 4,000,000 values, so a 32 MiB array of ones that would need 600 MB is refused before it is parsed), then parsed strictly (duplicate keys, trailing content and invalid UTF-8 are damage), then checked: `Version` an integer from 1 to this build's, `Slot` an object, `Snapshot` an object with an `Entities` array of OBJECTS (a slot of `[1, 2, 3]` is `Damaged`, never an empty world to restore over the player's) and at most `EntityListCodec::kMaxSceneEntities` (1,000,000, the EnTT entity number's room) of them, `Globals` an object when it is there (a `Globals` that is not an object reads as none, with a warning; `NaN` is not JSON, so a slot holding one is `Damaged`, and a number that overflows (`1e999`) is skipped by `GlobalState`'s own rule when the slot is applied, the rest of the store loading). A leading UTF-8 byte-order mark is skipped, by `Read` and by `List` alike. The parse moves the snapshot and the globals out of the tree it made and does not copy them (`Json::Value::Take`), and `Restore` moves the snapshot on into the request: **measured on GCC 13.3, Release, Linux x64, for a 7.98 MB slot of 3,990,000 values, the parse's peak was 1,143,124 KB with the copies and is 610,708 KB without, and a `Restore` followed by `ApplyPending` peaked at 624,480 KB**, so the header's figure for the largest slot a build accepts is about 611 MB to read and 625 MB to restore, not the 600 MB it first said for one copy. A MISSING primary is `Missing` and is not answered from `.bak`: a slot the player deleted must not come back. With `recover` (what `Restore` uses, off for a plain `Read`) a DAMAGED primary (or a folder where the file should be) is replaced by the newest older generation that is whole, in this order: the older generation is read FIRST, with nothing moved; the damaged file is then COPIED aside to `<name>.sav.bad-N` (evidence is never deleted: a folder standing in the way is moved, since a rename cannot replace it); and the older generation's text is written over the primary in ONE atomic rename, so the slot's name holds a file at every instant and a process killed at any step of it (`test_savegame` kills a child at each) leaves a slot that reads. When no older generation is whole the damaged primary is moved aside as before, and the error says so. **A file over a LIMIT is not damaged** (`TooLarge`: its size, its value count or its entity count, against the engine's limit or the caller's `maxBytes`): it is never moved, never cut and never replaced, and the older generation is read in its place, so a caller that passes a smaller `maxBytes` than a slot's size does not lose the slot. An unreadable primary (the file is held, the permission is refused) reads the generations WITHOUT moving anything. A slot from a newer build (`Version` above this build's, or a snapshot version above `AssetVersion::kScene`) is `TooNew`: refused with the sentence `AssetVersion::TooNewMessage` writes for a scene, never migrated, never loaded, and never moved aside (a newer build's file is not damaged, and moving it would lose the player's progress when they go back to that build). **It is not answered from an older generation either**, a DECISION: a flipped digit in `Version` reads exactly as a newer build's file, and the engine does not put a player back in time on a guess; a game that wants the older save (after a downgrade) reads it by name, `ReadFile(GenerationPath(slot, 1))`, and `Queue`s it, and a test does that.

**List.** `List(folder)` reads the first 16 KiB and the last 64 bytes of every `*.sav`, with a scanner that is aware of strings (a `}` inside a name is not a bracket), and never parses a snapshot, so fifty slots cost fifty small reads. A file that is empty, not an object, has no `Slot` in its head, does not end in `}` (a truncated write), is hostile (control bytes, a depth past the cap, a name that `CleanSlotName` would change) or is over the cap lists as unreadable with its reason, and `List` moves nothing and never throws. More than 4,096 files list the FIRST 4,096 BY NAME and say `truncated`: it keeps the 4,096 smallest names of a folder as it reads it (a heap, so the cost is the folder's size and the memory is 4,096 names; at most 1,048,576 directory entries are looked at, `List`'s second argument, which only a test lowers), so the entries that appear do not depend on the order a file system lists in (a test builds 66,000 files in shuffled order and compares). **A list is a hint and `Read` is the verdict**: a snapshot damaged in its MIDDLE still lists as readable, because the head and the tail look right (a truncation that ends on a nested `}` does too), and the menu that shows it should offer `Restore` and show the answer. A list never says a slot is readable that `Read` would refuse for its size, its value count or its `Version`, and never refuses one `Read` would accept for a byte-order mark.

**Delete** removes the oldest generation first and the slot itself last, so an interrupted delete leaves a slot that is still whole and still listed, never an orphan `.bak` with no primary. `.bad-N` files are left: they are evidence.

**Migration** is the table in the style of `AssetVersion::Migrate`: `SaveGame::Migration{from, apply}`, one PURE function per hop (the same envelope in, the same envelope out, nothing read from the machine), `Migrate(root, from, schema)` with the schema injectable so a suite can drive the hop machinery at a version this engine has not shipped. The shipped table is empty at version 1, and a test requires `hops.size() == version - 1`. A file version below 1, a gap in the table, a hop that refuses and a version above the schema's are each refused with a sentence, and a refused migration leaves the file where it is. The snapshot inside is migrated by `AssetVersion`, not by this table.

**Restore is a REPLACE through the load path S19 built**, not a second one. `SaveGame::Restore(registry, folder, slot)` reads the slot (recovering a damaged primary), and queues `SceneManager::RequestRestore(snapshot, label, scene)`; the world changes where a scene load changes it, in `SimulationDriver::ApplyPendingSceneLoad` at the end of the frame (the tick's `load-break` ends the frame's ticks as it does for `RequestLoad`), never inside a tick. `SceneManager::ApplyPending` calls `SceneSerializer::DeserializeSnapshot`, which validates the whole document before it touches the registry (a duplicate `Id` is refused with the registry as it was), then applies the entities, the physics and environment settings and the globals as `DeserializeFromString` does for a play/stop snapshot. A restore that fails destroys nothing and sets `SceneManager::LastLoadFailed` with the sentence; a success publishes `SceneLoadInfo` with `mode = Replace`, `isRestore` and the slot's label, marks the scene dirty, and adopts the slot's `Scene` as the current scene path when it has one. It is a Replace and not a Switch because a slot already holds the persistent entities: a Switch would keep the live ones and load the slot's copy beside them, and a test holds the difference (one persistent entity after a Restore, two after the same snapshot loaded as a Switch). A later `RequestLoad` or `RequestNew` in the same frame replaces a queued restore, and the reverse, as two loads always have. **Call `Write` and `Restore` from a tick** (a layer's `OnFixedUpdate`, a script), as `TweenSystem::Start` is documented to be called. Queued from a tick, the `load-break` step ends the frame's ticks at once, so the `load <tick>` line and the checkpoint after it do not depend on how many ticks a frame holds; queued from per-frame code (`OnUpdate`, a frame-scope UI handler) the load lands on whatever tick the frame ended on, so the recording of a real-time run differs with the frame rate (it still replays, since the line holds the tick), and a `Write` there saves the state of whichever tick the frame ended on. The engine refuses neither. **What was measured:** one tick a frame only (a headless host runs no other cadence, so a Restore queued from `OnFixedUpdate` at two frame steps was NOT run); the rest is read from `ApplyPendingSceneLoad` and `RecordingSession::NoteSceneLoaded`.

**What a replay holds of a restore, exactly.** The recording gets the line S19 writes for any scene change, `load <tick> replace saves/<slot>.sav`, with the SLOT's label (a path relative to the user-data folder, never a machine's path) where a scene's path goes, and the next checkpoint's hash, which covers the restored world. NOTHING of the slot's bytes is in the file, and nothing about a slot is in the file of a run that used none. So:

- a replay needs the SAME slot at the replay: a hermetic replay keeps the slot with the recording (`--user-data` pointing at a folder that holds it);
- a different slot file diverges, through the checkpoint: AT the load tick when the load tick is a multiple of 60 (the checkpoint is taken at the top of that tick, after the load), and otherwise at the next checkpoint, up to 59 ticks later (measured by `test_savegame`: a restore at tick 60 diverges at tick 60, a restore at tick 30 is caught at tick 60). That is a property of when checkpoints are taken, not of slots. Putting the slot's hash on the load line would catch it at the load tick, and would change the replay format (a new version of a file S19 just wrote): left for the owner's decision, card S20 open question 5;
- a replay that finds no slot at all never makes the load its recording lists, and diverges at the checkpoint (measured: tick 60, for a load recorded at tick 60); a restore the recording does not list diverges too (measured at tick 60, the tick it happens in that case).

**What a slot does not bring back.** A snapshot is the scene codec's document, and the codec writes what an author places. The state a RUN adds is not in it, and it is not all in the hash's blind spots: it is in the hash (`StateHash`), so a restore that left it behind is a different continuation. `test_savegame` measures it (the case `testWhatASlotDoesNotBringBackIsMeasuredAndTheContractIsNotMet`): a world of a floor, five crates that fall and go to sleep, a conductor with a script that counts ticks and keeps a timer, and a drifter that draws from a random stream every tick; run 240 ticks, write a slot, run 60 more ticks keeping the hash of every tick (61 hashes, the control is two runs of this that agree); then a fresh host in the scene's floor alone restores the slot at the end of its first frame and runs 60 ticks the same way. The contract the item asked for, "the restored world hashes as the original continuing", is NOT met by a restore alone, and the table says which facts it lacks. Measured on GCC 13.3, Release, Linux x64 (`[S20 measured]` lines of the suite):

| What is put back by hand after the restore | First of the 61 hashes that differs from the original's | Hashes that differ |
|---|---|---|
| the restore alone | the first (the hash right after the restore) | 61 of 61 |
| + the sleep state of the bodies (`isSleeping`, `sleepTimer`, `sleepPosition`, `stirringAtStepStart`) | the first | 61 of 61 |
| + the script state (`ScriptComponent::state`, `elapsed`, the clock origin) | the first | 61 of 61 |
| + the scene clock (`SimulationClock`, other than the run's own tick count) | the first | 61 of 61 |
| + the random streams (`RandomService::ToBytes`) | the first | 61 of 61 |
| + all four | none | **0 of 61: the original's trail, hash for hash** |

What a restore alone leaves, by fact: **no body is asleep** (0 of 5, where 5 of 5 were), because the codec omits `isSleeping` and the sleep timer (`ComponentCodec.cpp`), and a body that wakes is a body the next ticks move; **no script has any state** (the counter and the timer read as absent, where the script had counted 240 ticks), because `ScriptComponent::state` is not serialised; **the scene clock starts again** (tick 0, where the slot was written at 240), because `applyPhysicsSettings` installs a fresh `SimulationClock` (the run's own tick count, `runTick`, is kept and is in no hash); **the random streams are not the saved ones**, because they are reset on a load and are not in the snapshot. No ONE of the four is enough (each row above still differs from the first hash), and the four together are the whole of it for this world: with them put back by hand the trail is the original's exactly. Which also says what the world does NOT lose: a second case, `testWhatASlotDoesBringBackIsBroughtBackBitForBit`, holds that a restore brings back, bit for bit and by name, the position, rotation and scale of every entity, a body's velocity, spin and mass, a collider's size, every stable id, the parent links (pointing at the restored parent and not at a handle of the registry the slot was saved from), the globals, gravity and the ground plane, the environment's settings and the snapshot itself (a re-serialised restored world is the saved text, byte for byte).

**What else a restore resets**, which the table above does not show because none of it is in a slot and none of it is in that world's hash. A restore applies the same reset a scene load does (`SceneSerializer`'s apply of the physics settings, then `SimulationDriver::ApplyPendingSceneLoad`), and `test_savegame` measures each (`testWhatElseARestoreResetsIsMeasured`, the `[S20 measured] reset by a restore` and `tracker` lines; GCC 13.3, Release, Linux x64): the **dial of time** (`TimeControl`) goes back to real time, so a scale of 0.25, a pause, a world hold and a counted hold of 30 ticks and a hit-stop of half a second set when the slot was written are all gone, except `unscaledSeconds`, the process's own clock, which stays; **events emitted and not yet delivered** are dropped (1 pending before, 0 after) and the first tick after a restore is handed one `SCENE_LOADED` event, as after any load; the **audio ledger** is emptied and counts handles from 1 again (a handle a game kept names nothing, or another voice); the frame's **animation events** are cleared; the **collision exceptions** (`PhysicsSystem::IgnoreCollision`) are emptied; and the **contact tracker forgets what was touching**: a crate lying in a trigger when the slot was written is announced as an `Enter` again on the first tick after the restore (measured: the original saw one `Enter` in its first 90 ticks and none in the 30 after the save, the restored run saw one on its first tick), so a game that counts enters, or opens a door on one, will do it twice. A game that needs one of these across a save keeps it in its own state (`GlobalState`, or the components the codec writes) and sets it again after the restore: the engine does not guess which of them a game means to keep.

So for a game whose state is what the codec writes, whose bodies are awake when it saves and which holds none of the facts of the last paragraph that it needs kept (a turn-based or room-based game that saves at a checkpoint, an adventure that saves while nothing is rolling), a slot continues the run, as far as this section measured it: the second case of the suite shows the world's own facts coming back bit for bit, and the table shows the four it does not. A game with sleeping bodies, a script that counts or a random stream it draws from during play will continue DIFFERENTLY from where it stopped, and a replay of a run that restored will reproduce that difference exactly (the restore is deterministic: same slot, same continuation). That is the default (`SaveGame::SnapshotMode::Gameplay`) and it stays so: a game that needs an exact continuation asks for the checkpoint mode below, or keeps its own counters in `GlobalState` (which a slot does bring back) and wakes its bodies on purpose.

**The checkpoint mode (S20R).** `WriteOptions::mode` and `RestoreOptions::mode` take `SaveGame::SnapshotMode::Runtime`. The slot is the same envelope with one more member, `"Runtime"` (`src/core/RuntimeState.{hpp,cpp}`, `"RuntimeVersion": 1`), between `Globals` and `Snapshot`, and a restore that asks for it gives back a run that continues BIT FOR BIT: the same state hash at every tick as the run that wrote it, on the same build, tick step and per-tick input. `test_checkpoint` holds that with a Gameplay control beside every case that must differ. The block carries:

- the entity handles, versions and free list, and the order each component pool is walked in (`ResetEntities` rebuilds the entity storage before the scene's entities are made, so a script's stored handle and the next `create()` are the original's, and an entity with no stable id is not given one);
- per entity: a body's sleep state, a character controller's state, a moving platform's, a projectile's (ticks lived, pierces and ricochets spent, what it passed through), a camera rig's (trauma, look-ahead, held position), a script's `state`, `elapsed` and baseline, whether a joint is broken, interpolation histories, tweens and additive scene membership;
- per world: the clock (tick, held ticks, step), a world hold, pending events and whether a `SCENE_LOADED` is still owed, the random streams, the audio ledger (handles, voices, group volumes), collision exceptions and the loaded additive scenes;
- the driver's: the contact tracker's memory (what was touching, the order its exits are walked in, the pairs still approaching) and the frame pacer's remainder;
- the game's: one string per registered runtime contributor.

**What is refused, before anything changes.** A `Write` inside a tick, with script commands pending, with a scene load or operation queued, while a restore is still being applied, without a driver (a registry outside a host), with a value that is not finite (or a camera rig or parallax value its field does not allow: the scene text would write another number in its place, `SubstitutionWatch` in `core/FiniteNumbers.hpp` counts every one and a `Write` that made one is refused), with a component storage nobody can name, or with a `StateHash` contributor that has no runtime contributor of the same name. A `Restore` of a slot with no block, of a block from a newer build or one that is not whole, or one that names a contributor nobody registered. Each says why in a sentence.

**What a game owes.** A contributor per `StateHash` contributor (`RuntimeState::RegisterContributor(name, save, load)`), and `RegisterStorage<T>` for a component storage of its own whose order it reads (the values travel through `ComponentCodec::RegisterComponent` or the contributor). The loads run in the first tick after the restore, after the layers' `OnSceneChanged`, so between the restoring frame and that tick a hash does not yet hold the game's state. A layer's `OnSceneChanged` must not spawn or draw a random number on a restore (`SceneLoadInfo::isRestore`).

**What is not carried**, on purpose: a key press latched in the save frame, presentation (particles, voices, poses, UI focus, skeletal events of a frame), the pacing dial (scale, pause, hit-stop, which are not in the state hash) and anything a game keeps outside the registry and its contributors. A new CONTEXT object that holds simulation state would not be caught by the storage or contributor guards: `EngineStorages()` is checked against every `*Component` in the headers, and the context is not.

### 8k. Scenes beside the open one, and loads that wait for nothing (X4)

A level change used to be one thing done at one moment: the world is cleared (Replace) or thinned (Switch) and the next file's entities appear. Section 8i keeps what a game says it wants kept; this section is for a game that wants a second scene IN the world as well (a room that streams in, a boss arena opened beside the corridor) and, from steps 2 to 5 of the card, for the part of a load that does not need the world at all (reading and decoding files) to happen before the load is asked for. Every piece is off until a game asks, so a scene, a hash, a replay and a corpus trace of a game that never does are what they were.

**The primary scene and the additive ones (step 1).** `SceneManager::RequestAdditive(path, id)` and `RequestUnload(id)` (`core/SceneMembership.hpp` is the header and its comment the contract). The scene a Replace or a Switch loads is the PRIMARY scene and owns the world's state: the Physics, Environment and Rendering settings, the clock, `TimeControl`, the random streams, the audio ledger, `CollisionExceptions`, the animation event lists and the event queue. An additive scene is a set of entities and nothing else: `SceneSerializer::DeserializeAdditive` reads the file with the same reader (`EntityListCodec::ReadArray`), parses and validates it BEFORE the registry is touched (so a refused request is not a partial one; the validation includes the registry's entity number: a file that would take the live world past `EntityListCodec::kMaxSceneEntities` is refused, as a Switch's kept set is counted), creates the entities after the ones that exist (the S19 mint rule: an id the file carries is kept when no LIVE entity holds it and no live entity's `EntityRef` still names it, and renumbered from the counter, with `SceneSwitch::RewriteReferences` making the references follow, when it is; an entity the file does not number gets the counter's next number. The counter never hands a number out twice and never goes down, but a number the file carries is placed even if an entity that is gone held it, so a scene loaded again gets back the numbers its file gives it where nobody holds them, and a number a game kept for an entity of an unloaded scene is not a handle: reserving every number ever used instead was considered and not done, as in S19's review, because it would renumber nearly every file a level change loads for a guarantee X2 never made), puts `SceneMember{id}` on each, and records the scene in `LoadedScenes` (the registry's context, made by the first one). It does not bump `SceneGeneration`, publishes no `SceneLoadInfo` and clears no event: those two say "the world was replaced" and nothing was.

**Where it is applied.** In `SimulationDriver::ApplyPendingSceneLoad`, at the frame's end with a Replace: `SceneManager::HasPending` is true while an operation is queued (so the tick's `load-break` step ends the tick loop, and no operation lands in the middle of a tick), `ApplyPending` runs first (a level change asked in the same frame is applied before the additive load, which then opens in the new world), then `ApplyPendingOperation` is called until it says false: every unload, then every additive load, each group in request order, one per call. None of them resets the pacer, clears the contact tracker or calls the editor's hook; the asset watcher is told by the next frame's sweep, which keys on `LoadedScenes::operations` beside `SceneGeneration` (`AssetRefs::SweepSignal`), so the new files are watched at once and not at the next eighth frame. Each that worked tells `RecordingSession::NoteSceneOperation`, which reads `LoadedScenes::last`, and each that was refused logs and changes nothing. `SceneManager::LastLoadFailed` is the primary scene's and is not touched; `LastOperationFailed` is the additive pair's.

**What an unload does.** `SceneMembership::Unload` builds a `SceneSwitch::Plan` whose kept set is everything that is not a member of the scene, less the decals `Decals::Place` made on a member or on such a decal (8q: a surface takes its decals), and calls `SceneSwitch::MakeRoom`, the function a Switch destroys with: the members and those decals go one at a time, any other entity that is not a member and hangs from one is made a root at its world pose, a joint whose other end goes is released, and the ids of the destroyed entities are not withheld (the counter has gone past the numbers it handed out and does not come back; a file that carries one of them gets it, so a scene loaded again after its unload has its entities' numbers back where nobody else holds them). A reference to a destroyed entity resolves to nothing, as for any destroyed entity. A Replace, a New scene, a snapshot restore (undo, redo, Stop) and a restored save slot (8j: the slot holds every entity of the world, an additive scene's among them, and no marker, so the slot brings them back as one world) forget the scenes with the world (`SceneMembership::ForgetAll`; the marker is in no file, snapshot or prefab, so the Play snapshot flattens them into the world it restores), and a Switch flattens them (`Flatten`: the entities it keeps lose the marker, the rest are destroyed as the Switch destroys everything it does not keep).

**What it is in the state hash.** `StateHash::Compute` folds `SceneMember{id}` into an entity's term with its own domain word, only while some entity carries one, and the ids and entity counts of the loaded scenes in a global term after the globals and before the game's contributors, only while any is loaded. The paths are not folded (a scene renamed on disk is the same world). The id counter is folded as ever, so a world that loaded a scene and unloaded it is not the world that never did until the counter agrees: the counter went past the numbers the scene's load handed out.

**What a recording says.** Two more lines of the list of section 8e's `load` lines, in the same header and under the same rules: `load <tick> additive <id> <path>` and `unload <tick> <id>`, keyed by the run's tick, version 3, written only by a run that made one. A replay compares each as it compares a load: a different operation, id or tick diverges at that tick and in words; a different path is a warning and the checkpoint is the proof. The `RecordingSession` compare is one function for every kind of line (`noteLoadLine`); the four sentences S19 pinned for a primary load are the same bytes.

**Loading off the main thread (step 2).** Steps 3 to 5 decode and parse on workers, so the loaders had to be safe there, and the audit says which are and which needed a change:

- **`AssetDatabase`** (every loader resolves references through it) holds a mutex over its maps and counts. Its per-load numbers (`stats()`, `ResetStats`, `ReportUnresolved`) go to a thread-bound `AssetDatabase::ScopedLoadContext` while one is alive on the calling thread, and to the shared counts otherwise, so a load on a worker never resets the numbers a main-thread load is about to read; a quiet context also keeps a parse's warnings to itself. (`Prepare`'s own staging parse runs on the calling thread, under a quiet context, so the real load's counts and warnings are not spent by the rehearsal; the context is what would let it run on a worker.) `Scan` reads the disk first and swaps the maps in one step. `Import` holds the lock for its whole walk, file reads and log lines included: it is an editor action (or a startup step) and a worker's `Resolve` waits for it. Narrowing that was considered in the review pass and not done, since it is a rewrite of `Import` for an action that is not made while a level streams.
- **`JobSystem::Submit`** returns a `JobHandle`: an atomic done flag (release by the worker after the job's writes, acquire by the reader), the exception the job threw, and a `Wait` that is that job's and not the pool's. While it waits it runs the queued jobs that are ITS OWN (a job it was returned for, a dispatch's groups) and never another handle's, so it may be called from inside a job and never takes a long unrelated decode onto the waiter's stack (the first version helped with any queued job, which let one `Wait` run three unrelated 40 ms decodes on the main thread and nest without bound inside workers: review pass, finding 5); `JobSystem::Wait()` (everything) may not, and stays the pool owner's. With no pool the task runs inline before `Submit` returns, so a headless run loads exactly as a run with workers does.
- **The vendored decoders.** stb_image keeps its failure reason in a `thread_local` (`STBI_THREAD_LOCAL`, on for GCC, Clang and MSVC; the engine never calls `stbi_set_flip_vertically_on_load`, the one process-wide flag, so it is a constant). tinygltf's state lives in the `TinyGLTF` object `GltfLoader` makes for each load. stb_vorbis rewrites a CRC table on every open, dr_mp3 sets a SIMD flag on its first init and dr_flac sets its CPU flags on its first open; each writes the same value every time, which is a harmless race in practice and a race all the same, so the three opens (not the decodes) go through one lock, `DecoderOpenLock()`. Windows' `startMediaFoundation` held three function-local statics with no lock and now runs under a `std::call_once`. The audit and its grep output are in the card's "As built".
- **`JobSystem::Dispatch` returns a handle too (found in step 3, not in step 2's audit).** `MeshData::computeTangents`, which `GltfLoader::Load` calls for every submesh, dispatched its per-vertex pass and then called the pool-wide `JobSystem::Wait()`. On a worker that never returns (it waits for the job that is waiting), and on the main thread it holds the frame until every unrelated decode in flight is over. The first run of `test_assetprefetch`'s real-decoder case on a pool hung there. `Dispatch` now hands back the dispatch's own completion (a counter of its groups; the last to finish stores the handle's done flag), and `computeTangents`, `TerrainGenerator` and `ParticleSystem` wait on that. The grep for `JobSystem::Wait` over `src/` now finds only `Shutdown`; `test_jobs` holds a dispatch waited on from inside a job, on pools of one and three workers, and a dispatch's wait that returns while an unrelated job is still running, and (review pass) that a handle's wait never runs another job, a decode queued ahead of its own work included.
- **What was not touched:** the registries (`TextureRegistry`, `MeshRegistry`, the audio engine's clip table) are still the main thread's, and the log, which has always locked.

**Reading a level before it is asked for (steps 3 and 4).** `core/AssetPrefetch.hpp` is a process-wide cache of DECODED assets, keyed by the key the consuming registry already uses, so no second notion of identity exists:

| Kind | Key | Decoded by (on a worker) | Taken by | What the consumer still does on the main thread |
|---|---|---|---|---|
| Texture | `"srgb:"` or `"data:"` + path | `stbi_load` forced to RGBA8 | `TextureRegistry::Acquire` | the `.meta` read, `FixAlphaBorder`, the upload, the log line |
| Model | `"file:"` + path (`.gltf`, `.glb` only) | `GltfLoader::Load` (which also writes a glb's embedded images under `cache/gltf/`) | `MeshRegistry::Acquire` | `BuildSections`, bounds, the upload |
| Clip | the clip's path | `AudioClip::Load` | `AudioEngine::LoadClip` | the engine's own cache, the length service, the log line |

An entry is Pending (a worker is on it), Ready, Failed or Installed (taken). A request for a key that is Pending or Ready does nothing, so one decode is made per key however many callers ask; one for a Failed or Installed key decodes again. A `Take` of a Pending entry WAITS for its worker (and runs other queued jobs while it does), which is what keeps a main-thread consumer from decoding the same file twice. A glTF's embedded images are written under `cache/gltf/` to a sibling and renamed over their name (`AtomicFile`, review pass), because the importer is also called by loaders that do not ask the cache (the animation and hull caches) and by a consumer whose entry was released while its worker was still running: two loaders that both find no extraction write the same bytes and the last rename wins, which costs one decode and never leaves a half-written file for the other to read. A Failed entry is never handed over: the consumer decodes for itself, logs what it always logged and caches the CALLER'S fallback against the key, as the registry has always done, so a prefetch can neither hide a failure nor install one. `Invalidate` (textures, models) and `UnloadClip` forget the entries for the path, so a decode of the old bytes is never taken after a hot reload of a path the watcher watches. A path nothing watches yet (the watcher covers the open scene's paths and `Prepare` registers none) is held by the entry itself: it keeps the size and modification time its file had before the worker read it, and a `Take`, and `InstallReady` before it offers one, compares them with the file as it is now. A difference is a miss: the entry is released and the consumer reads the file (`InstallReady` asks a worker to read it again, and offers it at a later call). Only the named file is looked at, not what a `.gltf` refers to, and an edit that leaves both the size and the time as they were is not seen, as for the watcher. An upload is a second window: `PrewarmStep` moves a decode into its registry frames before the swap, the entry is then spent and nothing names the path yet, so an edit there would be adopted by the watcher's first look. The app therefore tells the watcher of every take (`WatchTakenDecodes`, a hook of the cache): it watches the file from the size and time the decode read (`AssetWatcher::WatchFrom`; in the editor a picture's `.meta` too), and an edit made at any point after that is a change the next poll sees, invalidates and reads again. A path already watched is left as it is, and with `GameManifest::assetWatching` off nothing watches anything. It is a development-time matter (a shipped game's files do not change) and it is in no hash. What is not prefetched: OBJ models, the pictures a glTF refers to (its sections ask the texture registry for them when first drawn, as they did), UI images, convex hulls, materials. An ENVIRONMENT's bake (S21; the key is the path, the intensity's bits and the four sizes) is a fourth kind: `Prepare` asks for the scene's HDRI and the first probe that is on and names a file (`EnvironmentBake::kProbeSlots`), a worker runs `EnvironmentBake::Bake` (reading the renderer's disk cache when the app gave one), releasing the entry tells a running bake to stop, and the renderer takes it, not an installer: `PrewarmStep` never counts it.

The cache is off in the library (`AssetPrefetch::SetEnabled`); `SupersonicApp` switches it on unless the run is `--hidden`, `--replay` or `--headless` (`LaunchOptions::wantsPrefetch`), registers one installer per kind (and the watcher's hook above), and removes them in its destructor. Nothing asks it to decode until a caller does (`RequestTexture`, `RequestMesh`, `RequestClip`; step 5's `SceneManager::Prepare` is the caller a game uses), so switching it on changes no run that does not. **Nothing in it is in a hash, a recording or the tick.** The world after a load is the same whether an entry was a hit, a miss, slow, fast or failed; what changes is which thread decoded and which frame a GPU upload happened in.

**The upload budget.** `SceneManager::PrewarmStep(maxUploads)` calls the installers (the registries' own `Acquire` and `LoadClip`, which take the entry, and `TextureRegistry::Prewarm` for a picture) for Ready entries, models then textures then clips, each kind in the order its entries were requested, and stops after `maxUploads` entries were actually taken; an entry an installer did not take (the registry already held the asset) stays Ready, is not offered again, and is still there for the consumer's own take. Which entries are Ready at a call follows the workers' speed, so what one call uploads differs between two runs (nothing of it is in a hash or a recording). A picture the DEVICE refuses (wider than its image limit) is taken and dropped by the prewarm and left to the consumer's own `Acquire`, which decodes the file again, says why and caches ITS fallback against the key, so a run with the cache on caches what a run with it off does (a normal map's flat normal, an ORM's neutral, an albedo's checker); the first installer passed the checker as the fallback for every picture and cached it there (review pass, finding 6). The app calls it with `kPrewarmUploadsPerFrame` (two) once a frame, after the frame's scene load and outside the tick. The per-upload `waitIdle` of the texture helpers is unchanged: the budget bounds how many a frame does and does not remove them, so a level of fifty pictures still pays fifty waits, spread over twenty-five frames before the swap. Counts are what the suites assert (`test_assetprefetch`, and `test_device` through lavapipe, where an upload is a CPU copy and no hitch can be shown); milliseconds per level load are what `tools/bench/spawn_bench.cpp` prints and nothing asserts.

**When an entry goes.** `AssetPrefetch::EndOfLoad` runs after every successful primary load (a Replace, a Switch, a New scene or a restored save slot, which is a Replace that publishes `isRestore` (8j); a refused load, a refused restore and an additive load do not count). An entry is released two loads after it was requested, used or not: the level just entered still wants what was requested for it (its installers run after the swap), and what the level before it left unclaimed (a picture both levels use, decoded again for nothing) goes now. A Pending entry is dropped the same way and its worker completes into an entry nobody holds. A scene that was prepared and is then loaded stamps its entries as wanted by that load (`AssetPrefetch::Keep`, called as its batch is spent), so a level prepared during one scene, a loading scene entered, and the level itself entered still has its decodes after the load that wanted them, and loses them at the next.

**Asking for a level before it is loaded: `Prepare` (step 5).** `SceneManager::Prepare(path)` parses the scene file with the real loader into a staging registry of its own, under a quiet `AssetDatabase::ScopedLoadContext`, collects its asset references (`AssetRefs::Collect`, bulk and derived, the walk the editor's reload and the save-time check already use) and asks the decode cache for each: a picture that the scene's render settings say is colour is requested as `srgb:`, a data picture (a normal map) as `data:`, a model by its path if it is a glTF, a clip by its path. It returns the loader's own sentence and prepares nothing when the file does not load, and leaves `LastLoadFailed` (the primary scene's) alone. A path is one batch however it is spelled (`a/../b.scene` and `b.scene`; the key is the path lexically normalised), and a batch that has LOST decodes (two loads went by and `EndOfLoad` released them, or the file changed) is asked for again by the next `Prepare` instead of answering "already prepared": what is left of it is found in the cache, what is gone is decoded again, and `Progress` reports them as `lost`, neither done nor pending, so `IsPrepared` is false for a batch the swap would find empty. It decodes everything the scene names, with no memory cap and no check against what the registries already hold (a picture the world has resident is decoded again, never taken and aged out two loads on), so a level of many large pictures holds `width x height x 4` bytes of each in the cache until it is taken or released; and the colour encoding of a picture is read from the staged FILE's rendering settings, which a primary load applies and an ADDITIVE load does not (the world's governs), so an additive file whose encoding differs from the world's is decoded under keys its consumers do not ask for and decoded again by them: efficiency only, the picture is the consumer's own. The decodes run on workers; **the game decides when**, which is why there is no `SceneLoadOptions` and no flag: preparing is a call, loading is a call, and nothing about the second changes with the first except how long it takes.

The contract has four lines and each is a test: (1) **Preparing changes nothing the simulation can see.** A recording made with the cache off, inline, on workers with sleeping decoders and with failing ones is the same file byte for byte (`test_simdriver`), because no decode is in a hash and none is a tick's input. (2) **`IsPrepared` and `Progress` are unavailable inside a tick** (`TickScope`, a thread-local depth that `SimulationDriver::Simulate` holds, so they answer "no" and log once that they were asked from inside a tick): a number that depends on the machine's speed is not a thing a tick may read. They are the main thread's, between frames, for a loading bar, **and for display only**: with the cache off (a replay, `--hidden`, a headless host) a prepared scene has nothing to wait for and both say "prepared" at once, so a recorded game that requested its load "when `IsPrepared`" would load on another tick in the replay than in the run and the replay would diverge there. A recorded game requests a load from simulation state (a tick count, a trigger), with or without a `Prepare`; the load itself waits for what is unfinished (3). (3) **A swap waits and never defers.** `ApplyPending` waits for the scene's own unfinished decodes (`AssetPrefetch::WaitFor`, which helps run queued jobs) before it loads, so the load a layer asked for is applied by the call that applies it, at the tick the request made it, whatever the decoders did (an environment's bake is the exception and is not waited for: it takes seconds, it is the picture's alone, and the renderer keeps the cubes it has until it is ready); a tick a game asked a load in lands on the same recorded `load` line. The additive pair does the same. (4) **A load of a different scene does not wait** for another scene's batch, the batch stays, and a worker that finishes after the swap completes into the cache and ages out like any entry. `Unprepare(path)` forgets a batch and releases the decodes only it asked for, `Stop` and a snapshot restore do not cancel one (they are not loads), and the manager's destructor forgets its batches.

With the cache off (a replay, `--hidden`, a headless host, a game that never turned it on) `Prepare` still parses the scene and returns its sentence, collects what it would have asked for and asks for nothing: a dry run of the load that tells a game whether the level is loadable. The staging parse repeats the scene's own load-time warnings once more (a clamped solver setting, say), by design: it is the real loader.

### 8l. A rig on the simulation tick (HP5)

A skeletal animator's clock is the frame's (8g), so nothing a tick does may look at a pose: a hit window, a muzzle or a footstep that decides something would differ between two runs at different frame rates. `"Simulated": true` on an Animator (`AnimatorComponent::simulated`, default off) moves THAT animator onto the tick (`core/SimAnimator.hpp`). Every other animator, and every picture and hash of a scene without one, is as before.

| | |
|---|---|
| Where it runs | `SimAnimationSystem::Tick`, inside the tick's `sprites` step after the tweens; a world hold calls `Hold`. The frame's `AnimationSystem::Advance` skips the animator |
| Rules | The frame path's: a clip change and its cross-fade (`AnimationSystem::BeginTransition`, shared), `startPhase`/`keepPhase`, `finished`, pause, `speed`, `loop`, a switched-off entity's clock standing still |
| The clock | A COUNT, not a sum: `anchor + ticks * tick * speed`, wrapped or clamped in double (`SimAnimatorComponent`, runtime only). Whatever writes the animator from outside (a script's `playClip`, the Inspector, a change of speed, loop or tick length) starts the count again from what it finds |
| The pose | `AnimationSystem::SamplePoseDet`: the frame path's key search, step and cubic spline, with a normalised lerp for a linear rotation key and for the cross-fade, so it needs `+ - * /` and `sqrt` only |
| Asked in a tick | `SimAnimationSystem::JointModelMatrices` and `JointWorld`: only the asked joints and their parents are sampled; joint overrides (HK2, presentation) and inverse kinematics (8o) are not applied; a clip with root motion is posed in place (8o) |
| Drawn | `EvaluatePoses` with the same sampler, `SimulationClock::alpha` of the way between the last two ticks; held, paused or scrubbed, where it is |
| Events | The keys its ticks crossed are collected on the tick and listed by the next frame in `AnimationEvents::skeletal`, as the frame path's are (presentation: no script is given them). They are crossed by the `time` the animator holds, not by the double it was rounded from, so that a count started again at that float neither drops a key nor tells it twice |
| Hashed | The clip names, clocks, fade, switches, tick count and anchor, and `AnimationLibrary::DigestOf`, a digest of the rig's content without its events (loaded on demand), so a replay against another file diverges |
| Saved | A Runtime checkpoint's optional `SimAnimators` list (tick count, anchor, the clip playing and the fade). A scene file carries only the authored `Animator` block, as before |
| Headless | `SimulationHost` publishes an `AnimationLibrary*` (the frame's animation system still never runs there) |

The frame path's sampler uses `glm::slerp`, and the two differ: at keys 90 degrees apart, a quarter of the way through, by about 0.9 degrees (`test_simanimation` states the tolerance, and a rig with keys 170 degrees apart is shown to be outside it). The tick is the deterministic one of the two; an animator is drawn with whichever sampler its clock uses, so its picture and its simulation agree.

### 8m. Hit zones that follow a skeleton (HP7)

A collider belongs to an entity and follows that entity's transform; a joint is not an entity. So a ray or a projectile against a character gets one hit on one capsule. A `HitboxSetComponent` (`core/HitboxSystem.hpp`) is a list of shapes (sphere, capsule, box), each bound to a joint of the tick's pose (8l) by name, with a group number, a damage multiplier and layer bits of its own. There are no entities and no solver bodies per zone: nothing bumps into a zone, nothing is in the broad phase, and a world without a set is touched by none of it.

| | |
|---|---|
| Where a zone is | `CurrentWorldMatrix(entity) * jointModel * (offset, rotation)`, the joint posed by `SimAnimationSystem::JointModelMatrices` (only the joints the zones name, and their parents). The scale rules are the colliders' (`ColliderGeometry`); a box's axes are made orthogonal in order |
| Not there | An entity switched off, without a mesh, rig or `simulated` animator; a joint the rig lacks; a size that is not positive and finite; a frame with a collapsed axis |
| The query | `RaycastHitboxes` and `RaycastHitboxesAll`, exact through `RayGeometry`, against the state at the moment of the call. **Order: distance, then `EntityIds::Before`, then the zone's index in its set.** Of the `QueryFilter`: `layerMask` (against the zone's layer), `ignore` (that entity and everything under it) and `hitFromInside` |
| The overlap | `OverlapSphereHitboxes` (now) and `Overlap` (any list of zones, a history snapshot too): every zone within `radius` of a centre, a touch counting, one entry a zone with the zone's nearest point, the distance to it (0 and `inside` for a centre in the zone) and the direction out of the zone (+Y inside), for an explosion. **Order: distance, then `EntityIds::Before`, then zone index**, so a game that hurts a character once takes its first. Of the `QueryFilter`: `layerMask` and `ignore` (with everything under it); a radius that is not above 0 finds nothing, +infinity reaches everything |
| Projectiles | `ProjectileComponent::hitHitboxes`. Zones are gathered once at the start of `ProjectileSystem::Update` and swept as a sphere of the projectile's radius. A character with a zone this projectile sees is met through its zones and its own collider is left out; a set that yields none (a frame-clocked animator, a layer mask) leaves the collider. The nearer of zone and collider wins, then `EntityIds::Before`. `ProjectileHit` says `hitbox` (`kNoHitbox` for a collider), `group` and `damage` |
| One tick behind | The sweep is in the tick's `physics` step and the pose moves in `sprites`, after it: a projectile meets the zones at the transforms this tick's solver left and the pose the tick before left. A query a script or a layer makes later in the tick sees the new pose |
| History | `HitboxSystem::History`: the zones as each of the last 64 ticks left them (`Record`, the last thing in the `commands` step's block, held ticks too), for a rewind (HP19, not built) to `Cast` against. Cleared by a scene load, a restore, an undo, a Stop or a tick number that goes back. It is not state: not hashed, not saved, and the engine reads it nowhere |
| Generated | `GenerateFromSkeleton`: a capsule on each bone, bound to the parent joint, radius a fifth of the bone's length, in the bind pose. A joint with no child (a head, a hand) gets none and is added by hand |
| Edited | The Inspector's Hitbox Set section; `--debug-draw hitboxes` and View > Debug Draw > Hit zones draw the shapes the query sees |
| Saved and hashed | The set is authored data: codec object `HitboxSet`, a `RuntimeState` storage row, no hash term of its own. What a zone decides (a projectile's flight, a game's health) is hashed where it lands |

Every query walks every zone: there is no broad phase, which is right for tens of characters and not for thousands. Also not built: joint overrides on a simulated pose (they are presentation), a surface id per zone (a hit reports the entity's).

A script casts against zones with `ctx->physics->raycastHitboxes` (one ray, the nearest zone) and `overlapHitboxes` (a sphere, nearest first), both 14.19. A range that is not finite is refused (the system underneath meets nothing with one).

### 8n. Animation graphs (HP13)

An animator plays one clip and cross-fades to the next when its name changes. A graph says more: which clip, or which mix of clips, from named parameters, and on which joints. It is opt-in per entity: an `AnimationGraphComponent` names a `.animgraph` file (scene key `"AnimationGraph": {"Asset": ..., "Parameters": {...}}`), and the entity's `AnimatorComponent` keeps deciding the clock (`simulated`), `speed` and `playing`. Its `clipName`, `time`, `loop` and blend settings are not used, and no `BeginTransition` is run. An entity without the component is animated, drawn and hashed as before.

**The file** (`core/AnimationGraph.hpp`; JSON, `"Version": 1`; a fault names its line, unknown and repeated keys are refused, and a reload that fails keeps the graph that loaded):

```json
{ "Version": 1,
  "Parameters": [ { "Name": "speed", "Type": "Float" }, { "Name": "jump", "Type": "Trigger" } ],
  "Layers": [
    { "Name": "Base", "Entry": "Move",
      "States": [
        { "Name": "Move", "Blend1D": { "Parameter": "speed", "Points": [ { "Clip": "Idle", "At": 0 }, { "Clip": "Run", "At": 4 } ] } },
        { "Name": "Jump", "Clip": "Jump", "Loop": false } ],
      "Transitions": [
        { "From": "*", "To": "Jump", "When": [ { "Param": "jump" } ], "Duration": 0.1 },
        { "From": "Jump", "To": "Move", "ExitTime": 0.9, "Duration": 0.2 } ] },
    { "Name": "Wave", "Mask": [ { "Joint": "Arm.R" } ], "WeightParameter": "wave",
      "States": [ { "Name": "Waving", "Clip": "Wave" } ] } ] }
```

| | |
|---|---|
| Parameters | `Float`, `Int`, `Bool`, `Trigger`. A scene (a Bool as `true`, `false`, 1 or 0), a script, the Inspector or C++ (`AnimationGraphSystem::SetParameter`) sets them; a trigger stays until a taken transition has read it, and every layer looks before it is cleared |
| A state | `Clip`, `Blend1D`, `Blend2D` (`X`, `Y`, points `"At": [x, y]`) or nothing; `Speed`, `SpeedParameter`, `Loop` |
| A transition | `From` a state or `*`, `To`, `When` (all must hold: `>`, `<`, `>=`, `<=`, `==`, `!=`; a trigger or a bool by name), `Duration` of the cross-fade, `ExitTime` (a phase in (0, 1], once a lap for a looping state; one the state went past while it was still fading in is taken when the fade ends), `StartPhase`. The first ready one in the file is taken; a cross-fade is not interrupted |
| A layer | The first is the whole body. Later ones have a `Mask` of joints (each covers its subtree, with a weight), `Weight`, `WeightParameter` (clamped to 0..1) and `Mode`: `Override`, or `Additive` (the change from the first frame of each clip, added). A joint a layer weighs 0 is not written, so **an unmasked joint is the base layer's bit for bit** |
| Blend weights | 1D: piecewise linear between the points. 2D: Cartesian gradient bands, exactly one-hot on a point. Only `+ - * /`. Rotations are mixed on the side of the heaviest sample, so a sample whose weight goes to nothing takes nothing with it |
| Time | One normalised phase for all the clips of a blend, advanced by `dt * speed / (the weighted length of the clips)`, in double, so a walk and a run stay in step |
| Events | A state entered (`AnimationEvent::GraphState`), and the keys and end of each layer's heaviest clip, listed in `AnimationEvents::skeletal` as a plain animator's are |
| On the frame clock | Stepped by `AnimationSystem::Advance`, posed by `EvaluatePoses`. Presentation: not hashed, not in a checkpoint |
| On the tick (`simulated`) | Stepped inside `SimAnimationSystem::Tick` (the `sprites` step; no new step), drawn between the last two ticks, posed for `JointModelMatrices` and HP7's zones. The hash folds the graph's content digest, the parameters and each layer's state; a Runtime checkpoint carries an optional `AnimationGraphs` list. No `SimAnimatorComponent` is kept for it |
| Sampled | The tick's normalised lerp on both clocks (8l), so a frame graph and a tick graph draw the same pose from the same phase |
| Missing things | An unreadable graph leaves the bind pose and one log line; a clip the rig lacks gives nothing to its blend and is logged once and listed in the Inspector |
| Scripts | Script ABI 14.18, `ctx->animGraph`: `setParameter`, `setTrigger` (either clock), `getParameter`, `isInState` (simulated animators only, since a frame graph's state follows the frame rate) |
| Edited | In a text editor; the file is a watched asset (`AssetReload`), and a layer whose current state was renamed or removed starts again from its entry. The Inspector lists parameters, layers, states and transitions and shows each layer's state now; there is no node editor |

The sample is `tests/smoke/animgraph.scene` with `animgraph.animgraph`: two bending bars, one on the tick, each going round two states with a masked layer over the upper bone. The sample plugin's `GraphCharacterScript` drives a graph from input (`speed` from the move stick, the trigger `jump`; `tests/smoke/graph_character.animgraph`), reading both back on a simulated animator. A `.animgraph` is an asset as a material is: an import gives it an identity, the scene carries it beside the path (`"AssetGuid"`), a rename is followed, and the content browser drags it onto the Graph box.

Not built: interrupting a cross-fade, sub-state machines, per-transition curves and layers that keep each other's phase. (Root motion, from a clip or from a graph, and inverse kinematics are 8o; ragdolls, with a blend from the animation and partial ones, are 8x.)

### 8o. Root motion and inverse kinematics (HP6)

Two opt-in things, on two sides of the tick.

**Root motion** (`core/RootMotion.hpp`, `RootMotionComponent`, scene key `"RootMotion"`) is SIMULATION. A clip that walks carries the walking in its root joint; on a character the simulation moves, that would slide the mesh off its body and snap it back at each loop. Root motion takes that movement out of the pose (the clip plays in place) and gives it to the body on the tick.

| | |
|---|---|
| Needs | A `simulated` animator (8l) posed by its clip, or by a graph with `FromGraph` on the component, a rig and a root joint. Anything else is one log line and nothing: the body is the game's, not moved and not dropped by the built-in gravity. A driven animator that is paused, or whose clip is missing, moves nothing and its character still falls |
| Where it runs | `RootMotionSystem::Tick`, inside the tick's `sprites` step after `SimAnimationSystem::Tick` (so after the physics step, a platform having moved first); a world hold calls `Hold`. Bodies move in the order of their stable ids |
| What is moved | `Body`, else the hierarchy parent, else the entity. A character (`CharacterControllerComponent`) is moved by `CharacterController::Move` with a built-in gravity (`UseGravity`, `verticalSpeed`, which a game may write to jump); a kinematic rigid body by `MoveKinematic` (a parented one by its parent's own matrix, so that neither a frame without a transform pass nor the parent's motion is added to the child's); a dynamic one is not moved (one line); anything else has its transform written |
| Yields to | A body that more than one system could place is placed by the first of: **a path follower, a NavAgent, root motion**. A body with a `PathFollowerComponent` that has a path (7v: its route or its spline, a finished or a still one too) or with a `NavAgentComponent` (12d: with an order or not, whether or not the game calls the system, and one the system skips too, so a parented unit is moved by neither) is neither moved nor turned by root motion, and a character does not fall by it (`verticalSpeed` is held at 0). The clip is still posed in place and `motion` and `turned` still say what it did, so a game can drive the follower's or the agent's speed from them. A velocity root motion gave a kinematic body is taken back when an agent takes it (a follower writes its own). A follower with no path holds nothing |
| Which motion | The root's translation on the ground plane and, with `Turn`, its yaw; `Vertical` adds its height (which on a character ADDS to gravity). The joint is `Joint`, or the first joint with no parent. The heading is held while the root is tipped more than 60 degrees from where the clip started (a roll is no turn). The turn is about the world's up: a body whose rotation has a pitch (physics writes a yaw past a right angle as a pitch and roll of pi) is composed as matrices, not added to its yaw |
| From a graph | With `fromGraph`, every clip the graph's step advanced gives its motion over its own stretch (the shared phase times its own length, laps counted), mixed as the pose is for the root joint: a blend space's samples by their weights (so it moves at the speed of its stride: the weighted metres over the weighted seconds), the two states of a cross-fade by its share at the end of the step, a later `Override` layer by its weight and its mask on the root joint (a mask that leaves the root out leaves the walking to the base layer), an `Additive` layer not at all. Each sampled clip is posed in place before it is mixed, on the tick and in the picture |
| Loops | The motion of a stretch of the unwrapped clock is `M(t0)^-1 * M(d)^laps * M(t1)`, so a wrap, a clip played backwards and a clock that covered several laps in one tick are one formula. A cross-fade mixes the two clips' motions by the weight the pose is mixed by |
| Arithmetic | The tick's (`DetMath` and `+ - * /`, `sqrt`): the same bits on every machine |
| Velocity | A kinematic body carries what stands on it by its `velocity`, so when a tick moves the body no further (a clip that played once ended, the animator paused or changed to a clip with no root motion, `apply` off, the entity switched off) root motion takes back the velocity it gave, unless somebody has written another since |
| Hashed | The component's switches (`fromGraph` only when on), `verticalSpeed` and the velocity still to take back (when there is one); the body moves in the hash it always had. A Runtime checkpoint carries `verticalSpeed` and that velocity |
| Answers | `motion` (the world displacement asked) and `turned` (radians) of the last tick; `Apply: false` answers them and moves nothing, for a game that moves the body itself |

**Inverse kinematics** (`core/InverseKinematics.hpp`; `IKComponent`, scene key `"IK"`, and `FootIKComponent`, `"FootIK"`) is PICTURE. It runs in `AnimationSystem`'s pose evaluation after the joint overrides, from where the entity, its targets and the ground are drawn; the tick's joints, a headless host and the state hash never see it, and `test_ik` holds that a run with it has the hash of a run without it.

| | |
|---|---|
| Scaled to nothing | A rig, a joint above a limb or a model with an axis scaled to zero has no frame to work in: the solvers answer false and write nothing, and root motion moves nothing |
| `IK` | Up to 8 chains in order: `Two Bone` (the end joint reaches an entity or a world point, the bend towards `Pole` or kept), `Look At` (one joint's `Axis` turns to the point, at most `MaxAngle`), `Aim` (a joint turns so that the line to `Tip` points at it). Each has a weight |
| `FootIK` | Feet first, then the chains. A ray goes down from each foot's place over the clip's floor (`Ground`), up to `MaxStep` above and `MaxDrop` below; the first surface under 60 degrees from level that is not part of the character gives the foot's height; the hips go down by the lowest; each leg is solved and keeps the foot's orientation. A leg within about ten degrees of straight that does not bend forwards bends forwards (+Z), so a knee a hair past straight does not fold back; `Pole` says otherwise. The world ground plane is not a collider, so a ray does not meet it |
| Sockets | Follow the drawn pose. A target, and an entity with chains, that rides a socket is read where the picture has it (between frames the world matrices are the transform pass's): a socket on the character being solved from the pose as it is being solved, one on another from its last drawn pose |

There is no script ABI for either, no smoothing over time, no alignment of a foot to the slope, and no chain longer than two bones. The sample is `tests/smoke/rootmotion_ik.scene`: a bar moved by its root and looking at a cube, beside a plain one.

### 8p. The weapon effects kit (HP9)

What a shot looks and sounds like, all of it presentation: nothing here is in a state hash, a checkpoint or a recording, and a game that uses none of it draws what it drew. Sample prefabs, pictures, clips, a surface table (`assets/materials/weapons.surfaces`) and `assets/scenes/WeaponEffects.scene` show it; `tools/make_weapon_assets.py` makes the pictures and clips.

| | |
|---|---|
| The beam | `BeamComponent` (`core/Beam.hpp`): a quad from `start` to `end` turned about its own axis toward the eye, on the particle pass (sorted with the particles; its own model matrix). With `trail` above 0 on a projectile it is a tracer behind it |
| The effects world | `EffectsWorld` (`core/EffectsWorld.hpp`): a second registry in the simulation registry's context. Prefabs played there draw emitters, beams and lights only; they age by the world delta, end by their `Lifetime`, number at most 256 (the oldest is dropped) and are emptied when the scene is replaced. A tracer of a hitscan shot and following an entity or a joint are here |
| Casings | `EffectsWorld::Casing(prefab, position, rotation, CasingMotion)` moves a played effect: gravity, a tumble (spin added to its Euler rotation), a flat floor it bounces off and comes to rest on lying flat; at most 64 (past that, or in a world already holding 256 effects, the oldest casing is dropped; a full world with no casing takes none, so a new casing never costs a hit or a flash its place, while a new hit or flash in a full world still drops the oldest of any kind), ending by the prefab's `Lifetime`. `WeaponEffects::Eject` places one at a port in the shot's frame (right, up, forward) with a velocity of the same frame, varied from the presentation stream, over a floor found once by a ray straight down (not the shooter, not a trigger; the world ground plane counts). A casing is drawn as its prefab's beams: a short one along x |
| Lights | `LightPulseComponent` fades an effect's light; effect lights fill only the slots the scene leaves and cast no shadow. An impact's root stands on the struck surface, where a point light lights none of it: give an impact prefab's light a child lifted along +Y, as `impact_metal.prefab` does |
| The glue | `WeaponEffects` (`core/WeaponEffects.hpp`): `Muzzle` and `Impact` (the surface table's `impactEffect`, `impactCue` and `decal` (8q), 7u). A `WeaponFeedbackComponent` on a projectile has the tick call them: a flash on the tick the mover first moves it, an impact per non-trigger hit, inside the `physics` step |
| Its table | A `surfaceTable` is a row of `AssetRefs` (kind `SurfaceTable`): a rename follows it, and the watcher of a watched run sees its file change, after which the next hit reads it again (`EffectsWorld::ReloadTable`). The game's default table is no component's field and is not watched |
| Not built | Trails and ribbons, debris spawns, a casing mesh (a casing is a beam), casings that collide with walls (only the floor under the port), a sound when one lands, soft particles, a script verb, effects in a save or replay |

### 8q. Decals (HP4)

A bullet hole or a scorch mark is a flat quad laid on the surface it hit, not a projection. `core/Decals.hpp` keeps what code spawns in numbers as records in a pool in the registry's context: no entity, no component, nothing a state hash, save, checkpoint or recording reads, and nothing in a game that spawns none. What a level or a game places (a poster, a target marker, a blob shadow) is an entity with a `DecalComponent`, drawn the same way.

| | |
|---|---|
| Spawning | `DecalPool::For(registry).Spawn(registry, DecalSpawn)`: a point, the surface's normal, a side and a roll, a `.material`, a colour, how it blends, and the entity it lies on. `Decals::SpawnForSurface` takes them from a surface table entry (`decal`, `decalSize`, `decalTicks`) with a roll from the presentation stream; `SpawnForHit` does the same for a hitscan `RayHit`; `WeaponEffects::Impact` calls it for the weapon kit |
| Bounds | At most `DecalSettings::capacity` (256), the oldest dropped. A life of `lifetimeTicks` in world ticks (`SimulationClock::tick` less what a hit stop held), fading over the last `fadeTicks`. A replaced scene empties the pool; a destroyed surface takes its decals with it (an additive unload destroys the `Decals::Place` entities on the surfaces it takes), a switched-off one hides them |
| As an entity | `DecalComponent`: a `.material`, a colour, a size (times the entity's scale), a lifetime and fade in ticks, a blend. The quad is in the entity's XY plane, +Z out of the surface, and rides its parent; a destroyed parent hides it. It stays on the outside of a surface on a mirrored parent (a negative scale), before or after it is placed (`mirrored`). Authored in a level or added in the inspector, or made on the tick by `Decals::Place(registry, DecalSpawn, capacity)`, which past `capacity` (256) reuses the one that is over, else the oldest of what it made, never an authored one. Saved as the `Decal` key; the state hash counts the entity and folds what a placed one keeps (serial, birth tick, lifetime). A life with no birth tick of its own counts from when it can first be drawn (switched on and not hidden by the fog, its surface there, its material read); nothing destroys an entity that is over. A load starts the clock again, so a decal a Switch keeps carries its age (`born` below -1) and a `born` past the loaded clock is read as that tick (a checkpoint restore keeps `born` and puts the clock back) |
| Distance | `DecalSettings::maxDistance` (0: off) leaves out decals of both kinds farther than that from the camera |
| Riding | A decal is stored in the space of the entity it lies on, from its current local transforms, and drawn with that entity's resolved (interpolated) world matrix. An entity with a skin, hit zones or an animated child takes none: a flat quad cannot follow a skin |
| Drawing | `RenderSystem::AppendDecalDraws`: a blended quad with the depth bias of `groundBias` (HK10), in sort layer -1, first in its layer and among themselves in spawn order, culled by the frustum, lit (or not) as its spawn says, reading the reflection probe of what it lies on. A view (HP2, HP3) draws it when its `renderLayerMask` shares a bit with the render layers of what it lies on (bit 0 for one on nothing drawn). `[Counts]` has a `Decals` row when a frame drew one, counted a view at a time |
| Scripts | `ctx->decals` (14.19): `place` (QUEUED, `Decals::Place`, a mark as an entity; applied before the tick's destroys, so a surface that goes at the same boundary takes it) and `setMaxDistance` (presentation; Stop puts back what Play found) |
| Not built | Projected decals (they need the scene's depth and a shader), a per-surface cap, a gizmo of its own (the transform gizmo places a decal entity), decals on skins, a skip on a headless host (a headless run makes decals and effects as a windowed one does; none is hashed) |

### 8r. The strategy camera and the terrain pick (HS19)

An RTS camera a game drives itself, once a frame, and a question it asks the ground. Both are presentation: no component, no scene data, nothing saved, hashed or replayed, and nothing in a game that calls neither. A command the game sends carries the picked point, never the camera (HS10).

| | |
|---|---|
| Arithmetic | `core/StrategyCamera.hpp`: a `StrategyCameraState` (focus, yaw, pitch, distance, trauma), settings, and `Update` with one frame's `StrategyCameraInput`. Pan by keys and the screen edge, zoom a fraction per notch with a half-life, turn and tilt inside limits, drag the ground, hold the focus in a ground rectangle, follow the ground, shake. It reuses `CameraRig3D` (basis, edge pan, ground axes, bounds) and `CameraFollow` (smoothing, trauma, shake noise) |
| Driver | `StrategyCameraSystem::Drive` (`core/StrategyCameraSystem.hpp`), from a layer's `OnUpdate` (after the fly camera and every tick, so it is the last writer). Takes the camera over without moving the picture, reads `Input` and `ViewportInfo`, writes the `CameraComponent` only. It refuses a camera a follow or rig system, or interpolation, owns |
| Pick | `TerrainPick` (`core/TerrainPick.hpp`): `Raycast`, `GroundPoint` (with a plane fallback) and `HeightUnder` over the heightfields only, filtered by a `QueryFilter`. It marches with `Heightfield::RaycastExact`, a march of its own wholly in doubles; `Heightfield::Raycast` (the queries') keeps its answers and can miss a cell for a ray that reaches a terrain at its far edge or runs a float rounding short of a grid line. It reads `HeightfieldCache::Read`, so call it between ticks |
| Not built | A scene-authored camera component, its inspector or a script verb; zoom to fit a selection; look-ahead; a minimap (HS21) |

### 8s. Selecting units: the set, the picks, gestures, pictures and highlight (HS11, HS20)

Mechanism for a game that selects units; the gestures' meaning, the hotkeys and the look are the game's. All of it is presentation: local to one player, not a component, not saved, not hashed, never read by the simulation. What goes into the simulation is a command naming stable ids (HS10).

| | |
|---|---|
| Set and groups | `SelectionSet` and ten `ControlGroups` (`core/SelectionSet.hpp`): sorted `EntityIds`, read and never minted (assigning one changes the state hash). `Prune` drops the destroyed and switched off (kept when told) and what the game's rule refuses. Each id is stamped with the scene (`SceneGeneration`) it was taken in, so a set whose scene was replaced empties and an additive load keeps it; an id given by id after a load stays, and `ControlGroups::Recall` (which takes the registry) refuses a group that holds nothing of the scene there is |
| Picks | `SelectionPick` (`core/SelectionPick.hpp`) over an HS1 `SpatialIndex` of the units the game lets be selected: `ClickPick` (nearest sphere along a ray, a minimum radius and a farthest distance), `BoxPick` (centres that project into a screen rectangle), `SameTypeOnScreen`. It walks `SpatialGrid::Entries` and skips the dead and switched off. `Raycast::PickEntity`, which walks every drawable, stays the editor's |
| Gestures (optional) | `PointerGestures` (`core/PointerGestures.hpp`): tap and double tap, hold, drag (flagged when held first), two-finger drag, over `Input::Contact`; thresholds in `GestureSettings`. `UpdateFromInput` refuses a contact outside the view or over a panel and cancels on lost focus, a locked or a held pointer. Frame level: from a layer's `OnUpdate`, never a tick. S12's action mapping has no gestures |
| Pictures | `SelectionDraw` (`core/SelectionDraw.hpp`): rings and order lines as `WorldShapes`, a marquee as overlay lines in the world or as four `UIShapeComponent` lines on the game's own entities, mirrored for a right-to-left HUD. Those entities (and a minimap's, 8u) are made with the scene or in `OnAttach`, on every peer and replay: every entity is in the state hash, its HUD fields are not |
| Highlight (HS20) | `Highlights::Apply` (`core/Highlight.hpp`) states the whole set of highlighted units as groups (a later group wins, so a hover given after the selection shows on a selected unit and the selection returns when it leaves; children included unless the style says not; the dead and switched off skipped), with a steady or pulsing tint and glow each. It writes `HighlightComponent`, which is runtime only: no scene, prefab, undo, Play snapshot or save slot holds it (a runtime checkpoint skips it as a presentation storage), the state hash does not read it, and a Stop or a load takes it with the entity. `RenderSystem::BuildRecord` lays it over the finished record, so an authored material, `SurfaceOverridesComponent` or 2D sprite is never written and comes back as it is: a lit draw's albedo times the tint and the glow added to what it emits; an unlit one and a sprite have the glow in their colour (the texture multiplies it). The shader clamps a 2D sprite's own colour to 1, so on a sprite a highlight only darkens or raises to white: it does not bloom and a white texel is not brightened, so a game marks sprites with a tint below 1 in some channel (only a 2D light's add takes the tint past that, clamped per light). A lit material with an emissive map has the glow in its emission, which shader batch W6-1 (HK12) multiplies by the map, so from then on the glow shows where the map is bright only: mark such a unit with a tint. Alpha, material factors and flags are untouched, so cut-outs and shadows are as before and no shadow map is re-recorded. A surface shader's draw, a decal and a particle keep their own colours, and on a device that draws with the compact scene set a lit surface shows the tint and not the glow |
| Health bar (HS20) | `SelectionDraw::HealthBar`: a track and a fill as `ScreenOverlay` quads centred where a world point is seen, with the HUD's projection, scale and visibility. Immediate (a game calls it each frame from a layer's `OnUpdate`), no entity, nothing to draw on in a headless run |
| Not built | An outline or an x-ray silhouette (HS20 stage 2: they need a pipeline variant and new shaders), a minimap's clicks (8u), the commands (HS10), a script verb (no ABI block), pinch and three-finger gestures |

### 8t. Visibility and fog of war (HS12)

Who sees what, computed in the simulation so that hidden enemies can be gated and replayed; what a player is shown of it is a separate, unhashed step. A game opts in; nothing in the engine calls any of it, and the tick's twenty steps are unchanged (the game calls `Update` once a tick from its own layer).

| | |
|---|---|
| Grid | `VisionGrid` (`core/VisionGrid.hpp`, pure): a ground height and a solid height per cell (whole millimetres), and per team a counter of the watchers that see each cell and an explored bit. The disc is `dx*dx + dy*dy <= r*r + r`, at most 64 cells. Line of sight is exact whole-number geometry: the ground is sampled along the major axis (a slope never hides itself), solid cells over the supercover walk (a corner touches all four, as `NavGrid::LineOfSight`), and the watcher's own footprint counts as ground to it |
| Store | `VisionSystem` (`core/VisionSystem.hpp`): `Configure` makes it in the registry's context on a `NavBounds` grid; `Update` reads the `VisionComponent`s and `VisionBlockerComponent`s in stable-id order, adds and takes back only the masks that changed, and a moved watcher looks again when `(key + updates) % period == 0` (a new one, or another team, range or eye, at once; a removed, switched off or destroyed one gives back at once). `StampTerrain` reads heightfield terrain into the ground (XZ only), `SetWall` adds a tile map's walls |
| Queries | `IsVisible`, `IsExplored`, `Sees` (as of the last update), `CanSee` (computed now, for AI and a shooter's perception) and `Events` (who entered or left each team's sight) |
| State | A world term "vision" in `StateHash`, only while the store exists; `RuntimeState` carries the whole store in a `SnapshotMode::Runtime` save; a replacing scene load removes it (an additive one keeps it). A Gameplay-mode save does not carry explored memory |
| Presentation | `core/VisionPresentation.hpp`: `FogHider` (units and their children hidden by writing `RenderableComponent::isVisible`; `FogHides` tells decals and `SelectionPick` to leave them out too; a child is found by its hierarchy parents, and a ragdoll's bone body, which has none, counts as its unit's, so a hit or a mark on a limb of a hidden unit is hidden with it; an effect given an owner, 8h, is hidden with its owner), `FogHider::extras` (`core/FogExtras.hpp`, all off by default) for what a hidden unit takes with it: its particle emitters, its beams, its lights (point, spot and 2D) and its world HUD (world-space shapes and texts, the selection ring, a `HealthBar` drawn for the unit), and the same of the effects that follow it (`EffectsWorld::Follow`) or belong to it (`SetOwner`; a projectile's muzzle flash is its shooter's and an impact what it struck's), an effect left by a unit that died unseen staying unseen (the fog is asked when the owner or target is given, as well as at each `Advance`, so a unit that dies in the tick that made its effect counts), `ComposeFog` (an RGBA8 picture, for `UIImageStore` or a texture) and `BuildFogOverlayMesh` (a mesh that follows the ground, for `MeshRegistry::Replace`). Never hashed |
| Not built | The scene shader sampling the fog by world position (stage 2: shader work), last-seen ghosts, vision cones, turned footprints, a script ABI block, terrain on an XY grid, hiding what belongs to no unit by where it is (an impact on bare ground, a tracer), and sound |

### 8u. The minimap (HS13)

A picture of the map built on the CPU from simulation data, not a second render of the scene, and a click on it turned into a world point. Presentation only: a game calls it from its own frame a few times a second; nothing is a component, saved or hashed, and nothing in the engine calls it.

| | |
|---|---|
| Picture | `core/Minimap.hpp` (pure): `MinimapMapping` puts a world rectangle (`MinimapArea`: the `NavBounds` corner, XZ or XY) on a picture at one scale, letterboxed, north up. `MinimapBuilder::Compose` draws the ground colour, layers (RGBA8 pictures over their own areas, sampled at each pixel's middle), unit dots and closed outlines clipped to the map; straight alpha, whole numbers |
| Terrain | `ColourHeights` (height bands, slope shading lit from the top left) and `MinimapScene::BakeTerrain` (once at load, XZ). Which terrain is ground, and its height under a point, is `core/TerrainGround.hpp`, which the vision grid reads too |
| From the world | `core/MinimapScene.hpp`: `UnitDots` from a `SpatialIndex` (a team's unseen vision units left out, as `FogHider` hides them), `FogLayer` (8t's `ComposeFog`), `CameraOnGround`/`CameraOnTerrain` (the view's four corners; a sky corner is put a given distance along its ray) |
| On the screen | The game uploads with `UIImageStore` (`Create` once, `Update` after; since HK13 it does not wait on the queue) and puts the handle in a `UIImageComponent` of an entity made with the scene or in `OnAttach` (8s). `ImageRect` is where `UISystem` draws it (not one in a stack or under a clipping panel), `PickPoint` turns a pointer there into a world point with the terrain's height, for `StrategyCamera::Focus` or an order the game quantises |
| Not built | A render-to-texture minimap, turning with the camera, pings and waypoints, icons other than discs, an engine refresh clock, a component or script ABI block, orders (HS10's) |

### 8v. A custom mouse cursor (HS21)

Command cursors (move, attack, build, blocked) or any picture as the pointer, over the game view. Presentation only: nothing is a component, saved, hashed or read by the simulation, and a game that asks for none is asked nothing.

| | |
|---|---|
| What a game calls | `WindowControl::DefineCursor(name, image)`, `UseCursor(name)` ("" is the system's arrow), `SetCursorImage(rgba, width, height, hotX, hotY)`, `SetSoftwareCursor`, `Cursors()` and `CursorPathInForce()`: plain members, no new virtual. The table is `core/MouseCursors.hpp` (at most 64 names and one unnamed image, sides 1..128, hotspot inside; an identical redefinition is no change). `DefineCommandCursors` adds placeholder art for the four commands where a game has none |
| Size | The screen's content scale, at least 1, rounded to quarters, capped so no side passes 256. A hardware cursor is made at content scale over framebuffer scale (macOS sizes cursors in points), a drawn one at the content scale and placed in screen units; whole factors are exact, others premultiplied bilinear |
| Which path | `core/CursorDriver.hpp` (`PlanCursor`, pure): off with no cursor, the host holding the pointer (the editor between plays), no focus, a pointer elsewhere, or a mode that shows none (Hidden, Locked); else the hardware cursor, and drawn where there is none, where the platform refused it, or where the game asked. A drawn one hides the system's (a Confined one cannot be hidden: a blank image) |
| The platform | `src/platform/PointerCursor.hpp`: GLFW's cursor-from-image on the desktop. Android and iOS have none and draw at the last touch. A drawn cursor is ImGui's foreground draw list, over everything, and is in `--screenshot-ui`; a hardware one is in no picture |
| ImGui | While the game's cursor is in place, `ApplyCursorShapeOwnership` sets `ImGuiConfigFlags_NoMouseCursorChange`, or the backend would write its arrow or caret over it (S9's flag, 6b) |
| Held by | `test_mousecursors` (table, scaling, plan, driver against a fake platform, `WindowControl`'s members); `tools/verify-cursor-host.sh`, which reads what the X server shows and what the picture holds under Xvfb |
| Not built | Animated cursors, cursor sets per resolution, the script ABI, an inspector or scene field, per-monitor art, the window icon, a second window |

### 8w. A crowd's animation budget (HS14)

A game that fields hundreds of skinned units puts an `AnimationBudget` (`core/AnimationBudget.hpp`) in the registry's context. Without it, or with a default one, `AnimationSystem::EvaluatePoses` and `GatherPalettes` behave exactly as before. It is presentation: nothing of it is saved, hashed, or read by a tick, and **gameplay never reads `AnimatorComponent::time` or the drawn pose** (hit zones and `SimAnimationSystem::JointWorld` pose from the tick's clock, 8l).

| | |
|---|---|
| Clips | Every frame's passes find a clip by the slot kept on the skin (`ResolveClip`): a name is searched once per rig and generation. Always on; the answer is `FindClip`'s |
| Sharing | `sharePoses`: units whose pose is the same function of (rig, clip, sample time) are sampled once; the others copy the matrices, and `GatherPalettes` gives the group one `paletteBase`, checked byte for byte so a unit written over after the pass keeps its own slot. A group that does not fit the palette drops each member (`skinnedDropped`), and counts once when the camera chooses whom to serve (HK1). Never shared: a blending, ticked, graph, overridden or IK unit |
| Phases | `phaseBuckets`: a playing shareable unit is SAMPLED at the start of its phase's bucket (`BucketedTime`); `spreadPhases` adds whole buckets to a looping one by its stable id, and the unit keeps that offset in every state it is drawn in (cross-fading, paused, turned by an override, solved by IK), or it would pop to another point of its loop on the way in and out (a cross-fade's old clip keeps the offset it was last drawn with, so a walk into a clip played once does not pop either); a tick's or a graph's unit is not moved. The clock is untouched, so events, sounds and cross-fades are on time, and a spread unit's footstep is out of step with its legs |
| Level of detail | A unit's interval is the slower of `offscreenInterval` (last frame's camera did not see its posed bounds, or it is invisible) and that of the farthest `tiers` distance it is beyond; 0 holds. A held unit keeps its matrices and posed bounds. It is posed anyway when never posed, on a change of rig or clip, while cross-fading, and once when a clip played once ends; a graph's unit likewise on a change of graph or of a layer's state, while a layer cross-fades and once when a state played once ends (a blend parameter alone waits its turn). The renderer publishes `AnimationView` while such a budget is there, with every view the frame draws (the main camera, overlay cameras, and the cameras of render textures something shows, due that frame or not): a unit another of them sees, on a layer it draws, is posed as often as that view would pose it. A run with no renderer poses everyone |
| Parallel | `parallel`: plain clip units are sampled and composed by `JobSystem::Dispatch`, one writer each, from pointers resolved on the calling thread; the followers copy after. Byte for byte the serial result. Off while any entity has IK or foot IK (a solver reads other units' drawn joints through a socket) and without a job system |
| Held by | `test_animbudget` (each answer against the unbudgeted pose of the same unit), `tools/verify-anim-budget.sh` (the picture through the real app: shared, threaded and held draw the unbudgeted frame, quantised does not) |
| Not built | Vertex-animation textures (they need a shader), sharing between graph units or across rigs, a shadow-aware view test (a unit whose shadow alone is in view may hold), gating of `SocketSystem` work |

### 8x. Ragdolls (HP8)

A skinned character whose joints are moved by bodies (`core/RagdollSystem.hpp`, `core/Ragdoll.hpp`). A game calls `RagdollSystem::Activate` from a layer, or a script asks through `ctx->ragdoll` (14.19: `activate` and `deactivate`, queued and made in the `commands` step after the spawns, never for a character destroyed at that boundary; `isRagdoll` and `isPartial`); there is no component that does it by itself.

**The definition** says which joints get a body, its shape (a capsule or a box), mass and limits. Empty `definitionPath`: `Ragdoll::Generate` makes it from the rig's rest pose (a body for each joint with a child far enough, a capsule along one child or a box round several; a motion root gets none; `+ - * /` and `sqrt` alone, so one rig is one definition everywhere). Else a JSON file of the same fields (the header says the format); the inspector writes the generated one beside the model to be tuned. `RagdollLibrary` reads each once, keeps the last that loaded, and is told of an edit by the asset watcher.

**The bodies are simulation bodies.** A transform, a rigid body (`integrateAfterSolve`, so the joints stay close), a collider, a cone-twist joint to the parent's body and `RagdollBoneComponent`. They are hashed, replayed and checkpointed like any others, do not collide with each other (`selfCollide` turns that on) or with the character, and stop the character's animator. Activation gives them the velocity and impulse asked for (else the character's rigid body's). The character's own collider, controller and movers (a NavAgent, a path follower) are not touched: a game that must not have a dead man stand in the way, or walk its corpse along, removes them. A frozen pose is in the character's space and moves with it.

**The pose it starts in** is, in order, the model matrices the caller passes, else the simulated animator's (8l, 8n), else the rest pose. The frame clock's animator is never read: it is not a function of the tick.

**The pose follows the bodies.** `RagdollSystem::ModelPose` puts each bone's joint where its body carries it and every other joint where it hung from its parent at the spawn. The frame's pose pass draws a ragdoll from it (with or without an animator) and widens the render bounds; the tick's joint readers (`SimAnimationSystem::JointModelMatrices`, hence hit zones and `JointWorld`) answer from it too.

**Coming to rest.** A heap of jointed bodies creeps at speeds the physics' own sleeping does not pass over, so the system puts one to sleep that has not moved `restDistance` (0.05 m) in a second, and wakes it again when anything wakes one of its bodies. One asleep for `freezeAfter` (2 s) is **frozen**: the pose is kept and the bodies destroyed. `RagdollSettings::maxBodies` (96) caps the live bodies; a new ragdoll that would pass it freezes the oldest first, and one with more bones than the cap is refused. A character that is switched off (3d) has its ragdoll frozen at the next tick. `Deactivate` removes the bodies and gives back an animator the ragdoll stopped.

**A partial ragdoll** (`RagdollActivation::from`, a joint): bodies only for the bones at and below that joint, a limb or the upper body, for a hit reaction. The bones they hang from are made **anchors**, kinematic bodies with no collider, which `RagdollSystem::Drive` puts where the animation has those joints, once a tick before the solver (with the character's transform, so a walking character takes its limp arm along; a teleport flings it, so let it go around one). The rest of the skeleton is the animation, to the bit; a simulated joint keeps the animation's place under its parent and takes its body's turn, so a limb never comes off, and what hangs below it (a hand with no body) follows. The animator plays on and root motion applies. Its limbs pass through more than a whole one's: the colliders the character hangs in (`RagdollSystem::OwnColliders`: its own entity's, those of its parents up to the first with a rigid body or a character controller, and the body `RootMotionComponent::body` names), so a capsule on a parent neither holds a limb up nor is blocked by it; what that body is carried on, a lift or a ship, is the world to them. A whole ragdoll passes its own entity's collider alone, so a game whose capsule is on a parent switches it off as for any dead man. The tick reads only a **simulated** animator, so a character with a frame-clock one cannot have a partial ragdoll; one with no animator keeps the spawn pose outside the limb. A partial one is never put to sleep or frozen: `Deactivate` ends it, the cap (oldest first) and a switched-off character let it go, and an activation with no `from` replaces it, spawning in the pose it showed (the killing shot after the flinch). A projectile's zone hit pushes one of its bones only where the bone's collider reaches the point; elsewhere it pushes the character as without a ragdoll.

**A blend** (`RagdollActivation::blendSeconds`): the bodies simulate from the first tick as without it, and the pose READ goes from the animation to theirs over that long, joint by joint in the parent's frame (turns by a normalised straight mix, no libm on the tick), so the picture, hit zones and `JointWorld` agree. The simulated animator plays on until the blend ends, then stops; root motion of a character blending into a whole ragdoll moves nothing. A blend that replaces a partial ragdoll (the killing shot) turns the limb's joints from how they showed at that moment, kept relative to their parents (`RagdollStateComponent::blendFrom`, hashed and checkpointed), and the rest from the animation, so no joint jumps. A blend needs a simulated animator; without one the switch is at once, said once in the log. Interpolation between ticks is not applied to the animated part of a blend or a partial ragdoll (it is read at the tick's clock), and joint overrides and IK are not applied to a ragdolled character, as before.

**Saving and switching.** A Runtime checkpoint carries the running state and resumes bit for bit. A Gameplay slot does not: the character is written as `Deactivate` would leave it (its animator playing as it did before the ragdoll) and its bodies are destroyed as the slot is loaded. A scene switch keeps the bodies of a kept character.

Not built: blending back from a ragdoll into an animation (getting up), self-collision that knows which limbs touch at rest, per-limb ignore, a limit cone that is not circular, and motors (a ragdoll that tries to stand).

### 8y. Touch gestures and on-screen controls (HU14)

A game on a phone needs swipes and pinches, and a stick and buttons on the screen. A scene without either widget, and a game that calls none of this, is unchanged.

| | |
|---|---|
| Gestures | `core/PointerGestures.hpp` (HS11's recogniser, extended): taps, holds, drags, two-finger drags, and swipe (`swipePixels`, `swipeSeconds`), pinch (`pinchPixels`, `scale`) and rotate (`rotateRadians`, `rotation`, clockwise positive, `DetMath::atan2`). Every new threshold is off by default |
| Once a tick | `TickGestures` owns a recogniser whose time is ticks and whose distances are UI units (1/1080 of the recorded view's height, `TickGesturePixelsPerUnit`). `TickGesturesFromInput` reads only what a recording keeps (contacts, view, `pointerOverGame`); phases are worked out from the last tick's contacts, so a landing or lift on a frame with no tick is seen |
| A source that is not a device | `Input::SetVirtualInput({held actions, axis values, claimed contacts}, VirtualSource)`: joins the frame's input, so bindings, latches and the recording see the same names as a keyboard. It may be called at any point of the frame and each edge reaches one tick: before or after the ticks it takes effect at once (edges are measured from what a tick has already taken), inside a tick it waits for the next one (a tick never sees its input change), on a discarded frame it delivers no edge. Two sources (a game's and the widgets') are kept apart. A claimed contact is hidden from the game and from recordings until it lifts; a claimed pointer also reads as no left button and no movement, and the HUD ignores it. Its place is withheld too, until it moves or is pressed after the lift: a tick (and so a recording) reads `PointerAway()` and the strategy camera does not edge-scroll to it (`Input::PointerWithheld`); a frame's reader still reads where the finger is |
| The widgets | `UIVirtualStickComponent` and `UITouchButtonComponent` (`core/TouchControls.hpp`): circles at an anchor inside the view less the safe area. `TouchControls::Update` runs once a frame, after the poll and before the ticks: a finger takes a widget only where it lands, keeps it until it lifts, the one drawn on top of the free ones wins, a finger on a held widget with no free one under it is claimed and does nothing (the game sees no tap through a button), and a blocking HUD element above wins over it. Release does not give the finger back. A button with `haptic` calls `Input::Vibrate`. `contact` and `value` are runtime state, not saved or hashed: they reach the simulation only as recorded names |
| Drawn | `UISystem::Render`, in the HUD's layer and z order (after fields, under loose text) with ImGui's circles and text: no shader |
| Player layouts | `TouchControls::CurrentLayout`/`ApplyLayout`/`LayoutToJson`/`LayoutFromJson` and `TouchControlSettings{editing}` (a widget follows its finger, inside the safe area, writing nothing). A game keeps the JSON in `PlayerSettings` |
| Resize and reset | `Resize(registry, widget, radius)` sizes a widget about its centre (24 to 400 authored units; a stick's knob keeps its share and is then saved as `Knob`), `Selected` is the widget a finger took last in the edit mode, and `ResetLayout` puts every moved or sized widget back to what the scene authored. With `TouchControlSettings{editing, resize}` a second finger pinches the held widget, and the selected one is ringed. The screen itself (its buttons) is the game's HUD |
| A second finger on the HUD | `UICanvas::UIMultiTouchSettings{enabled}` in the registry's context, off by default. Every finger but the pointer's (the one where the mouse is) presses a button or a toggle and drags a slider of its own, keeps the widget it landed on until it lifts, and is claimed when it landed on anything that takes the game's tap (`Input::ClaimContacts`, `UIInput::UpdateFingers`, run by `UISystem::ResolvePointerOwner` before the ticks; `UIInput::Update` then drives the held widgets). Text fields and navigation stay with the one pointer |
| Held by | `test_uiinput` and `test_uilayer` (the second finger); `test_touch` (recogniser, ticks, record and replay, the virtual source, the widgets, drawing, layouts, inspector); `test_selection` (HS11's events unchanged). Touch hardware and haptics are not checked by any suite (the local testing queue, BK.HU14) |
| Not built | iOS impact feedback; a display density service; an engine-owned layout editor screen (a game builds it from HUD buttons and the calls above); a D-pad widget; a script ABI for gestures or widgets |

### 8z. Accessibility (HU10)

A player's choices so a game can be read, followed and played. Every default is what the engine did before, and a game with nothing chosen is unchanged.

| | |
|---|---|
| Settings | `AccessibilitySettings` in the registry context (`core/Accessibility.hpp`): `textScale`, `reduceMotion`, `flashLimit`, `highContrast`, `colourVision`, `captions`, `captionSize`, `captionBacking`. Presentation only: nothing here is saved in a scene, hashed, recorded or read by a tick |
| Text scale | `UISystem` draws every HUD text size (and `MeasureText`, and what a stack sizes itself by) times `textScale`, on top of `UIScaleSettings::userScale`. Boxes and wrap widths keep their authored size |
| Reduce motion | `CameraPresentation` skips the rig shakes and the first-person bob, kick and field-of-view kick, and the strategy camera's shake. The state they are computed from is untouched |
| Flash limit | `EffectsWorld` multiplies a light pulse's intensity by `flashLimit` (0 to 1) from its first frame |
| Hold-to-toggle | `Input::SetToggleActions`: a named action becomes a switch (a press flips it). Applied before the edges are latched, so the tick, the recording and a replay see the switched levels; a recording names the switched actions (`toggle <name>` header lines, file version 3 only when there are any). Play and Stop, `DiscardPendingTickInput` and an action leaving the map reset or undo; on a discarded frame the switched action's `WasPressed`/`WasReleased` answer for the key |
| Captions | `core/Captions.hpp`: a `CaptionTracks` table per clip path or file name (`{"Font": "body", "Captions": {"clip.wav": [{"At": 0, "For": 2.5, "Key": "caption.hello"}]}}`; `Font`, optional, is the face of the UI font table (S13) the lines are drawn in, else the default font), refused whole on any bad entry. `AudioSystem` writes the lines of the voices that sound into `ShownCaptions` when `captions` is on; `UISystem::Render` draws up to four bottom middle, through the string tables, also with the HUD hidden |
| Persistence | `PlayerSettings` has the `"Accessibility"` section, per field, and `Apply` sets only what is stated; Play's Stop puts the context's settings back |
| Colour vision | `Accessibility::ColourFilterMatrix(mode, daltonise)`, a 3x3 linear-RGB matrix (Machado 2009, severity 1; daltonised by error redistribution). The finishing composite applies the daltonising one of `colourVision` to the 3D picture (not the HUD or the screen overlay); `highContrast` is stored and drawn by nothing |
| Held by | `test_accessibility`. Whether captions read well and the choices feel right is the local testing queue's, BK.HU10 |
| Not built | The composite colour filter and contrast shader; screen readers and text-to-speech; a phone's OS text scale; an editor options panel; a script ABI block (a game's own C++ options menu uses `PlayerSettings`) |

### 8aa. Data assets (HU16)

A game keeps its tables of numbers (a unit's health, a weapon's damage) in files it can edit without compiling: a data asset, `<name>.dataasset`, a JSON object `{"type": "unit", "fields": {...}}`. Read-only while the game runs. Nothing in the engine reads one unless a game asks.

| | |
|---|---|
| What a game calls | `RegisterDataType<C>(name, ComponentFields::Field(...)...)` once, before the first read (in `OnAttach`), then `DataAssetRegistry::For(registry).Get(path or AssetLink)` and `ReadData(asset, C&)`, or `asset.Get<float>("speed")`. A component names one with a field of type `AssetLink` (`core/AssetLink.hpp`: the file's GUID and path, resolved by `AssetDatabase` so that a moved file is found) |
| The schema | `core/DataSchema.hpp`: a list of named fields, each a kind (number, boolean, text, vector, colour, stable entity id, asset link) and a default. Registered from the same `ComponentFields` list a component is described with, or built at run time (`DataTypes::Register`), which is the shape a script-defined component would need (HU1, not built) |
| The file | `core/DataAsset.hpp`: a field that is absent takes the default; a field the type does not have, or one of the wrong type, is a warning and takes the default; a broken document, an unknown type or an unknown top-level member is an error and the file is not read |
| Cached | `core/DataAssetRegistry.hpp`, one a world in the EnTT context. A file is parsed on its first `Get` and the same record is handed out after; a failure is cached too and said once. The record's address does not move when the file is read again, and neither does a field's `DataValue` while the type keeps its fields (after a change of shape the old pointer reads what it last had) |
| Hot reload | The editor watches what the registry has read and reloads it in place (`AssetReload::Targets::ReloadData`); a file that no longer parses keeps the old values and says why |
| Determinism | A recorded or replayed run freezes the registry: a change on disk is refused with a warning. The recording names each file the run read with a hash of the values (`data <16 hex> <path>`, sorted; only then is it version 3, so a run with no data asset records what it always did). A replay compares each file as it is first read and diverges in words if it differs; a listed file it cannot read fails at the end. The hash is over the values by field name (`DataContentHash`), so formatting and field order do not change it, and a number is hashed by its bits |
| Editor | The content browser opens a `.dataasset` in a Data Asset window (`editor/DataAssetPanel.hpp` over `DataAssetDocument`): a widget a field, undo, redo, save, revert. It edits only types the running program registered. Where one is registered the browser also has **New Data Asset**: pick the type and `<type>_N.dataasset` is written in the current folder, every field at its default, never over a file, and opened |
| Packaging | Every `*.dataasset` and its sidecar anywhere under `assets/` is packaged (section 9) |
| Held by | `test_dataasset`; `test_componentfields` and `test_undo` for the field; `test_packaging` for the package |
| Not built | Arrays and nested tables, references checked against a type, the script ABI, script-defined components (HU1), a type registry the engine's own editor knows |

### 8ab. Unloading unused assets and the memory figures (HU13)

A game that moves through many levels can let go of what no level names any more, and read what is resident and in what memory. Nothing is unloaded unless asked. GPU and cache state only: nothing here is a component, saved, hashed or read by the simulation.

| | |
|---|---|
| What a game calls | `ResourceControl*` in the registry context (`core/ResourceControl.hpp`; none in a headless run): `Trim(budget)` once, `SetSceneLoadBudget` at every change of the loaded world, `RequestReport`, `LastReport`, `LastTrim`. A `ResourceBudget` is two pools, `gpuBytes` (textures, meshes, HUD pictures) and `audioBytes` (whole clips), unlimited by default |
| When it runs | The app's safe point: after `SyncResources` and pose evaluation, before the frame is recorded, so the census is of a resolved world. A changed world is `AssetRefs::SweepSignal` (load, additive load or unload, Stop, undo) |
| The ledger | `core/ResourceLedger.hpp`: each `ResourceSource` (texture, mesh and UI image registries, the audio engine) reports its entries. The plan takes, oldest use first, only an entry that is evictable and that nothing names, and never a texture a resident mesh's surfaces hold, until its pool is within budget |
| Who names what | `core/ResourceCensus.hpp`: every asset path `AssetRefs` finds (cues and derived paths too), the ids on renderables, levels of detail, emitters, beams and decal looks, in the loaded world, the effects world and the screen overlay. An inactive entity holds what it names |
| Evictable | A texture or model read from a file, and a whole clip read from a file that no voice reads. Never built-ins, the cube, primitives, a game's own uploads (`UploadRGBA`, `Upload`, `AddClip`), a slot `ReplaceRGBA` or `Replace` wrote, or a HUD picture (reported only) |
| Ids stay good | An evicted texture or mesh keeps its id (a texture its size, a mesh its bounds and material) and is read back on its next use: `Acquire`, `Prewarm`, a material set naming it, or `SyncResources` for one a renderable holds. No registry generation moves; the shadow cache also mixes the eviction count. An evicted clip keeps its length in `AudioClipInfo` and is read whole again on its next play, never streamed |
| Memory | `VulkanDevice::MemoryHeaps()` (`vmaGetHeapBudgets`); `VK_EXT_memory_budget` is enabled where offered on a 1.1+ device and instance, and the figures say whether they are the driver's or an estimate |
| Seen | `--report-resources` (a `[Resources]` block at each change of world, after a trim and at the end of a `--frames` run); the editor's statistics panel, RESOURCES, with "Unload unused" |
| Held by | `test_resourceledger` (planner, census, audio, control); `test_device` (bytes freed as VMA counts them, ids and pixels back, the figures); `test_launchoptions` |
| Not built | Environments and probes, surface shaders, font atlases, animation-library models, the prefetch cache, prefab templates and the render-texture targets (HP3, `RenderTextureTargets`, at most four) are not in the ledger, so the per-kind totals leave them out (the heap figures count the GPU ones); no script ABI call, no pin call, no automatic trim; a reload after a trim is read on the main thread unless a prefetch had decoded it |

### 8ac. Reading assets: mounts, packs and the APK (HU12)

Every read of game content by the runtime goes through `core/AssetIO`: a list of mounted sources, searched by priority and then mount order, and after them the filesystem. With nothing mounted a read opens the same file, with the same flags, as it did before. Nothing here is a component, saved, hashed or read by the simulation, and cache keys stay the path a component or a file names.

| | |
|---|---|
| Paths | Logical: relative to the game folder, `/` between the parts, no `.` or `..` (`\` is read as `/`). An absolute path, or one that climbs above the root, goes to the filesystem only. A pack and an APK match names case-sensitively; a folder source matches as its disk does |
| What a game calls | `AssetIO::Mount(source, priority)`, `Unmount`, `ScopedMount`. Sources: `FolderSource` (a mod folder, a second root), `PackSource` (`core/PackFile.hpp`), and on Android `Android::MakeApkAssetSource` |
| What reads through it | Scenes, prefabs, materials, textures and HUD pictures, models (glTF with its buffers and images), animation graphs and events, sound cues, surface tables, ragdolls, data assets, captions, font tables and fonts, string tables, the authored input map, environments, heightmaps, audio (a streamed clip is read whole from a mount), SPIR-V, `.meta` sidecars, and the prefetch jobs' decodes. The card ([HU12](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-11-27-plan/cards/HU12.md)) lists every read site |
| What stays on the filesystem | Writes, user data and saves, the caches the engine keeps, native libraries, recordings (`--replay`, `--record`), state dumps and captures, editor scans and imports, the asset watcher (a packed file is not on disk, so nothing reloads it). Content a command line names (`--scene`, `--fonts`) is read through the mounts like any other, so a mounted file wins over a loose one |
| Listings | Sorted by bytes, each path once, mounted and on disk together (`AssetDatabase::Scan`, `StringTable::LoadFolder`) |
| Threads | A source is immutable and safe from any thread; the mount list is a snapshot a reader takes, so a worker reads while the main thread mounts; with nothing mounted no lock is taken |
| Pack format | `SSPK` version 1: a header with its own CRC-32, the files stored as they are, then a table sorted strictly by path bytes (path, offset, size, CRC-32) with a CRC-32 over it. The reader refuses anything else with a sentence and reads nothing outside the pack; every read checks the file's CRC-32. The same files make the same bytes |
| Pack tool | `SupersonicPack create | list | verify | index` (`core/PackTool.hpp`) |
| Shipping | The export preset key `"Pack"` (section 9); a game may also mount a pack itself |
| Where writes go | A game's relative writes (`cache/`, `assets/scenes`, a model's extracted textures) resolve from the folder `AnchorAssetRoot` picks. A manifest pack holding `assets/shaders` counts as the program's folder holding them. When no folder holds them and mounted sources do (a game that mounted its own), the root is the program's folder, and on Android the app's private storage. A folder source keeps its absolute path, so moving the directory does not move it |
| Android | An `AAssetManager` source and a pack reader over one APK asset (`src/platform/android/AndroidAssetSource.hpp`), listed through `supersonic.assetindex` (`core/AssetIndex.hpp`) because `AAssetDir` names no folder. Nothing mounts them but the game. **Not compiled with an NDK** (BK.HU12 in the local testing queue) |
| Held by | `test_assetio` (the mounts, the pack and every way it can be damaged, the tool, the index), `test_packedassets` (each loader answers the same from a pack in an empty folder as from loose files), `test_packaging`, `test_exportpreset`, `tools/verify-package.sh` |
| Not built | Compression, encryption, memory mapping, streaming from a pack, the mounted sources in a manifest or a replay header (HU11), an Export dialog field for `"Pack"`, a view of a pack in the content browser, iOS |

### 9. Game runtime and packaging

#### The manifest

There is one binary. The editor and a shipped game are the same executable, and
what tells them apart is `game.manifest`, a JSON file the packager writes next to
it. `GameRuntime::Load` reads it from `ExecutableDirectory()`, not from the
working directory, because a game is normally launched from somewhere other than
its own folder — and because the editor's own build folder must never contain
one.

| Key | Default | Effect |
|---|---|---|
| `Game` | `false` | The only thing that marks a game. The other keys are read only once it passes. |
| `Title` | `Supersonic Game` | Window title. The editor's is `Supersonic Engine`. |
| `StartupScene` | `assets/scenes/MainScene.scene` | Scene loaded before the first frame. |
| `Width` | `1280` | The window the game opens at, in pixels. In game mode the offscreen target follows the window every frame, so it is the render resolution too. |
| `Height` | `720` | The other half. Half a size is not a size, so a manifest naming one without the other gets the default pair rather than that width against somebody else's height. A value outside 64..16384 is refused *and logged* — a size nobody can see is a mistake, and a window they did not ask for with nothing to explain it is worse. |
| `Fullscreen` | `false` | Open covering the monitor, at its current mode, so the render resolution is the monitor's; `Width` and `Height` are then the size it returns to when the player asks for a window. Written only when true, so a windowed game's manifest is the one it always was. `--fullscreen` and `--windowed` override it for one run, and `GameRuntime::ResolveFullscreen` is that order. `GameRuntime::ResolveStartWindow` is the whole start, `--hidden` (windowed, and fitted to nothing) included. |

| `Pack` | none | A plain file name beside the program: the pack that holds what would be loose under `assets/` and `cache/` (8ac). Mounted before anything reads, and the asset root is then the program's folder when the pack holds `assets/shaders`; a game whose pack cannot be opened stops saying why. Written only when set. A relative path the pack does not hold is still read from the filesystem. |
| `SkinPaletteMatrices` | `8192` | Joint matrices the renderer holds for a frame, never under 1,024 and never over what the device's storage buffer may hold. Written only when not the default. The packagers have no option for it and take it from the project's own `game.manifest` at the project root. |
| `ScriptPlugin` | `false` | A game loads the script plugin (`GameScripts`) from beside its program only when this is true; a plugin that is there and not asked for is one warning that names the key. A run that is not a game loads it whenever it is there. Written only when true; the packager sets it when it ships the plugin, and a game that declares its manifest in code sets `GameManifest::scriptPlugin`. The rule is `GameRuntime::WantsScriptPlugin`, asked by the app and the headless host alike. |

The `Game` key, not the file's existence, is the switch, so a stray manifest in a
build tree cannot turn the editor into a game. `Parse` returns immediately when
it is false, which is why the other keys are never even looked at in the
editor case. A manifest that exists but does not parse logs an error and returns
the editor's manifest: there is nothing else to do without a scene to load, and
starting the editor silently would hide a packaging bug behind a window that
looks like it works.

`--window <W>x<H>` overrides the size for one run. The precedence — the flag,
then the manifest, then 1280×720 — is `GameRuntime::ResolveWindowSize`, a pure
function taking the manifest and the two option numbers, rather than three `if`s
inside `SupersonicApp`. It lives there because `SupersonicApp` needs a device, a
window and a swapchain before it can be constructed, so no suite can reach an
ordering written inside it; and the order is the whole feature, since reversing
it makes a flag that quietly does nothing.

`Parse` and `Serialize` are separate from `Load` so the format is testable
without a packaged folder on disk, and the packager and the loader both take the
filename from `GameRuntime::kManifestFilename` so they cannot disagree about it.

#### What a packaged game does differently

The difference is settled in two places. `SupersonicApp`'s constructor reads the
manifest before the window exists — the title depends on it — and from it decides
the window title, the startup scene and whether the first frame is already
playing. Everything that gets *drawn* follows instead from one branch at the top
of `BuildUI`, selected by the `isGame` flag handed to `EditorLayer::SetGameMode`.

| | Editor | Packaged game |
|---|---|---|
| Window title | `Supersonic Engine` | manifest `Title` |
| `BuildUI` | menu bar, dockspace, panels, editor shortcuts | `buildGameView`, and nothing below that line |
| `imgui.ini` | written | `IniFilename` set to null; a player's folder is no place for editor litter |
| Presentation | offscreen image inside the Viewport panel | the same image as one quad filling the window |
| Camera aspect | from the panel | from the window |
| UI rectangle | the Viewport panel | the whole main viewport |
| Pointer ownership | only while the viewport is hovered and no gizmo is being dragged | always the game's |
| Startup scene | the demo scene `initECS` builds, unless `--scene` | manifest `StartupScene`, which replaces it |
| Mode | Edit until Play is pressed, unless `--scene` | Playing from the first frame |

The startup branch is `m_manifest.isGame || !m_options.scenePath.empty()`, so
`--scene` loads a scene and enters Play in the editor too — a smoke test is only
worth running against the scene you want to smoke test. `applyScene` clears the
registry before rebuilding, so the demo camera, sun and cubes `initECS` just
created are gone rather than sitting alongside the loaded scene. `PlayMode::Play`
then runs immediately, because a game has no edit mode to be in: without it
nothing would move, no script would run and no sound would play. A packaged game
that opened the demo scene in Edit mode was the clearest symptom that packaging
shipped an editor.

A scene that fails to load does not stop the launch. The load is reported, the
failure is logged as *falling back to the built-in scene*, and Play starts
anyway — on the demo scene, in a game window, under the manifest's title. A
manifest naming a scene that is not there therefore looks like a shipped game
with the wrong content in it rather than like an error.

What the game process still carries is everything else. `EditorLayer` is
constructed and `Init` runs unconditionally, so a shipped game builds the
offscreen target — which it needs — and the content browser's `ThumbnailCache`,
which it does not. `SetGameMode` changes what `BuildUI` submits, nothing more.

#### What packaging actually is

It is a copy, not a build. `GamePackager::Package(const PackageOptions&)` (`src/editor/GamePackager.hpp`) puts the program, the shared
libraries beside it, the chosen asset trees, the files the manifest names and a `game.manifest` into an output folder, and returns a
`PackageReport`: `Packaged`, `Partial` (some file could not be written; it is named) or `Refused` (nothing was written), with every
file's path, size and content hash. Libraries whose name holds `.loaded` are skipped: hot reload works by loading numbered copies of the
script plugin, so a build tree gathers `GameScripts.loaded1.dll` and friends, and shipping them would put a stale copy of the game's
scripts in the release. When one of the libraries it copies is the script plugin itself, the manifest it writes says `"ScriptPlugin": true`.

With `PackageOptions::packName` (the preset key `"Pack"`, HU12) what would be a loose file under `assets/` or `cache/` goes into one pack of that
name beside the program instead (8ac), and the manifest says `"Pack"`; the program, the libraries, `licenses/`, `game.manifest` and
`package.manifest.json` stay loose. A name the program or a library has, or one that is not a plain file name, refuses the export.

The `game.manifest` written is made from what the caller asked for, except `SkinPaletteMatrices`, which no option can say: it is
read from the project's own `game.manifest`, at the project root, when that file says `"Game": true`.

Three callers use it.

- **File > Package Standalone Game** is `PackageStandaloneGame("dist/GameRelease", <open scene>)`, not strict: the running program and
  the libraries beside it, ten trees (shaders, scenes, textures, models, materials, audio, prefabs, branding, input, fonts),
  `cache/gltf`, the UI font table and its faces, and a manifest with the folder's name as `Title` and the open scene as `StartupScene`
  (the hardcoded `MainScene` only when no scene is open). A tree that is not there is noted and skipped, and a file that will not copy
  is a note: the same as it always was. Every
  `*.dataasset` and its sidecar anywhere under `assets/` goes too (HU16, 8aa), by this and by an export.
- **Export presets** (X5) are `export_presets.json` at the project root, read strictly (`core/ExportPreset.hpp`: an unknown or repeated
  key or a wrong type is an error naming the preset and the key, and a broken file is never written over). *File > Export...* lists
  them; `editor/ExportRunner` turns one into options and runs it **strict**. A preset chooses the output folder, another program and
  its libraries, the scene, the window, the input map, the UI font table, the trees, the files to leave out (`*`, `?`, `**`), whether a
  manifest is written and whether a missing tree is an error.
- **`SupersonicEngine --package <dir>`** (S33, `editor/ExportCommand`) is the same strict export from a command line, with no window and
  no Vulkan instance: its own grammar (a line with `--package` takes `--preset`, `--package-scene` and `--help` and nothing else),
  one JSON line on stdout, and an exit status of 0 packaged, 1 partial or 2 refused. There is no open scene, so one must be named.

**The licence texts** (S33). Every package, one-click included, gets `licenses/`: `LICENSE`, `THIRD_PARTY_LICENSES.md` and the files of
`licences/` (held to their sources by `tools/verify-notices.sh`). They come from the engine checkout the build names
(`ConfiguredAssetRoot()`), else the project root, and only from a folder holding `licences/index.tsv`, so that a game's own `LICENSE`
is never shipped as the engine's; no such folder, or a file the index names that is missing, makes the package partial. No exclude
removes them; `"Notices": false` in a preset leaves them out.

A strict export is planned whole before the first byte is written, and refused, leaving the disk as it was, when: the program does not
exist; the output cannot be made, is the project root, is inside `assets/`, `src/` or `cache/gltf`, or is the folder the program or
its libraries come from; the output holds files and no listing this engine wrote; what the manifest names is not among the files to be
packaged (a startup scene left out by an exclude, one outside the chosen trees); `assets/shaders` ships nothing; or `RequireTrees` is
set and a tree is missing.

**The listing and the clean-up.** A strict export writes `package.manifest.json` in the output: the files it wrote, with sizes and
hashes, and `Complete`. It is written with `Complete: false` before the first file and `Complete: true` after the last, so an export
that stopped half way says so. The next export removes what the last listing names and this one does not ship, before copying, and
never anything it did not write itself: a file somebody added beside the game stays, a link is never followed, and a listed path
that is not a plain relative one is ignored. Two exports of one unchanged project give identical folders.

What the copy costs:

- **The shipped binary is the editor.** ImGui, the dockspace, the inspector, the content browser and the packager itself are still
  linked into it. The branch in `BuildUI` is the only thing that stops them being drawn, and a boolean in a text file beside the
  executable is the only thing that sets that branch. A player program without them is not built.
- **A plain (not strict) package reports a failed copy only in its message**, and an export for another platform needs that platform's
  program named in the preset: nothing here cross-compiles.

#### Two anchors that do not agree

The manifest is found relative to the executable. Almost everything it then names
is opened relative to the working directory.

```
executable directory -> game.manifest
                        GameScripts.dll, checked here first

working directory    -> assets/shaders/*.spv
                        the scene the manifest names
                        every texture, model, material and audio path in a scene
                        the assets/ trees the packager copies FROM
                        build/Release and build/Debug, the plugin fallback
```

The reason `GameRuntime::Load` uses the executable's directory — that a game is
launched from somewhere other than its own folder — is precisely the case in
which every path in the second column breaks. The two anchors coincide only while
the working directory happens to be the game folder. Start the same executable
from anywhere else and it finds its manifest, opens a window under the manifest's
title, and then dies: both shader readers throw on a `.spv` they cannot open,
and `main` turns that into a message box and a non-zero exit. That happens while
the offscreen target and the pipelines are being built, before `initECS` and
before the scene is loaded, so none of the other broken paths are ever reached.
Whichever anchor wins, both columns have to use it.

#### Where a game's files resolve from

A game settles the question once, first thing in `SupersonicApp`'s constructor,
by moving the working directory (`AnchorAssetRoot`). The editor never does:
it is launched from the project root on purpose. `ChooseAssetRoot` is the rule,
and the first directory that holds `assets/shaders` wins:

| | Directory | The case it is |
|---|---|---|
| 1 | the executable's | a packaged game, however it was launched |
| 2 | the working directory | a run from the engine's root — every run made while the games lived in the engine's tree |
| 3 | `SUPERSONIC_ASSET_ROOT`, baked by the build | a game in its own repository, with the engine as a subproject, launched from anywhere |
| 4 | the working directory, unchanged | none of them: the first `.spv` does not open, as a run with no engine files never could |

The working directory moves for rows 1 and 3 only, so a run from the engine's
root is untouched — and the engine built for itself bakes no root at all
(CMake leaves `SUPERSONIC_ASSET_ROOT` empty when the engine is the top-level
project, and sets it to the engine's checkout when it is not). The packaged
folder outranks the baked root because the root is an absolute path on the
machine that built the game; a packaged copy has to ignore it.

It moves the directory rather than resolving each path against a root because
the engine opens its files by relative path from many places — twenty-three `.spv`
in two renderers, the pipeline cache, the scene and prefab folders, the asset
database's scan, every path inside a scene — and a game passes relative paths of
its own. One move keeps all of them agreeing; a root applied per call site is a
new rule at each one, and the first one missed reads from the wrong tree without
a word. The cost is the one a packaged game already had: once a game has moved,
a relative `--screenshot`, `--record` or `--replay` resolves from the new
directory too, so a caller who wants the file elsewhere passes an absolute path.

### 10. The in-game UI canvas

`UICanvas` is screen-space layout arithmetic and nothing else: no ImGui, no
Vulkan, no registry. That is the point. The failures here are placements that go
wrong at resolutions nobody tested on, and clicks that land on the wrong thing —
neither of which is visible in a screenshot, and both of which can be tested
without a device.

Placement has two parts. Every element names a `UIAnchor` — one of a 3×3 grid of
edges and corners — because an offset alone puts the score in the top-left at
1280×720 and somewhere in the middle of a 4K screen. That offset then always runs
**inward** from the anchor, so `(16, 16)` means "16 in from the corner" whichever
corner is chosen rather than pushing a bottom-right element off the screen. On a
centred axis there is no edge to come in from, so the offset is applied
positively. `anchorFraction` derives the horizontal and vertical fractions from
the enum's integer value (`index % 3`, `index / 3`) instead of switching on it,
so adding a row or a column cannot leave one case behind. Sizes, offsets, corner
radii and font sizes are authored against `kReferenceHeight`, 1080, and
multiplied by `screenSize.y / 1080`, which keeps a health bar the same fraction
of the screen on a laptop and on a 4K monitor.

`Place` itself is pure pixels; the scale multiply happens at the call sites, and
only two functions do it — `UIInput::Update` and `UISystem::Render`. They place
an element from the same component through the same function in the same frame:
`Render` runs the input pass itself rather than exposing an update a caller could
forget or order differently. Computing the rectangle twice is the surest way to
end up with a click target that does not match what is on screen.

Interaction is a small per-button state machine, and its rules are the part worth
writing down:

- **A press arms only on the edge** — down this frame, up last frame. Otherwise
  dragging a held pointer across a menu presses everything it crosses.
- **An armed button stays pressed while the pointer slides off it.** The
  rectangle is deliberately not re-tested while the press is held. Every real
  toolkit behaves this way, and a player adjusting their aim mid-press should not
  lose the press.
- **A click requires the release to happen over the button the press started
  on.** Testing only "the pointer is up and over the button" fires for a press
  that began somewhere else entirely.
- **`pointer.active == false` resets everything, hover included.** A button left
  armed while a dialog is open would fire the moment the dialog closed.
- **An invisible button is not a target.** Hiding a menu is how a game closes
  one, and a hidden menu that still swallowed clicks would block the game
  underneath it.
- **A disabled button draws greyed and keeps its place**, because a menu item
  that vanishes when unavailable moves everything below it. `UIInput` disables it
  by clearing `active` for that one button, which is the same reset an inactive
  pointer produces.

`wasDown` is derived from ImGui's edge queries each frame rather than remembered
across frames, so it cannot fall out of step with the frame. The pointer comes
from ImGui rather than from the engine's `Input` layer for the same reason the
HUD is drawn into an ImGui draw list: hit testing has to happen in the coordinate
space the drawing happened in. `active` is where the two worlds meet — the editor
passes `m_viewportHovered && !ImGuizmo::IsUsing()`, so a panel over the viewport
or a gizmo drag takes the pointer away from the HUD, and `buildGameView` passes
true unconditionally, because in a shipped game there is nothing else on screen
to take the pointer.

Drawing uses `ImGui::GetWindowDrawList()` and ImGui's font atlas. It is the only
text in the binary, and a second glyph rasteriser drawing the same fonts into the
same window would be a lot of code to arrive back where this starts. It takes the
window's draw list rather than the foreground one, so the HUD obeys ImGui's
stacking, and clips to the game rectangle, so a HUD anchored to the bottom of the
screen does not spill across the inspector below the viewport panel. Panels draw
first, then buttons, then text, so a label reads over its backdrop regardless of
the order the entities happen to be in.

Scripts reach the UI through `SupersonicScriptUI` in the plugin ABI —
`wasClicked`, `isHovered`, `setText`, `setVisible`, `setFill` — keyed by the same
`unsigned int` entity id the rest of that header uses. Without it the UI was
one-way: a button could be pressed and nothing in the game could find out.
`setText` copies the string immediately and does not retain the pointer, so a
script may pass a stack buffer it is about to overwrite. `hovered`, `pressed` and
`clicked` are rebuilt from the pointer every frame and are deliberately absent
from the scene format, because a button saved mid-press comes back stuck and a
click restored from a Play snapshot fires an action nobody asked for.

`UIInput::Update` used to return the number of buttons clicked this frame, so a
caller could ask whether the UI took the click before letting it through to the
world. Nothing called it, and **no correct guard could have been built from it** —
so it is gone rather than wired up.

It was wrong about the edge: a click lands on the *release*, and anything needing
a guard fires on the *press*, so on the frame a guard would read the count it is
zero for every button. Gating on it would have been a no-op that looked like a
fix. It was wrong about the set: only buttons were counted, and a full-screen
backdrop panel — supported here on purpose so a menu swallows clicks meant for
the game behind it — is not a button, so the count read zero in exactly the case
the guard existed for.

The question a guard has to ask is who owned the pointer when it went *down*.
`topmostUnderPointer` computes that, over panels, fields, buttons, toggles and sliders,
and S14 built the guard on it: §10f is the pre-tick pass that answers it before the
ticks run, and the editor's pick and tile brush read the answer too, so no live
consumer is left without one. Anything the simulation reads from the UI still has to
come off what a tick was handed (`clickedThisTick`, a widget's value and its change
edge: §10h) and never off a frame's flag, because that is what a replay assigns and no
frame count is ever recorded.

#### 10a. The scale model (S13)

The two passes used to take `screenSize.y / 1080` in two places. They now ask one function, `UICanvas::ScaleOf(registry, gameRect)`, which reads a
`UICanvas::UIScaleSettings` from the registry CONTEXT (not from a scene: it is a game's choice, or the player's, and a scene saved on one machine must not carry
another's). Absent, the answer is `ScaleFor(size)`, the old rule, to the bit, over every window size the suite sweeps; that is what a game that publishes
nothing gets. No pinned value reads it (the replay checkpoints, the fixtures and the speed counts never reach the UI pass), so none of them could have moved; that the HUD itself is
drawn as before is a picture of the UI pass, which only `--screenshot-ui` takes (the fixtures' `--screenshot` is the scene before it): the engine before S13 (`0c09aac`) and the review tip, run as packaged games on `MainScene`, `AllPasses` and `tests/smoke/activation_hud_active.scene` at 1280x720 for 30 fixed steps, wrote byte for byte the same PNG, each run twice, and the same scene with its HUD switched off wrote another (lavapipe, GCC 13.3; a real GPU and MSVC are U8 of the local handoff). The modes are Height (the old rule), Width (`width / referenceWidth`), Shrink (the smaller of the two,
so a portrait phone does not get a 2.2x HUD) and Match (Unity's `exp(lerp(log(w / refW), log(h / refH), match))`); `userScale` multiplies in last, and `minScale`
and `maxScale` are 0 by default and **0 means no limit**, because a clamp as a default would have moved today's scale for any panel under 270 pixels tall. Match
calls `std::exp` and `std::log` between its ends, which may differ in the last bit between C libraries (its two ends, 0 and 1, are Height's and Width's answers to the bit and call neither), and a size or reference that is not a finite number above zero is answered with the default rule, never passed on into the HUD: that is fine for the UI, which never reaches the simulation, and the rule in 10d
is why it must stay so.

#### 10b. A HUD image by asset path, and the sampler it is drawn with (S13)

`UIImageComponent` named only a texture HANDLE, which belongs to the renderer and is not saved. It now has `path`, an asset path the scene saves (with the file's
identity, like every other asset reference, so a renamed PNG is followed), and a handle that is ignored while a path is set. The layering is the engine's usual
one. `core/UISystem` may not name a renderer type (the headless programs link it with no Vulkan), so it asks a `UIImageResolver` (`std::function<UIImageInfo(path)>`)
published in the registry context; `UIImageStore` (renderer) is what answers it, decoding the file through `UIImageFiles::Load` (the decoder and the `.meta`'s
settings, in `core`, so the decode is testable with no device) and caching by the NORMALISED path. A picture that is not yet read, or cannot be, answers `texture 0`
and is not drawn, and a failure is cached and said once; the asset watcher's `Invalidate` forgets one path so an edited PNG is read again. The size a nine-slice is
cut against is the authored `textureSize` when both axes are set and the file's own otherwise (it is never written back into the component). `PrefetchImages` asks for
every path of a loaded scene so no HUD image first appears a frame late.

The sampler needed a finding of its own. The vendored ImGui Vulkan backend draws every texture with ONE sampler and ignores the one a texture was made with, so a
`.meta` that asks for `Nearest` (pixel art) would have done nothing. `UISystem` therefore brackets a Nearest picture with `ImGui::GetPlatformIO().DrawCallback_SetSamplerNearest`
and `_SetSamplerLinear`, and adds none when the backend published none (a headless context, where the list is only inspected). That the callbacks reach a real
queue's sampler under the validation layers is the local handoff's.

**Updating a picture, and its mip chain (HK13).** `Update` rewrites an image's pixels (same size) without waiting on the GPU: it keeps the latest pixels of
each image (later calls before a frame replace earlier ones), and `VulkanRenderer::DrawFrame` records the copies (`RecordPendingUploads`) into the frame it draws,
after the scene's passes and before the pass that draws the UI, between the barriers that stop every earlier fragment shader read and start every later one. So the
picture is on screen in the next frame drawn and `Update` returns before the GPU has the pixels; a frame not drawn (a resize, a swapchain rebuilt) keeps them. The
staging buffer belongs to the frame slot, whose fence `DrawFrame` waited for, grows by doubling and is never shrunk. A frame copies at most the upload budget
(8 MiB, `SetUploadBudget`), oldest first and always at least one image; the rest wait, with one log line ever. `Destroy` and `Invalidate` drop what is pending.
`[Counts]` names the copies, their bytes and the waiting ones when there are any. `Create` still waits for the queue (one submit per image, at load). A mip chain is
off unless asked: a `.meta` that SAYS `"Mipmaps": true` (a texture's default does not count) or `Create(..., true)`, refused for Nearest. It is built on the CPU
(`ImagePixels::BuildMipChain`: a box filter weighted by alpha, so a transparent edge does not darken), so every level is the same bytes on every GPU, and every
level counts against the budget. Nothing pads an atlas drawn by `uvMin` and `uvMax`: its small levels bleed across cells.

#### 10c. Named faces (S13)

The engine ships one ImGui font. `core/UIFonts` is a table of NAMED FACES, each a list of font files: the first is the face and each later one is merged
under it (`ImFontConfig::MergeMode`), so ImGui falls back file by file for any code point the files before it lack. That is the engine's whole answer to "Latin and
Japanese and Arabic in one HUD": no glyph ranges, because the 1.92 atlas builds glyphs on demand. A UI component names a face by NAME (`font`, empty meaning the
default), never by a pointer: an `ImFont` belongs to an atlas, and the atlas is rebuilt, so `UIFonts::Resolve(name)` is asked every frame and answers null for a name
that is not defined, a face none of whose files could be used, and any context the faces were not built into; the draw falls back to the default font in each case.

A font file is checked by the engine BEFORE ImGui is handed it (`UIFonts` `whyNotAFont`: a size, an sfnt or collection tag, a table directory inside the file, every table inside the file, and the tables a face needs, `cmap`, `head`, `hhea`, `hmtx`, `maxp` and `loca` or `CFF`, each long enough for its header). The vendored rasteriser trusts the lengths a file states about itself, so a font cut short or damaged once
made the build read past the buffer; a file that fails the check is refused with one log line naming what is wrong, and the face is built from the files that pass. What is inside a table is still not checked, so a file that passes and then fails in ImGui's own parse is refused by ImGui, which the flush asks with ImGui's assert-on-error and debug log switched off for that one call (put back after it), and is logged as `... is not a font ImGui can read`. `Define` of a face whose name and files are already queued or built is no work (no atlas growth, no generation bump), and of one that was tried and could not be built queues it again.

The table is loaded once, by `SupersonicApp`'s constructor, from `--fonts`, the manifest's `Fonts` key or `assets/fonts/fonts.json` (`GameRuntime::ResolveFontTable`,
a pure function), with its file paths relative to the table's own folder so the table travels with its fonts. Loading QUEUES; the faces are built into the atlas at the
top of `VulkanRenderer::NewImGuiFrame` (`UIFonts::FlushPending`), the one point where adding a font cannot land inside a frame being built, and after the backend exists
(which is why the default font must be added first there: ImGui takes the first font of the atlas as the default). A context that goes away tells `UIFonts`
(`ImGui::AddContextHook`, shutdown): comparing context ADDRESSES is not enough, because a context made after another was destroyed can be allocated where it was, and
its faces would be believed built. A game (`isGame`) whose table cannot be read, or whose face file is missing, stops at startup naming the file; the editor logs it and
draws the default. The packager copies `assets/fonts` and any table or face the editor loaded from elsewhere under `assets/`, names the table in the manifest when it is
not at the conventional path, and fails the package, naming the file, for a table or face outside `assets/`.

#### 10d. The rule: what the UI measures does not enter the tick (S13)

`UISystem::LayoutStacks` and every text measure (`ImFont::CalcTextSizeA`, the faces above) answer in FLOATS from a font atlas and a window size, and they differ with the
window, the display scaling, the font files, the GPU's rasteriser and (for `Match`) the C library. **A game's C++ must not feed them into the tick**: not a rectangle a
stack placed, not a measured width to decide whether a label fits, not a scale. The tick is the same on every machine and every window shape (replays, the state hash and
the pinned checkpoints rest on it); the UI is a view of it. What a script may do is READ the UI's input events, which are recorded (`clickedThisTick`, a toggle's and a slider's value and its change edge; a text field's
submit is NOT recorded, §10h), and write text into it. Where a game needs a layout-dependent decision, it makes it in the draw pass (a label's own overflow rule), not in a layer's `OnUpdate`.
The comment on `LayoutStacks` in `core/UISystem.hpp` says the same at the call. A game that sizes a panel or places a caret by a string's width asks `UISystem::MeasureText`
(HK15), which measures with the drawing code's own face lookup and ImGui call and answers in pixels; it REFUSES (no value, one log line) without an ImGui context and frame,
for a face that is defined and not built, for a size below one pixel, and inside a tick (`EventQueue::InTick`), which is this rule kept by the call itself.

#### 10e. World text in a bitmap font reads UTF-8 (S13)

`BitmapFont` is not the UI's text (that is ImGui's, above); it is the geometry of a string over a font somebody already baked (a BMFont `.fnt` and its pages), drawn as a
textured mesh in the world. `Measure` and `BuildText` used to look up each BYTE of the string as a glyph id; they now decode UTF-8 and look up each code point, which is how
a string reaches them in a game that stores its text as UTF-8. The decoder (`BitmapFont::DecodeUtf8`, public) follows the maximal-subpart rule of Unicode table 3-7: a
malformed sequence is ONE U+FFFD per maximal prefix of a well-formed one, the byte that broke it is not eaten, and a byte that starts nothing is a U+FFFD of its own. It cannot
read past the end, always moves, and never returns a surrogate or a value past U+10FFFF. A font without a glyph for U+FFFD draws nothing for it, the same as for any character
it lacks. `SetByteWise(true)` is the switch back to one byte, one glyph id, for a caller that keeps a single-byte encoding. ASCII is the same one byte it was: nothing a replay,
a hash or a picture reads depends on it.

#### 10f. Who owns the pointer: the pre-tick pass (S14)

A tick used to be unable to learn that the pointer was on a button. `ViewportInfo::pointerOverGame` was "over the game rather than a panel or a floating window", and
`BuildUI` set it AFTER the ticks of the frame had run, so a tick read the previous frame's pointer; a mouse moves continuously and hides that, a touch screen does not (the
pointer jumps to the finger at press time and stays where it lifted), so a tap on empty space right after a tap on a button would have been swallowed. The answer is
computed BEFORE the ticks: `UISystem::ResolvePointerOwner`, once a frame right after the devices are polled, hit-tests the ENGINE's pointer snapshot (`Input::MousePosition`
and the left button, not ImGui's) against a freshly computed layout and lowers `pointerOverGame` while the UI owns it. The rule is `UIInput::ResolvePointerOwner`, pure over
a registry: the topmost element under the pointer (the one `UIInput::Update` picks: layer, then panel, button, field, toggle, slider, then position) blocks the game when it
is a button, a text field, a toggle, a slider or a panel whose `blocksGame` is true (the defaults are true for the first four and FALSE for a panel, so a health bar does not
eat the taps meant for the world under it). A disabled button still blocks, since it is drawn and it covers; a hidden, clipped or inactive-pointer element never does; a label
never does. At a press edge the answer is kept (`UIPointerOwnership::pressedOnUI`) while the button is down and on the release frame, so a drag that began on a slider stays
the UI's after the pointer leaves it, and a drag that began on empty space and crosses a button stays the game's and presses nothing. A press the UI took that no tick has read
yet (a tap shorter than the gap between two ticks) folds the FIRST tick after it as well (`BeginTickClicks` spends the latch once), and the bit it lowered is the frame's one `ViewportInfo`, so the rest of that frame's ticks read "not the game's" too, until the next frame's pass decides it again; `DiscardPendingClicks` drops the latch when no tick is coming. A
registry with no interactive element takes an early out: the struct is cleared, no layout is computed and the flag is not touched, which is why a scene with only labels is
exactly as before (`PointerOwnerNeeded`). The answer is for frame-scope readers (`UIInput::PointerOwner`, in the registry context) and is NEVER recorded: a tick reads
`pointerOverGame`, which the recording already carries in the view token, so a replay overwrites the fold with what the file says and the live pointer cannot change it. In
the editor, a click whose press began on such an element picks nothing and paints no tile; a stroke that began in the world and crosses a HUD button keeps painting.

#### 10g. A toggle, a slider and a button's skin (S14)

`UIToggleComponent` is a checkbox (`group` 0 or negative) or a member of a radio group (`group` above 0: every toggle with that number is one group, choosing one unchecks the
rest, a press on the chosen one does nothing); it draws a box and a label, or two pictures (`onImage`, `offImage`) in the box's place. `UISliderComponent` runs `minValue`
to `maxValue`, snapped to `step` from the minimum when that is above zero (the maximum stays reachable), horizontally with the minimum at the left or vertically with it at
the bottom. Both are topmost-rank elements like a button, and both are stacked, measured, hidden and clipped like any element. THE POINTER RULES are pure functions of
`UICanvas` (`UpdateSlider`, `ResolveRadio`, `SnapSliderValue`, `StepSlider`, `SliderGeometry`, `ChooseSkinState`), held by `test_uicanvas` with no registry and no window: a press
on a slider's handle keeps where it was grabbed and changes nothing, a press on the track jumps the handle's centre to the pointer, the drag belongs to the slider until the pointer
comes up whatever it crosses, a pointer that goes inactive (a touch that lifts) ends it, and a toggle answers only a press that began AND ended on it. A value that MOVES is
latched for the tick as a click is: the frame that moved it sets `changedPending`, the first tick after reads `changedThisTick` true and every later one false, and
`DiscardPendingClicks` drops one no tick will read. The registry-side writers (`UIInput::ActivateToggle`, `SetToggleChecked(registry, entity, checked, markChanged)` and
`SetSliderValue(registry, entity, value, markChanged)`) are what the pointer, a navigation accept and a script all go through; a script's own write passes `markChanged` false,
so the change is the PLAYER's and never an echo of the game's. A button can carry a `UIStateSkin` (five pictures: normal, hover, pressed, disabled, focused; a state with no
picture of its own draws the normal one, a disabled one dimmed), and every picture goes through the one drawing routine an image uses, so the nearest-neighbour sampler switches
and a nine-slice border are the same, and one that is empty, unread or unreadable leaves the colour fill so nothing is invisible while its art loads. A HELD drag takes the value from the pointer only when the pointer has moved since the drag last read it (`UISliderState::lastPointer`): a layout that something else moves under a still
pointer (a script that sets the UI scale from this slider) is not a feedback loop, and a value somebody else wrote meanwhile (a key's step, a script) is not undone. What a file says is taken as
given: a loaded slider's value outside its range, or a radio group with two checked, is kept as written and repaired by the first thing that moves the widget (the save, load, save round trip is byte stable
because of it, `test_serialize`). `hovered`, `pressed`,
`dragging`, the grab offset, the last pointer position and the change latch are frame or tick state and are never saved; every picture path is repointed through a rename and watched on disk like an image's.

#### 10h. A widget's value is part of what a tick was handed (S14)

A toggle or a slider moves in the UI pass, once per FRAME and after the ticks, so a script reading it inside a tick read the last frame's value and, in a replay, whatever the person
watching did with the mouse. The tick is therefore HANDED the values as it is handed clicks (§8e): `Input::TickInput::uiValues` is one `Input::UiValue {key, bits, changed, slider}`
for every toggle and slider the world has, every tick, filled by `RecordingSession::Step` through `UIInput::ValuesThisTick` (16 bytes a widget a tick, held in the live recorder until it is saved, so a long session with many widgets costs
widgets x ticks x 16 bytes; the reader refuses a file whose widgets carried through its ticks come to more than `InputRecording::kMaxWidgetLevels`, 2^26 levels, before it builds a tick, and the recorder stops there, 8e); on a replay `UIInput::BeginReplayedTickValues`
installs each listed widget's VALUE (a slider's exact bits, neither clamped nor snapped) and its EDGE from the file and never by comparing levels, so a mouse dragged over a slider
while a recording plays changes neither the value a script reads nor the number of ticks on which it hears a change. Nothing here is in `StateHash` (no UI component is); a script's
own state is, so a script that copies a slider's value into itself is hashed, and the replay agrees because it was handed the recorded value. Hover, a text field's text, a submit and
the focus are NOT recorded: a script that puts them into its own state still diverges on replay (the card's risk, documented and not fixed). `UI_VALUE_CHANGED` (`EventQueue::kUiValueChanged`,
kind 3) is emitted from the tick, inside the layers step and before the layers' `FixedUpdate`, for every widget whose change the tick owns (`UIInput::EmitValueChangedEvents`, in the canonical order toggles by key then sliders by key and not the order the registry's pools happen to hold them,
so that when a tick has more than `EventQueue::kMaxPerTick` of them the ones kept are a function of the state; source the stable id, `value[0]` the new value, `value[1]` 0 for a toggle and 1 for a slider), delivered the tick AFTER like every event, so it is in the pending state a checkpoint
hashes; the edge comes from the file in a replay, so a replay emits what the recording did.

#### 10i. Focus navigation with a pad and a keyboard, opt-in (S14)

Off unless a game puts `UICanvas::UINavigationSettings{.enabled = true}` in the registry context (or a script calls `ui->setNavigation`). The frame owner (the editor layer, for a packaged
game and for a viewport that is playing and has the keyboard) calls `UIInput::PublishNavigationInput` once a frame: it registers six actions (`UIUp`, `UIDown`, `UILeft`, `UIRight`, `UIAccept`,
`UICancel`: arrows and D-pad, Enter and pad A, Escape and pad B) the first time and only where the game has not bound that name itself, so S12's rebinding and deadzone apply to them, and
stores this frame's edges and whether the pointer moved (`UINavInput`); `UIInput::Update` reads and SPENDS it as its last act, so a press never waits for a later frame. The state machine is
`UICanvas::UpdateNavigation`, pure. The ACTIVE SET is the visible, enabled, unhidden, unclipped buttons, toggles and sliders on the HIGHEST layer that has any (a pause menu on layer 9 owns
navigation and the HUD under it cannot be reached). The first input with nothing focused focuses the topmost then leftmost element, shows the ring and does nothing else; the first input
after the pointer hid the ring only shows it again. After that a direction moves the focus to the nearest element whose centre lies strictly in that half-plane, with the sideways offset
counted twice, ties to the smaller offset and then the earlier element, and `wrap` going to the far side (otherwise the focus stays); one direction a frame, in the order up, down, left,
right, and a direction beats an accept. An accept on a button marks it clicked exactly as a pointer's release does (`clicked` and `clickPending`, so `ClicksThisTick`, a recording and
`wasClicked` all see it), on a toggle flips or chooses it, on a slider does nothing; left and right (up and down for a vertical slider) step a focused slider and latch the change.
The pointer moving or a mouse button held hides the ring and keeps the focus. A text field holding the keyboard suspends navigation. A focus is lost, ring and all, the frame its element
hides, is disabled, is clipped away, is destroyed or stops being on the top layer, and is cleared by a scene load that worked, by Play and by Stop (the handle lives in the registry's
context and survives `registry.clear()`). Focus is LIVE state and is not recorded: what navigation DOES (a click, a flip, a step) reaches the tick through the recorded clicks and
values, and the six actions' keys are held back from the game only by a live-frame flag read at `Input::Update` (the same shape as the text capture), so what a tick is handed, and a replay,
are unaffected. While the ring shows and `captureGameInput` is true the keys and pad buttons of every other action, and the keyboard and the D-pad halves of every axis, read as not pressed (the mouse and the
sticks are not held back), and the press that first shows the ring also reaches the game. The ring is an outline stood off the focused element on ITS layer, after everything else on it and
inside its clip, following a button's corner radius and square round the rest; a button with a `skin.focused` picture draws it while the ring is on it.

Four things are further settings, each off by default:
- `leftStick`: the left stick of any pad (the one pushed furthest) is a direction. A direction is entered at 0.5 of full throw and left at 0.35 (`kNavStickPress`, `kNavStickRelease`), the larger axis
  wins, and a stick already over when navigation starts does nothing until it has been let go. While the ring shows and `captureGameInput` is true the left stick's two axes then read as at rest in every
  action and axis but the six of the navigation (`Input::PadAxisValue`, the raw reading, is not held).
- `repeatDelay` and `repeatInterval` (seconds): a direction held past the delay steps again every interval, at most once a frame; of two held directions the later one repeats. Zero is one step per
  press. The frame's length is the one the editor gave `UIInput::SetNavigationFrameTime`.
- `textFields`: a text field is a focus target. An accept on it gives it the keyboard with the caret at the end, which suspends navigation as typing always did; a cancel gives the keyboard back.
- Neighbours by name: `UINavigationNeighboursComponent {up, down, left, right}` (`core/UINavigationNeighbours.hpp`, stable entity ids, saved, remapped by a Switch and an additive load, in the runtime
  snapshot and the Inspector) says where a direction goes from that element. A duplicate and a prefab instance keep a menu's neighbours to themselves: every `EntityRef` (not these alone) that names an entity of the copied subtree names the copy's own, in a registry that uses stable ids (a prefab holds the saved id of each entity such a reference names, as `PrefabId`, so one saved by an older build does not remap until it is saved again). A reference to something outside the subtree is kept as written: in the level the prefab was made from it names the same entity, and in another scene it may name an unrelated one or nothing. A neighbour that cannot be focused now (hidden, disabled, a lower layer, destroyed) is ignored and the geometric rule applies; a
  slider keeps its own two directions for stepping.

#### 10j. Script access to all of it (S14)

`setNavigationOptions` (14.19, the widgets block's last call) sets what `setNavigation` switches on: wrap, the capture of the game's input, the left stick, text fields, and the delay and interval of a held direction's repeat. The flags are each the setting's value, so a call says all of them.

`ctx->widgets` (`SupersonicScriptWidgets`, ABI 14.11, the minor the Wave 2 merge kept for the UI lane) is a NEW pointer-only block appended to the context, not more slots in `ui`: a
context member is only ever appended and a block extended by whoever owns its minor, and three lanes were appending in one wave. It has `isChecked` and `setChecked`, `getValue` and `setValue`,
`wasChanged` (the tick's edge, which a script's own write never makes), `setEnabled`, `setFocus` (a token that names nothing, or an element that cannot be focused, changes nothing; 0 clears it; it
works whether or not navigation is on and does not show the ring: focus is live state that is not recorded, so there is no `hasFocus`), `setNavigation`, `uiScale` and `setUiScale` (the player's
`UIScaleSettings::userScale`: a value at or below zero is stored as 1 and a non-finite one is refused), and `setImage`. `ui->setVisible` now reaches every kind of UI element (it used to
ignore a text field, an image, a shape, a stack, a toggle and a slider without a word). `UIScaleSettings` and `UINavigationSettings` live in the registry context, in no scene and no snapshot, so `PlayMode::Play` remembers what they were and `Stop` gives them back (what a script set during
Play is not the editor's afterwards). `plugins/sample_scripts` holds `SettingsMenuScript`, a settings menu (a volume slider, a mute toggle and a UI-scale slider) written as one script.

#### Text from string tables (HU4)

A `UITextComponent`, a `UIButtonComponent`, a `UIToggleComponent`, a `UITouchButtonComponent` and a `UITextFieldComponent` carry, beside their literal, a `textKey` and `args` (`core/TextArg.hpp`). With no key, or
no `Localisation` in the registry context, the literal is drawn and nothing is allocated; with both, the string of the key is what layout, hit areas and drawing use
(a field's key translates its placeholder; what a player typed is never looked up). A UI click is recorded in a replay by the button's id and not by a position, and
these components are in no `StateHash` domain, so the language of a run changes neither.

The tables are one JSON file per language (`{"language": "de", "strings": {"key": "text", "other": {"one": "...", "other": "..."}}}`, `core/StringTable.hpp`). A key
is opaque. Lookup follows the tag, its language subtag, `en`, then shows the key itself; `{name}` and `{1}` are placeholders and `{{`, `}}` braces; a plural string
picks its form by the argument `count` (else the first) under the CLDR rule of the language the string was found in (`core/PluralRules.hpp`, cardinals only). The
current language is `--language`, else the player's saved one (`PlayerSettings::Apply`), else, on a run that reads live input, the system's
(`Locale::SystemLanguages`: Windows' preferred UI languages, the POSIX environment elsewhere, nothing on Android and iOS), else English; `pseudo` accents and
lengthens English to find clipped layouts. The app loads the manifest's `"Strings"` folder, else the game's `assets/lang/` folder when its `en.json` is in this format or is
broken but names `"language"` and `"strings"` (which the load then says; a game's own JSON there is left alone), and the packager carries it. A headless run draws nothing and loads none. `--check-strings <folder>` (`core/StringCheck.hpp`) reports
keys a scene or prefab names that no table has, keys a language lacks (a regional table is not asked for what its language has), lost or invented placeholders, missing plural forms (also of one string where English has forms; not the exact-million `many` of es, fr,
it and pt) and, as a note, keys nothing names.

#### Shaping, direction, line breaking and overflow (HU5)

Faces and their fallback chains are S13's (10c); what happens to the characters between a string and the glyphs is `core/TextShaping.hpp` and `core/UIText.hpp`, both
pure functions over `std::u32string` with no ImGui and no HarfBuzz or FriBidi. The tables behind them (bidi classes, paired and mirrored brackets, the Arabic presentation
forms and joining types, the ranges a CJK line may break anywhere in) are generated by `tools/gen_text_tables.py` from Python's `unicodedata` 15.1.0 into
`core/TextTables.inc`; `tools/check.sh docs` runs `--check`, NOT CHECKED under a Python of another Unicode version. Arabic is joined with the presentation forms (a form the
face lacks leaves the base letter; lam-alef ligates, also across harakat), and the order is a SIMPLIFIED Unicode bidirectional algorithm: paragraph levels P2/P3, W1-W7,
N0-N2 with paired brackets, I1-I2, L1-L4 with mirroring; explicit embeddings, overrides and isolates are ignored. A hyphen between two numbers stays with them only
when `UIDirectionSettings::hyphenJoinsNumbers` is on (off by default). `UIText::Layout` wraps at blanks, after a hyphen before a letter, at U+200B and between CJK characters except before a character
that may not start a line or after one that may not end one (kinsoku), limits lines (`maxLines`), cuts with an ellipsis, clips or shrinks (`Overflow`, in whole pixel
sizes down to `minFontScale`), and aligns each line (`Align::Start` is the right of a right-to-left paragraph or a mirrored canvas).

**The canvas takes this path only when a label needs it** (`UIText::NeedsLayout`: a right-to-left or Arabic character, a direction set to right to left, CJK with a wrap
width, a line limit, an overflow with a width, an alignment other than start or left, or a right-to-left canvas with a wrap width or a line break); every other label is measured and drawn by the same ImGui calls as
before HU5, which `test_textlayout` holds vertex for vertex. `MeasureText` and the stack layout measure through the same function the draw does. Captions, toggle labels
and placeholders are shaped too, and each has a `direction` of its own (`AsIs` draws it as stored). World-space `BitmapFont` text (10e) is
not shaped.

**A text field's typed contents are drawn as stored** (its caret counted in the order typed) unless the field asks with `bidiEditing` (`"BidiEditing"`, off by default).
Then what was typed is shaped and ordered like any line, by the field's `direction`; it stands at the right of its box when its paragraph reads right to left or the HUD is
mirrored; a line longer than the box scrolls to keep the caret in view; and the caret and a selection live on the screen (`core/UIFieldText.hpp`, pure over the metrics):
the left and right arrows move one letter on the screen (where two runs meet, one byte position has two places, and `caretAfter` says which), Home and End go to the
start and end of what was typed, a click puts the caret, a drag or Shift selects, Ctrl+A takes all, and typing, Backspace or Delete replaces a selection. `UIInput` places
the caret from clicks with the field's own face, which `UISystem::Render` hands it (without one it counts every letter as half the font wide). A letter with its marks is
one step, and a lam-alef ligature is two halves; a mark on the alef is drawn after the ligature, so its width counts with the lam's half and each letter keeps one place. No
clipboard, no word jumps and no IME.

**Right to left is one reflection** (`UICanvas::UIDirectionSettings` in the registry context, or `"UIDirection"` in the manifest and `--ui-direction`): the layout is made
left to right and the screen-space rectangles are reflected about the game rectangle's vertical middle, for both passes (`StackedLayout::mirrored`). A panel fills from the
right, a toggle's box is on the right, a horizontal slider is handed the pointer reflected about its own middle, and navigation runs on the unreflected rectangles with left
and right swapped, so focus moves where the eye does. World-space elements and pictures are not reflected. It is not scene data, not saved and not hashed, and `PlayMode`
puts it back on Stop.

### 11. Audio

`AudioEngine` is one class with four compile-time bodies. The preprocessor in
`AudioEngine.cpp` chooses between them and CMake decides what to link, so
nothing above `AudioEngine` carries a platform branch.

| Platform | Backend | Where sounds are summed | Selected by |
|---|---|---|---|
| Windows | XAudio2 | `AudioMixer`, pulled by a feeder thread of the engine's into the three 10 ms buffers of ONE 16-bit 48 kHz source voice (mono only when the mastering voice has one input channel; XAudio2 resamples to the device rate). **Written from the documentation and never built or run (S10, step 5): the cloud has no MSVC and no sound card** | unconditional; `xaudio2` and `ole32` ship with the OS |
| Linux, ALSA headers present | ALSA | `AudioMixer`, on a thread the engine owns | `SUPERSONIC_AUDIO_ALSA=1`, defined when `find_path` and `find_library` both succeed |
| Linux, headers absent | none | — | CMake prints `Audio backend: none (install libasound2-dev for sound on Linux)` and carries on |
| Android | AAudio | `AudioMixer`, pulled from AAudio's data callback on AAudio's own thread; the stream is closed with the activity and a NEW one opened when the app is certainly in front (below), reopened on a thread of the engine's when the device disconnects, and by `maintain()` once a frame when it is missing or disconnected. The policy is tested on the host; **nothing was ever heard on a device** and the AAudio calls and the reopen are unexercised (the emulator ran with `-no-audio`; only `dumpsys audio` was read) | `SUPERSONIC_AUDIO_AAUDIO=1`, unconditional under the NDK (API 26+) |
| macOS, iOS | CoreAudio | `AudioMixer`, pulled from an output audio unit's render callback (the default output unit on macOS, RemoteIO on iOS), which converts the mixer's 48 kHz 16-bit stereo to the device's format; on iOS stopped when the app leaves the screen or its audio session is interrupted. Measured on GitHub's macOS runners: 384000 frames pulled in 750 callbacks by the macOS game's virtual sound device, and RemoteIO pulling in the iOS simulator; the stop and restart are unexercised | `SUPERSONIC_AUDIO_COREAUDIO=1`, unconditional under `APPLE` |
| anything else | none | — | falls through to the `#else` no-op |

**The mixer belongs to the engine, and the engine can have no device (S10).** `AudioEngine` owns the `AudioMixer` (a
`std::unique_ptr`, declared before the backend's `Impl` so the device, whose thread or callback reads the mixer, goes first).
ALSA, AAudio and CoreAudio keep only open, close, suspend, resume and the thread or callback that calls `MixInt16`; the four voice
calls (`playImpl`, `stopImpl`, `SetVoiceParameters`, `IsVoicePlaying`) are written once, in the shared section at the foot of
`AudioEngine.cpp`, with no platform branch in any of them. (Windows used to keep a source voice per sound beside this; since step 5
it is an output device like the others, and the per-voice path is deleted.) `AudioEngineOptions::headless` builds the mixer with NO device and NO thread, on every platform:
`PumpHeadless(frames, out)` renders by hand, `AudioSystem::Update` pumps a headless engine by the frame's delta (`PumpHeadlessFor`:
a double carries the fraction of a frame, so sixty updates of 1/60 s render exactly 48000 frames), and everything above it behaves
as with a device: `Play` returns a real voice, `IsVoicePlaying` turns false, `ReapFinishedVoices` frees it. It is single-threaded
and reads no clock, so what it renders is bit-reproducible; it is how `test_audio` and `test_audiospatial` hold voice-level
behaviour on a machine with no sound card, and what `--no-audio` gives a hidden capture on a desk somebody is using.

**What is measured, and where (S34).** The mixer is where the numbers are, since every backend pulls from it: the peak and RMS of the
last block after the clamp and the highest peak so far (`meterLocked`, reading only), the blocks, frames and time of `Mix` (the clock is read
before the lock is waited for, so a block the game thread made wait costs what it waited), and the voices and groups. `AudioMixer::TrySnapshot`
reads them **without ever waiting for the audio thread**: it makes room for the rows, `try_lock`s, and answers false when a block is being
mixed; `AudioEngine::Diagnostics()` then returns its last whole answer with `stale` set (before the first one, only the facts that need no
lock). Each backend adds what it knows of its stream in `streamHealth`: headless, the blocks pumped; ALSA, callbacks, frames, underruns
(`-EPIPE`, counted before the recover) and `snd_pcm_delay`'s latency; XAudio2, submissions, buffers that ran dry, and the engine's own glitch
count and latency (written from the documentation, not built); AAudio and CoreAudio, only their callbacks and frames. The surfaces are
`--audio-stats`, the perf overlay, report and log line (once a voice has played; made at most once a second) and the editor's SOUND section
(ten times a second, only while it is open). While the limiter has turned frames down, or a duck rule holds a group down, the
report, the block and the editor say so too (`limiter N frames turned down, deepest X dB`; `duck Music 0.35`, the factor at the
moment asked, per group), and say nothing of either otherwise. None of it is state: nothing is hashed or recorded, and a run that asks reads the same
samples as one that does not.

**The Android sound across a minimise.** Reported on 2026-11-08 (an Android 17
phone): "when I minimize the app and come back to it, it loses the sound". The
cause is NOT CONFIRMED; the pause and the restart of the stream were only ever
read through `dumpsys audio` on an emulator run with `-no-audio`. Candidates, in
the order the investigation ranked them: (1) Android 17's background-audio
hardening silences audio interactions made outside a visible activity, with no
error, and the glue holds the UI thread inside `Activity.onResume` until the game
thread has read `APP_CMD_RESUME`, so a stream started from that command may count
as outside (developer.android.com/about/versions/17/changes/bg-audio, read by the
investigation, not measured); (2) a dead stream that nothing reopened; (3) another
system mute. The change is defensive, so it holds whichever is true, and it
touches only the AAudio backend and `AndroidApp.cpp`:

- `src/platform/AudioWake.hpp` decides WHEN, from the commands `AndroidApp.cpp`
  forwards. `PAUSE` suspends (once, however many pauses follow); `RESUME` and
  `INIT_WINDOW` start nothing; the sound wakes at `GAINED_FOCUS` with a window,
  at a finger on the window (the existing "focus restored" heal), or a second
  after the resume on a phone that never sends the focus. A focus that arrives
  after the fallback wake asks for one fresh stream, since the one opened without
  focus is the one that cannot be trusted. The order an API 33 emulator logged, which it is tested against:
  PAUSE, LOST_FOCUS, TERM_WINDOW, STOP, START, RESUME, INIT_WINDOW (+49 ms),
  WINDOW_RESIZED, GAINED_FOCUS (+470 ms).
- `core/AudioStreamKeeper.hpp` decides WHAT, behind an interface the AAudio
  `Impl` implements: suspend CLOSES the stream (not a pause), resume opens a NEW
  one and never reuses an old one, a resume is idempotent and self-healing, nothing
  opens while suspended, and an open that failed (or a stream the client calls
  disconnected) is retried by `maintain()`, which `ReapFinishedVoices` calls once a
  frame, after 1, 2, 4 ... 30 seconds. The limit: `ReapFinishedVoices` runs from
  `AudioSystem::Update`, on simulated frames, so a game paused through `PlayMode`
  does not heal a dead stream until it runs again; the wake path does not depend
  on it.
- The log says what happened: a state line with the frames pulled at every
  suspend and resume, the open's duration in ms, and two seconds after a resume
  the number of frames pulled since (frames moving with nothing heard is the
  system muting the stream; none moving is a dead one).

A missing ALSA package must not fail the build for someone who does not care
about sound, so the no-backend path is a real implementation rather than a
compile error. That leaves two failure modes worth keeping apart: **no backend
compiled**, whose status is `no audio backend compiled for this platform`, and
**a backend that could not open a device**, whose status names the call that
failed — `XAudio2Create failed (hr=…)`, `CreateMasteringVoice failed (hr=…)`,
`snd_pcm_open failed: …`, `snd_pcm_set_params failed: …`. Both end with
`IsAvailable()` false and `Play` refusing before it reaches a device, and only
that string distinguishes them — it is logged once at startup and otherwise
reachable only through `GetStatus()`, which nothing calls.

Which produces the one sharp edge here: `AudioSystem::Update` never asks
`IsAvailable()`. With no device, `Play` returns `kInvalidVoice`, the update
loop reads that as a bad clip and latches `failedToLoad`, and the inspector
prints **"Clip failed to load."** beside a perfectly good WAV. The asset is
fine; the device is missing, and the only place that says so is the log.

`AudioClip::LoadWav` is a from-scratch RIFF/WAVE reader — enough to make
`AudioSourceComponent` mean something without taking on a codec dependency. It
walks the chunk list instead of assuming the canonical 44-byte layout, because
real files routinely carry `LIST` and `fact` chunks ahead of the data; it
honours word alignment between chunks and stops cleanly on one whose declared
size runs past the end of the file. It accepts format tag 1 (PCM) and 3 (IEEE
float), including `WAVE_FORMAT_EXTENSIBLE`, where the real tag is read out of
the sub-format GUID; one or two channels; and 8, 16, 24 or 32 bits. Anything else
is rejected with a message naming the file and the reason rather than guessed
at, and the checks that depend on each other are made together: a float tag
means 32 bits (a "float" at 16 or 24 is refused by name), and 32-bit INTEGER PCM
is converted to the float the rest of the engine reads a 32-bit clip as (the mixer
reads the bit depth alone), so it is not misread. 24-bit PCM (S11) is kept as it
came, three bytes a sample, which the mixer has always been able to read. A `smpl`
chunk, wherever it sits among the others, gives the clip its loop (below).

`AudioClip::Load` chooses the decoder by extension, case-insensitively, and
refuses any other name by name rather than handing it to the WAV parser, whose
"not a RIFF/WAVE file" would send the reader to the wrong place. `.mp3` goes
through `dr_mp3` (below). `.ogg` goes through
`stb_vorbis`, a vendored codec: a single public-domain file, compiled once in
`StbVorbisImplementation.cpp` so its warnings are silenced without silencing the
loader. `.flac` goes through `dr_flac` (S11,
below). All three are vendored and the same on every platform. The compressed formats decode to 16-bit PCM (a FLAC deeper than 16 bits
decodes to 24-bit packed, see below) and take one or two channels, as the WAV
reader does. `LoadOgg` reads the whole file and decodes
it from memory, so a missing file, a file that is not Ogg, one cut short after
its first page and an Ogg stream that is not Vorbis (Opus, FLAC) each say which
they are. The limits are stb_vorbis's: a chained file decodes only its first
stream, floor-0 files from before 2004 are refused, and a file damaged part way
through its audio decodes as far as it goes and succeeds, because stb_vorbis
reports only that the data ended. Decoding either format is real work rather
than a copy, so the first-play hitch described next is larger for them: a game
with long Ogg or MP3 clips calls `AudioEngine::LoadClip` for them before it
plays them.

`LoadMp3` reads the file whole, as `LoadOgg` does, and hands the
bytes to `detail::DecodeMp3` (`Mp3Decode.cpp`, internal), which drives `dr_mp3` —
the second vendored codec, one public-domain / MIT-0 header in
`third_party/dr_libs/`, compiled once in `DrMp3Implementation.cpp` on the same
terms as `stb_vorbis`. It does so on every platform, Windows included, so an MP3
is the same clip everywhere. That the clip is then heard is the audio backend's
business, as for any clip.

What has been run: the decoder and the whole test suite on Linux (GCC 13);
`test_audio`, its directory mode and a fuzz of damaged streams again under ASan
and UBSan, the rest of the suite not; and a game's 46 files through it there. For
Android only the NDK compiler's syntax check has been run, for macOS and iOS
nothing has been built with it, and dr_mp3's NEON path has never executed. On
Windows, `test_audio` also decodes the same bytes through Media Foundation
(`LoadMp3System`) and compares them, and its `--mp3-dir <folder>` mode does that
over a folder of a game's own files.

Its limits: one or two channels and 8 to 48 kHz; a format that changes part way
through is refused (a stretch of another
format shorter than about eleven frames never gets that far: dr_mp3
resynchronises past it and the clip simply lacks it); a file past `INT_MAX`
bytes is refused, because dr_mp3 counts them in an `int`; and so is a stream that
decodes to more than 256 MiB. That last is a number because an MP3 can be far
larger decoded than it is on disk (48 times, at 32 kbit/s and 48 kHz stereo), so
the limit cannot be whatever the file claims. Nothing the stream says about its own
length is believed: the Xing frame count steers dr_mp3's trimming, but the output
is grown from what is actually decoded and never allocated past the cap.
A file that is cut short or damaged part way through decodes as far as it can be
followed and succeeds, as an Ogg file does; what is refused is a file that is not
MPEG audio at all, an empty one, and one that decodes past the cap.

`LoadFlac` (S11) does the same with `dr_flac`: the third vendored codec, one
public-domain / MIT-0 header in `third_party/dr_libs/`, compiled once in
`DrFlacImplementation.cpp` (with `DR_FLAC_NO_STDIO` and `DR_FLAC_NO_OGG`, so FLAC
inside Ogg is not read) and driven by `detail::DecodeFlac` (`FlacDecode.cpp`,
internal). It reads 4096 frames at a time through `drflac_read_pcm_frames_s32`: a
stream of 16 bits or fewer becomes 16-bit PCM, a deeper one 24-bit packed PCM (the
low bits of a 32-bit stream are dropped), one or two channels, any rate above zero.
More than two channels are refused by name. The decoded size is capped at 256 MiB
as the MP3's is, and nothing the header says about the total number of samples is
believed: the output is grown from what decodes. A stream cut short decodes as far
as whole frames go and succeeds; one with no whole frame at all is refused as
having no audio. An ID3v2 tag in front of the stream is skipped by `DecodeFlac`
itself, because dr_flac's own skip fails on a seekable stream (measured: it seeks to
an absolute offset of the metadata that the tag has moved). A file that is not a
FLAC says so. dr_flac adds signed integers that a damaged stream makes overflow, which
upstream tolerates on clang only, so its translation unit is compiled with `-fwrapv`
(a sanitizer build would otherwise fail on a damaged file). The same rule holds for
a game's own copy as for dr_mp3's: the plain C `drflac_*` symbols are in
`SupersonicCore`.

**Loop points in the file (S11).** A clip may carry the loop its author set: a WAV's
`smpl` chunk (the first loop only, forward type only, the end read as inclusive, so
one past it; the play count is ignored) and an Ogg's `LOOPSTART` and `LOOPLENGTH`
comment tags (decimal digits only, `LOOPLENGTH` absent meaning to the end; `LOOPEND`
is not read). They land in `AudioClip::loopStartFrame` and `loopEndFrame`, in source
frames, and are kept only when they fit: an end past the clip, an end at or before
the start, or a loop covering the whole clip is no loop, never a clamp.
`AudioMixer::Add` gives a voice that loops the clip's own loop, and a voice that does
not loop plays to the end; `SetLoopPointsSeconds` still overrides it and `(0, 0)` means
the whole clip. `AudioClipInfo` carries the same two numbers, so that the ledger
(`AudioLedger`) loops a voice inside them exactly as the mixer does, and the ledger's
`Seek` on a looping voice past the end of the clip lands at the loop's end, as the
mixer's does.

A game that vendors its own copy of dr_mp3 meets this one at link time, because
`SupersonicCore` now defines the plain C `drmp3_*` symbols. Linked as a static
library (either order against the engine's), or as an object file placed before the
engine's archive, the two coexist; an object file placed AFTER the archive is a
"multiple definition of `drmp3_*`" error (GNU ld, measured against Penumbra's own
`dr_mp3.c`; MSVC's linker was not tried). Such a game can drop its copy when it
moves to an engine that has this one.

**Windows' own decoder.** `LoadMp3` went through Media Foundation on Windows
until step 8 of card S11; it is still there as `LoadMp3System`, which nothing in
the engine calls, for a game that needs the clip it used to get (hand it to
`AudioEngine::AddClip`). The two decoders do not trim the same way. Where a
stream carries a LAME header, dr_mp3 drops its Info frame and trims the
encoder's delay and padding, which gives a gapless loop its exact length. Media
Foundation's clip of the same stream comes out as if the header frame had been
played as a frame of silence and the delay and the padding kept: the test's
stereo 44.1 kHz stream is 15600 frames there and 13230 under dr_mp3, and its tone
starts 1729 samples later. For a stream with no header it comes out as if the
first 528 samples (the decoder's own delay) had been cut, which dr_mp3 does not
do. Measured over the 46 files of one game, none of which has a header: the same
rate and channels, every file 528 samples (12 ms at 44.1 kHz) shorter at the
front there, and otherwise the same waveform to 0.05% RMS error. These are
frame counts and alignments measured on Windows 11 Pro (10.0.26300), not read out
of Media Foundation, so the mechanism is inferred.

A clip is decoded whole into memory the first time something plays it, on the
game thread, inside `AudioSystem::Update`, so a long ambient track is a hitch on
the frame it starts, unless it is asked to stream (`AudioPlayParams::stream`,
below) or a level's `Prepare` decoded it ahead. Decode failures are
cached so a missing file is not reopened every frame — and that cache is never
cleared, so the inspector's *Retry Load*, which only clears the component's
`failedToLoad`, re-enters `LoadClip`, finds the cached empty clip, and sets the
flag straight back. In Edit mode it does not even do that, because
`AudioSystem::Update` only runs while playing: the red line vanishes on the
click and returns on the next frame that simulates.

**Positioning (S10).** The listener (`AudioSystem::FindListener`) is the first active, primary `AudioListenerComponent` whose entity
has a transform, read from its WORLD matrix AS IT IS AT THE CALL: audio runs before the frame's transform passes, so the resolved cache
(`TransformSystem::GetWorldMatrix`) is the previous frame's, and the pose is composed from the local transforms of the entity and its
ancestors instead (`currentWorldMatrix` in `AudioSystem.cpp`: the chain the pass composes, a cycle stopping where the pass stops it, a climb
capped at 256; an unparented entity is exactly its `TransformComponent::position`, and only an entity with a `WorldTransformComponent`
and no `TransformComponent` still reads the cache): position is column 3, right is the normalised column 0, forward is minus the normalised column 2, and a
zero-length axis is the default axis, so a listener of scale 3 or scale 0 pans like one of scale 1 and makes no NaN. With no listener
it is the primary camera (`FindPrimaryCamera`, which falls back to the first active camera; before S10 it was the first camera in
pool order whether or not it was primary), with the camera's own position and right axis, and with neither the origin looking
down -Z. `AudioListenerComponent::space` is `Spatial3D`, or `PlaneXY` / `PlaneXZ` for a 2D game: the depth axis is dropped from the
distance and the listener's right axis is projected onto the plane (an axis across the plane is the default axis), so a camera ten
units in front of a sprite plane hears a sprite at its own x and y at full volume.

`AudioSystem::ComputeSpatial(listener, sourcePosition, blend, rolloff, factor, reference, max)` is pure (no registry, no engine; the
voice a positional one-shot will own can call it too) and returns `{gain, pan}`. The attenuation is `Inverse` `ref / (ref + factor *
(d - ref))` (the old `ref / d` at factor 1), `Linear` `1 - factor * (d - ref) / (max - ref)`, `Logarithmic` `1 - ln(1 + factor * (d -
ref) / ref) / ln(max / ref)`, or `None`; all are 1 inside the reference distance, and ALL have a tail band: from `fadeStart =
max(ref, 0.9 * max)` the gain is also multiplied by `(max - d) / (max - fadeStart)`, so it is continuous there and exactly 0 at
`maxDistance` (the old curve was still 0.0375 a hair inside it and then 0, a click as a source walked out of range). `spatialBlend`
mixes the source's own volume with the attenuated one, `gain = 1 - blend + blend * attenuation`, and scales the pan, so 0 is a sound
heard the same everywhere (music, a UI click) and 1 is fully positional (the default, and what every scene authored before the field
existed is). The pan is the direction to the source dotted with the listener's right axis, as before. A source whose position is not
a number is silent, never a NaN handed to a voice. A source's position is its WORLD position as it is now (above), so one parented to a moving vehicle is
heard where it is, not at its offset, and a pooled one-shot that is placed and switched on in one frame starts at the volume and pan of
where it was placed, not of where it was parked. A range that ends before its reference distance (`maxDistance` above 0 and not above
`referenceDistance`) reads the reference as 0.9 of the maximum, so the falloff is inside the range and 0 at its end (it used to step
from full volume to 0), and no gain or pan is ever a NaN, for any mix of infinities and NaNs in the range, the factor or the distance. The volume is the source's own times that gain, and it is the first volume and pan the voice is
STARTED with; later updates ramp it (the voice core). Still reserved, not done: the forward axis is in the pose and nothing reads it
(cone attenuation, Doppler, occlusion and reverb zones are not in S10), and `deltaTime` feeds only the headless pump and the retry timer.

**Muffling (HK18).** Each voice has a one-pole low-pass, `y += a (x - y)` with `a = 1 - exp(-2 pi fc / fs)` at the mixer's OUTPUT rate, run
on the sample after interpolation and before the pan, one state per output channel. It is off until a cutoff is given (`AudioPlayParams::lowPassHz`,
`AudioEngine::SetVoiceLowPass`; 0, or at or past 0.45 of the rate, is off; below 20 Hz is 20 Hz), and a voice with none is not changed by a bit. A
new cutoff moves the coefficient over `kRampFrames` frames, indexed by the frame like every ramp, so block splits change nothing; a ramp advances
while a voice is silent, so it has landed when the voice is heard. A filter starts, and starts again after any frame at a gain of exactly zero (a
muted voice, a voice the cap silenced), with its state at the sample it finds; a state below 1e-20 is zero, so a decaying tail never sits in the
subnormals. A source's `lowPassAtMaxHz` closes the cutoff from 20 kHz at `referenceDistance` to that at `maxDistance`, linear in octaves along the
range the gain uses and scaled by `spatialBlend`, whatever `rolloff` says; `AudioSystem::Update` tells the voice only when the rule is (or was) set,
so a game's own cutoff on a source without it stays. There is no reverb and no send (the card's step 3 is not built).

Voice lifetime is tied to the entity, not to the sound. `AudioSystem::Attach`
stores the `AudioEngine*` in the registry context and connects
`on_destroy<AudioSourceComponent>`, which EnTT fires while the component is
still readable, so the hook can stop the voice it names. That covers
`registry.destroy()` and `registry.clear()` alike — scene loads and shutdown as
well as deleting one entity. Sources default to looping, so before this
existed, deleting an entity left an infinitely looping voice playing until the
process exited. The handle lives in the component as runtime state and is
deliberately not serialised; it means nothing in the next session. Teardown in
`~SupersonicApp` follows from the same rule — clear the registry, then
`Detach`, then destroy the engine, because the reverse closes the device with
voices still alive on it.

`AudioMixer` is the summing the ALSA path has to do for itself, with no
platform header in it, which is also what makes it testable without an audio
device. A voice is little more than a pointer to a clip, a fractional cursor
and a step — pitch and sample-rate conversion are the same operation, and a
fractional cursor is what stops every pitch being quantised to a ratio the
source rate happens to allow. Its semantics match the per-voice XAudio2 path the Windows backend had until S10, on purpose:
volume clamped to [0, 1], pitch as a frequency ratio clamped to [0.5, 2],
constant-power pan. Clamping happens after summing rather than per voice, so
two half-volume sounds can still add up to full scale; what that last clamp
cuts is counted (`AudioStats::clippedSamples`, `nanSamples` for what was not a
number and became silence, `peakBeforeClamp`) and said once in the log when the
engine goes away. The ALSA backend's
thread is not a job-system user: it is a `std::thread` paced by
`snd_pcm_writei` blocking until the device has room, and it recovers from
underruns but exits on an error `snd_pcm_recover` cannot fix, because spinning
on a dead device would peg a core forever. It, and the Windows feeder thread that
pulls from it the same way, are the only audio code the engine runs off the game thread
(AAudio's and CoreAudio's callbacks are the other two), and the mixer's mutex is what makes that safe.

**The voice core (S10).** Voices live in a vector in id order (ids only increase, so the float sum of the voices that are there is the
same whichever voices came and went in between; it is the order the survivors were ADDED in that the sum follows). A parameter change does not step: volume and the two side gains of the pan move linearly to
their new value over `AudioMixer::kRampFrames` = 128 OUTPUT frames, counted from the first frame rendered after the change and
indexed by the frame and never by the block, so the output is the same bits whether a backend asks for 512 frames at once or in seven
odd calls (the two exceptions are the cap's return of a held loop, which is given its slot at the end of a block, and a duck rule, which is decided once a block, both below); a retarget in mid-ramp restarts from the value reached, pitch is not ramped, and a voice that has not been mixed yet (or a
mixer that has rendered nothing, for a group) takes its first value at once. Sixteen linear group gains (`AudioGroups`: Master,
Music, Sfx, Ui, Voice, Ambient, ten more named by `DefineGroup`) ramp the same way; a voice is heard at its volume times its
group's gain times Master's, and with every gain 1.0 and nothing ramping a single voice is the old arithmetic operation for
operation (`-ffp-contract=off` is what makes that a claim about bits). A one-shot is marked finished in the block that renders its
last frame, so a clip of N frames at step 1.0 is over after exactly N. A voice whose gain is exactly zero with nothing ramping is
virtual for that block: not sampled, but its cursor advances every frame by the same step and the same wrap-or-finish test, so it is
where an audible twin is. What `Add` fixed can be edited while the voice plays (`AudioMixer::SetVoiceMode`, which `AudioSystem::Update`
calls every frame for a live component source through `AudioEngine::SetVoiceMode`, so an Inspector edit of Looping, Group or Priority
reaches the voice that is playing): loop and priority apply at once, and a group change is a `kRampFrames` crossfade from the old
group's gain to the new one's, at once for a voice that has not been heard. None of it is in the state hash or the replay: audio is presentation, and the headless engine is what
makes every one of these a counted check.

**The voice cap (S10).** At most `MaxVoices()` (64 by default, 1 to 256) voices are AUDIBLE, and no more than 256 exist, silent ones
counted (a finished one-shot waiting for its reap is not a voice for the ceiling). "Audible" is not finished, not held by the
cap, and a gain (volume times group times Master, as targets) above zero: a voice that is silent when added needs no slot, and
one made audible later is not taken from, so the audible count can pass the cap for a while, on purpose (no rebalancing, so no
thrash). A newcomer that finds the cap full competes with the LOWEST-RANKED audible voice (lowest priority, then quietest,
then oldest): it takes the place only if that voice has a lower priority, or an equal one at a loudness not greater than its
own; otherwise it is the one left out. A one-shot that loses is removed (a victim fades out over `kRampFrames` frames, under
its replacement, and is invisible to every call from the moment it is taken) or refused (`kInvalidVoice`, status `Refused`);
a LOOP never dies of it - it fades to silence and becomes a virtual voice that steps through its clip frame by frame like any
silent voice, `AudioPlayStatus::Virtualised` for a newcomer - and comes back, best rank first, at the end of the block in which
a slot frees (a finished one-shot, a `Remove`, a larger cap, a group taken to zero, a held voice whose own gain came back from
zero). The decisions are made when a voice is added and at block boundaries, so they depend on the calls made and the blocks
rendered and on nothing else (the mixer reads no clock): with a loop held, WHICH FRAME it starts coming back at is the block's, so
with no duck rule set the one thing that depends on how a run is split into blocks is a held loop's return (`test_mixer` pins it, and
pins that nothing else does).
On a tie the oldest voice is the one taken from and, among held loops, the best-ranked and then the oldest is the one that comes back. `AudioEngine::Play` reports why in an `AudioPlayStatus`; the legacy
four-argument `Play` is priority 128, 192 for a loop. `AudioSystem::Update` reads the status: a refused looping source retries
after 0.25 s, a refused or stolen one-shot source is over, and only `NoDevice` and `ClipUnavailable` set `failedToLoad`. `GetStats()` says what the cap
did: `voices` (not finished, not fading), `virtualVoices`, `peakVoices`, `stolen`, `refused`, `virtualised`, and `fading`, the stolen one-shots still in the mixer
(out of reach of every other call, so this is the one place a stolen voice that was never swept out can be seen: it is 0 a block after the fade ends, and a
number that does not fall back is a leak).

**Ducking and the limiter (HK17).** Both are the mixer's, both are off until asked for, and with neither the output is bit for bit
what it was (the `default` checksum of `tools/bench/audio_bench.cpp`, held by `tools/check.sh bench`). Neither is on the audio ledger or in the
state hash, and a scene load keeps them: they are engine configuration.

- *A duck rule* (`AudioEngine::SetDuck`, up to four: `AudioDuckRule` is a sidechain group, a target group, a depth, an attack, a hold and
  a release) turns the target down while any voice of the sidechain is sounding: not finished, not taken or held by the cap, not paused,
  above volume 0.001 (a fade's target counts) in a group whose gain is not zero. It is presence and not loudness (no sidechain
  envelope). The factor is a ramp of its own beside the group's gain, so `GetGroupGain` still answers the game's number; a rule on Master
  ducks everything; two rules on one target take the deeper. It is decided ONCE A BLOCK, at the top of `Mix` and before any voice: a voice
  can only be added between blocks, so a line that starts at once ducks from its first frame, a delayed one from the start of the block
  that holds its first frame (up to one block early, never late), and the hold is counted from the start of the first block that found the
  sidechain silent (so up to a block late).
- *The master limiter* (`AudioEngine::SetLimiter`, `AudioLimiterSettings`) sits between the sum of the voices and the clamp. A NaN
  becomes silence first, then a frame whose loudest channel is past the ceiling turns ALL its channels down by one gain, at once (no
  look-ahead, so no latency), and the gain climbs back by `1 / releaseFrames` a frame, frame by frame (no block size enters it), to
  exactly 1.0. It runs on through silence and after it is switched off until it is back at 1.0. It counts `limitedFrames` and
  `maxReductionDb`. An instant attack flattens the first rising flank of an over as a cut would; after that only the frames near each
  peak are flat (fewer the higher the tone). It turns the whole mix down, not the loud voice.

**The audio ledger and the two clocks (S11).** The rule: NOTHING FROM THE AUDIO DEVICE MAY REACH A SIMULATION RESULT. A device pulls its
blocks when it likes, so "is that voice still playing" read from `AudioEngine::IsVoicePlaying`, a voice id, a position or a polled event is
a fact about the machine, and a tick that branches on it is a replay that stops reproducing on the machine with another sound card, another
buffer size, or none (the third place this engine has put an input channel on the tick: the input versions 11 to 13 were the first two). Frame-side
code - `AudioSystem::Update`, a layer's `OnUpdate`, the editor - may read all of it. Code that runs IN A TICK (a script through the ABI's audio
block, a layer's `OnFixedUpdate`) goes through `AudioLedger` (`core/AudioLedger.hpp`), which lives in `registry.ctx()`, is made by `AudioLedger::For`
on the first command and never at start-up, and answers from the tick clock and a clip's length:

- A handle (`AudioHandle`, 0 is none) is a plain counter from 1; `Play`, `PlayAt` (a world position: heard from there each frame by the
  listener, as a footstep is, with no entity made and so nothing for the hash's entity walk to see), `Stop` (with a fade), `SetVolume` (over a time),
  `SetPitch`, `Pause`, `Seek` and `SetGroupVolume` change an entry; `IsPlaying` and `WasFinished` read it. `WasFinished` is a one-tick EDGE (true from
  the tick that finished the entry until the next ledger tick, which retires it), like `wasPressed` since input version 11. A handle that is 0, unknown,
  already retired or finished is inert, and a call repeated every tick (the same pause, the same fade target) changes nothing.
- `AudioLedger::Tick`, once per tick at the tick's `commands` step, after the layers and the scripts and before the next tick reads anything, advances
  every entry in DOUBLE arithmetic with no libm: `elapsed += clipRate * pitch * dt` for an unpaused entry past its start delay, a loop wraps by
  bounded repeated subtraction (never `fmod`), pitch is clamped to [0.5, 2] with a NaN read as 1 exactly as the mixer does (the constants are the
  mixer's, public), a fade moves the volume a tick at a time and lands exactly on its target, and an entry is finished in the tick its elapsed
  frames reach the clip's length, or its stop-fade has run out, or it was stopped with no fade. So a command issued in tick T is first advanced at the end
  of T, and a sound that ends is visible to scripts in T+1. The `dt` is the one the scripts are given, and a HELD tick (a world hold, `TimeControl`)
  does not advance the ledger, as it does not run the scripts or advance the world's seconds. A registry with no ledger is one lookup.
- The clip's length is not the engine's to say. `AudioClipInfo` (`core/AudioClipInfo.hpp`) is a process-wide, mutex-guarded cache of three numbers a
  name (`frames`, `sampleRate`, `channels`), filled by `AudioEngine::AddClip` (TOLD: a clip a game made, which an unload or a reload of the engine's does not drop) and `LoadClip` (DECODED: dropped by `UnloadClip` and `AudioSystem::ReloadClip`, which look at the file again),
  by a game's own `Remember`, and on a miss by decoding the file through `AudioClip::Load`, the code playback uses, so the
  length is the voice's by construction, on every platform: each format has one decoder, the engine's own (an MP3 is dr_mp3's everywhere, card S11 step 8),
  so a recording that played a sound through the ledger reproduces on another platform. A file that
  cannot be decoded is defined as ZERO frames, and the failure is cached (and said, once per name, in a warning that names the file and why): the entry is finished in the tick it starts,
  a handle was still minted, and the answer is the same on every run of a machine whose file is as it was (`Forget` makes the next ask look at the file again).
  `AudioLedger::Warm(path)` pays for a first decode at a scene load and not in a tick; it cannot change an answer.
- THE HASH. `StateHash::Compute` folds the ledger in a guarded block of its own, after the random service and before the registered contributors, only while
  `Active()` (a command has been issued since the last reset, or a group volume is off its default). It is NOT a registered contributor: a contributor
  moves every hash because the total and the count are mixed whenever the list is non-empty, so one registered at start-up would have moved tick zero of
  every recording of every game. It folds the handle counter, every entry's whole logical state (summed per entry, so no order is state) and the group
  volumes; everything in it was written by a tick, so a replay that issued a different `SetPitch`, `Seek` or fade differs before the sound ends. Never in
  it: engine voice ids, mixer cursors, events, the device. A registry that never played through the ledger hashes exactly as before, which is why no
  `kCanonical`, replay checkpoint or corpus line moved. **A new readable value on the ledger must also be folded**: `FoldInto` is where. A field added to `AudioLedger::Entry` breaks the build
  (a `static_assert` on `sizeof(Entry)` beside `FoldInto`, on the 64-bit targets; it names what to do), and the two every-field cases in `test_audiotransport` fail for a field they were
  given and the fold does not see.
- RESETS (the counter back to 1, the entries dropped, the engine's voices stopped AT ONCE when an engine is attached to the registry and by the next
  `AudioSystem::Update` for one that was only handed to it, a group gain the ledger set given back to the gain the game had): `PlayMode::Play`, a scene load (`SceneSerializer`, which `PlayMode::Stop` and the startup scene go through, beside `RandomService::ResetStreams`),
  `RecordingSession::SetUp` and `TimeTravelDebugger::RestoreFrame` (a rewind undoes ticks, and the entries were made by them). A ledger that does not exist is
  not made by a reset. A loop a script forgot to stop does not outlive the scene.
- THE ENGINE'S HALF is presentation, queued by the commands and drained once per frame by `AudioSystem::Update` (after the component pass, before the
  reap): each command becomes the engine call of the same name, mapping a handle to the voice it made (a `FadeVoice`, a `StopVoiceWithFade`, a seek, a pause
  and so on), a positional voice's gain and pan are `ComputeSpatial` with the defaults of an `AudioSourceComponent` each frame (its volume changes are
  ramped sets and its fade-in is not heard as a fade, so the distance can move it), and a voice the device finished is forgotten. A play the engine refuses
  (no device, no file, the voice cap) is still a sound the ledger says is playing. The queue is bounded (8192 commands, the rest counted and dropped from the
  engine's half only, with one warning per session), the length service says once when it holds more than 4096 names (it keeps one for every path asked,
  and never lets a name go but by `Forget`), and 256 live entries is the ledger's cap (one warning; `Play` then returns 0 until some end).

**THE TWO CLOCKS.** The ledger is the truth for the simulation and the mixer is the truth for the ear. They agree to within a device buffer plus a decoder's
latency, and disagree more across a world hold (the voice goes on sounding while the held ticks do not advance the ledger), a sound the cap refused, and a
device that stalls. By design: nothing may be lip-synced to the ledger, and nothing in a tick may be read from the mixer.

**Streaming (HK19).** A long track need not be decoded whole. `AudioPlayParams::stream` (or `AudioClipInfo::Declare(name, true)`, which also has the
ledger measure the name from its headers) makes `AudioEngine::Play` read an Ogg, MP3 or FLAC a piece at a time (`core/AudioStream.hpp`): the file stays
in memory compressed, and a ring holds two seconds of it decoded, 4,096 frames at a time, in PLAY ORDER, a loop unrolled into it. The decoder calls are
the whole decode's, so at pitch 1, with loop points on whole frames, a stream voice gives the whole clip's samples exactly; at any other pitch only a
loop's seam differs (a stream interpolates its last frame toward the loop's first). Loop points of a stream are whole frames: one set in seconds is
rounded to the nearest, where a whole clip keeps the fraction, so a loop point between two frames gives other samples from the first wrap on. A .wav, a name already held whole and a file whose length
cannot be settled are played whole, the last saying so in the log. A streamed track is not in the clip cache: `HasClip`, `UnloadClip` and `AudioStats::clipCount` do not see it.
An MP3 is moved by decoding forward to the frame (from the start when going back), which costs about a quarter of a second five minutes in: a `Play`
with a late start offset pays it on the calling thread (less than decoding the file whole would), and a move or a loop change on a device is silent
that long.

TWO SCHEDULERS decode, one per engine. A device engine has ONE thread of its own (`AudioStreamWorker`, not a job of the JobSystem, whose workers a long
frame can starve), started with the first stream and joined at shutdown, which tops up every ring a chunk at a time and sleeps 10 ms when all are full.
A headless engine decodes on the thread that pumps it, on the spot, so a capture is the same every run (`AudioEngineOptions::streamWorker` gives it the
thread, for a test). The audio thread takes no lock the decoder holds: the ring's two ends are atomics and a move is a request written under a sequence
number. A block that finds nothing decoded is silence for that voice, which holds its place and its fades, and is counted
(`AudioStats::streamUnderruns`), the refill after a play or a move excepted.

| Call on a stream voice | What the stream does |
|---|---|
| `Play` (offset, delay, fade-in) | decodes two chunks before the voice exists for the mixer |
| pause, volume, pitch, pan, group, fades, stop | nothing: the voice's own, as for a clip |
| loop wrap | nothing: a loop of ten seconds or less is decoded once and kept beside the ring (`AudioStreamConfig::loopKeepSeconds`), so going round it moves nothing; a longer one is moved back to behind the ring, ahead of time |
| `SeekVoice`, a loop flag or loop point change | the ring is thrown away and refilled: on a device, silence for the refill |
| silent or held by the voice cap | keeps decoding under it, so that it comes back where it would be |

THE LENGTH of a streamed voice is the file header's word for a FLAC (STREAMINFO; walking the file to check costs what decoding it does, and one that is
shorter than it says ends where it stops, with a log line) and otherwise what `AudioClip::ProbeLength` proves from the headers and frames without
decoding the audio, once per file for as long as the file is unchanged. A file it cannot prove is played whole. For an Ogg that includes one trimmed
or joined by stream copy (`ffmpeg -c copy`): its pages' positions are not what its packets decode to, and the probe counts the packets' block sizes to
see it. `ProbeLength` is also what the ledger
uses for a declared name, so what the simulation sees of a sound does not depend on whether it was streamed.

**The script block (ABI 14.9).** `SupersonicScriptAudio` (`ctx->audio`, the context's thirteenth pointer; `ScriptPluginApi.h`) is the ledger as a plugin sees it:
`play`, `playAt`, `stop`, `setVolume`, `setPitch`, `pause`, `seek`, `isPlaying`, `wasFinished` and `setGroupVolume`, with the block's `opaque` the registry. It adds to the ledger's own rules only the
translation of plain types (`ScriptEngine.cpp`, "The audio block"): a string is copied on entry and refused when null, empty or over 4096 bytes, a group that is none of the sixteen plays in Sfx, a
position that is not finite is refused, a block with no world behind it is inert, and the calls that name a handle (and both reads) use the ledger the registry has and never make one - only `play`,
`playAt` and `setGroupVolume` do, so a game that never plays carries none. A script keeps its handle in its per-entity state (`data->setState`), which a replay hashes and a hot reload keeps;
`plugins/sample_scripts` `AudioDemoScript` is the example, and `test_audiotransport` runs a script that restarts a sound on `wasFinished` with no engine, with a headless one and with odd blocks and
holds the hash after every tick equal. There is no audio event kind in the event queue: the edge of `wasFinished` is the answer a tick can use. The block gives a script no way to hear: nothing
reads the mixer, a voice id or a position, by design.

### 12. Navigation: a grid of integer costs, three questions it answers, and how a game puts it in the oracle (S24)

`core/NavGrid.hpp` is a grid of `uint16` costs (0 is a wall; the cap is 1,048,576 cells), searched in integers, and `core/NavSystem.hpp` is what stamps it from a world and draws it. A game OWNS the grid (it is not a component: nothing in either game here would read an authored one) and asks it three questions, none of which is a step of the tick: a game asks them from its own layer or script, in the tick's `layers` and `scripts` steps (section 8f), and the engine asks none.

**The cost is what is paid to LEAVE a cell.** A step costs `10` (straight) or `14` (diagonal) times the cost of the cell it leaves, so the start's own cost is paid and the goal's is not, and a route can cost one way what it does not cost back (a strip `. . . 5` costs 30 one way and 70 the other, a case of `test_nav`). `NavGrid::Build` has always charged it this way; the header used to say ENTER, and S24 fixed the words, not a number. A diagonal is refused when EITHER of the two orthogonal cells it passes between is a wall, so nothing cuts the seam between two walls or clips a corner.

**One field, or one path.** `Build(goals)` is a multi-source Dijkstra outward from every goal, so one search answers "which way from anywhere" for a whole army (`DistanceAt`, `FlowAt`). `FindPath(start, goal)` is an A\* for ONE unit: the same neighbours, the same corner rule (written again, so that the two are compared and not one with itself), the same step prices, a heuristic of the octile distance, which is admissible and consistent because every step costs at least its base. `Path::cost` is exactly `DistanceAt(start)` after `Build({goal})` and `test_nav` holds it on every pair of cells of nine hand-built grids and twelve seeded ones, re-walking every path with a walker of its own.

**The open list is an ordered map of buckets, not a heap**, for the reason the field search's queue is first in, first out: `std::priority_queue` says nothing about equal elements, and on a uniform grid equal costs are the ordinary case, so a heap would break the tie by how it happened to sift and two machines could walk two different, equally short, routes. The key is `(f, h)` (among equal f the cell nearer the goal), each bucket is first in, first out (among those, the one pushed first), and ONE entry is taken at a time because expanding a cell can push into a bucket that sorts before the one being drained. A cell is pushed only on a strictly better cost; a stale entry is skipped by comparing costs. f is a `uint64_t`, since g can sit at `kMaxDistance` (4,294,967,294, the largest number that is a distance); a step that would carry a total past it is refused and never wrapped, and a route that costs exactly `kMaxDistance` is found (both sides of that boundary are cases). `Path::expanded` and `generated` are what the search did, pinned on fixed scenes, so a heuristic that stopped helping shows as a number and not as a slow frame; milliseconds are printed and never asserted (a 1,024 by 1,024 open grid, corner to corner, expands 1,024 cells: about 6 ms measured on the cloud box). `PathBuffers` is the caller's scratch, forgotten by stamping each search with its own number, so a hundred searches over one grid allocate once and an answer never depends on what the scratch searched before; one search at a time per buffer.

**Line of sight is an exact integer supercover.** `LineOfSight(a, b)` walks the cells the closed segment between two cell middles touches, deciding the next cell by comparing `(2 ix + 1) * down` with `(2 iy + 1) * across` in 64 bits; equal is the segment passing through the lattice corner where four cells meet, and then both side cells are looked at as well as the one stepped into, so a line that only grazes a wall's corner is refused as the diagonal step there is. `test_nav` holds it to a brute-force segment-against-closed-square test over every pair and every single wall of a 7 by 7 grid (117,649 cases). It also answers a PRICE, the leave-cost of the digital line (one cell per step along the longer axis, the other axis rounded half UP, ten per straight step and fourteen per diagonal), which is the price of a path along it, exact for the neighbours and asymmetric like path costs.

**Smoothing is cost-aware, by the digital line's ruler.** `Smooth(cells)` keeps a subsequence with both ends. From each cell kept it takes the FARTHEST later cell it has line of sight to AND whose price is not more than the price of the stretch of path it replaces (prefix sums of the same ruler), so a shortcut is never dearer than the stretch it cuts out BY THAT RULER: the way round a pond of mud stays round it, and a puddle that is cheaper to cross than to walk round is crossed. The ruler is the DIGITAL line (one cell per step along the longer axis), not the segment a unit walks, so the segment can clip a dearer cell than the ruler visits: on a grid of 3 by 2 with one cell of 99, the path round it is `(0,0) (1,1) (2,1)` at 24, and `Smooth` takes the one hop `(0,0) (2,1)`, whose digital line also prices 24 while the segment spends a quarter of its length (about 0.56 of 2.24 cells) inside the cell of 99 (a case of `test_nav` pins it as the documented limit). It never touches a wall. A cost is a weight for the search and not a physical resistance, so the limit is small where mud is a few cells wide and larger where one dear cell sits on a diagonal: a game that must never cross a dear cell stamps it as a wall for that unit, or smooths less (`FindRoute` returns `cells` beside `smoothed`). Decisions are integers; the result is idempotent and its price, by the ruler, is never above the input's cost. A list that is not a path (a cell outside the grid or on a wall, two cells or fewer) is returned as it came, and a path with a GAP in it (two listed cells that are not neighbours, which `FindPath` never returns) keeps each hop it could not shorten as it was given, sight or none: the line-of-sight guarantee is for the hops `Smooth` makes. Its work is a line of sight for each later cell from each cell kept, so it is cheap where a path collapses in a few hops (open ground) and grows between the square and the cube of the length where almost nothing is dropped: a winding road of cost 1 through mud of 6,000 measured 2.0 ms at 568 cells, 8.0 ms at 1,072, 36.5 ms at 2,080 and 204 ms at 4,096 on the cloud box (a reviewer's 32,513-cell road took 20.6 seconds); paths of tens to a few hundred cells are not a cost, and a path of thousands is smoothed in pieces or not at all. `NavBounds::CellCenters` places the cells, and `NavSystem::FindRoute` is the whole pipeline from a world position to a world position (`NavRoute`: the cells, the smoothed cells, the waypoints, the cost and the search's counts; the first and last waypoints are the middles of the end cells, not the positions asked for, and a position outside the grid is not found).

**What the stamp can be asked.** `NavSystem::StampColliders` blocks the cells under non-trigger boxes, spheres and triangle meshes (below) and skips switched-off entities. Its fourth parameter, `NavStampOptions` (defaulted, so a call stamps exactly as before and a test holds the grid's hash), adds: a `layerMask` (a collider counts when its layer shares a bit with it; ALL ONES is no filter at all, so a collider on layer 0 is stamped by the default, and zero stamps nothing); a height window `(minHeight, maxHeight)` along the axis the grid does not lie in (y for XZ, z for XY), an OPEN interval, so a floor whose top face is the window's floor and a bridge whose underside is its ceiling do not block the road they share cells with (the bounds default to infinity and an infinite bound is not compared at all, so even a collider whose own height is infinite is stamped by the default, as it was by the call that read no height; NaN excludes nothing, because every comparison with it is false); `capsules` (the box round the capsule, off by default because a capsule is usually a unit); and `hulls`, a `ConvexHullCache*` the CALLER owns (the stamp takes a const registry and the cache needs a mutable one), each hull stamped as the box round its world-transformed bounds, from its own source or else the entity's mesh. Triggers stay skipped for every shape. A triangle-mesh collider (`MeshColliderComponent`, unless its entity has another collider, which is what the solver then collides) is read by `StampColliders` triangle by triangle, under the same layer mask, height window (each face is cut to the window) and activation rules. A mesh is a surface, so two rules are its own. A triangle that is ground, facing up (either way when double-sided) with a rise over run of at most `meshSlopeLimitThousandths` (1036, which is 46 degrees, so an exact 45 degree tile is ground), never blocks. Every other triangle blocks each cell its footprint crosses, cells being `[x, x + 1)` in cell units (a vertex within a thousandth of a cell of a line counts as on it, since a turned mesh's coordinates come out a rounding off), so a wall on a grid line blocks one column and two cells that touch a diagonal wall only at a corner stay open. What follows from that: a closed mesh wider than two cells leaves enclosed cells open (no path reaches them) unless a face that is not ground spans them, and a flat up-facing surface at head height does not block (its sides do). `StampHeightfields` does not read meshes. The mesh comes from the registry's `MeshColliderCache`.

**Putting the grid in the oracle.** A wall written on one tick in a recording and on another in its replay changes no component and moves no body, so a replay can reproduce itself while the map is not the map that was recorded. `NavSystem::Publish(registry, name, &grid)` names a grid in the registry's context (a pointer, never an owner, so the game unpublishes before the grid goes), and `NavSystem::RegisterContributor(name)` registers a `StateHash` contributor of that name which folds `NavGrid::Hash()` (every cost, the goals, and whether the field is still current) into every hash from then on. Registering one changes every hash the game makes (the count of contributors is part of it), so a game registers it for the runs it records and the runs it replays; **the engine registers nothing, so every recording, checkpoint and corpus trace is what it was.** `test_determinism` runs a unit along a smoothed route that a wall written at tick 40 changes: without the contributor two runs that differ by a wall far from the route hash alike for all 120 ticks, with it they first differ at tick 40, and a wall ON the route is seen by the registry alone only at tick 54, when the unit's step changes; `test_replay` does the same through the real `RecordingSession` (`Replay diverged at tick 60`). The paths of 240 seeded searches are pinned as three hashes: one over the integers (the paths, the smoothed cells, the costs, the counts), and two over the waypoints' float bits, kept apart from it so that a float difference between two machines cannot hide in the integer one. The first of the two floats is off an origin and a cell size that are exact in binary (`-3.5, 0.25, 12.25` and `0.75`), which holds the rule and the layout and is the same whatever a compiler does with a multiply and an add; the second is off ones that are not (`-3.3, 0.7, 12.1` and `0.1`), which holds the rounding and is the one a build that fuses them moves (`0x2c298dbb6ba3e4a8`, and `0x7e8a9efa5b907cd1` under g++ -O3 -march=haswell -ffp-contract=fast, which `SupersonicCore` never uses). All three were reproduced by [docs/planning/2026-12-21-s24-mutants/tools/nav_reference.py](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-12-21-s24-mutants/tools/nav_reference.py), an independent implementation in Python that rounds each float operation itself.

**What it does not do.** `FindPath` has no budget, there is no incremental repair of a field or a path, and hierarchical pathing is not here. What a search costs depends on the ask: a path that is mostly straight over open ground is cheap (a 1,024 by 1,024 open grid, corner to corner, expands 1,024 cells of 1,048,576 in 0.4 to 1.9 ms on the cloud box), but a goal that nothing reaches floods every cell that CAN be reached before it says so (the same grid with the goal walled in expands 1,048,572 cells and generates 2,094,076, 239 to 277 ms on the cloud box), and `FindPath` has no limit to stop it: a game that cannot tell whether a goal is reachable should not ask for it more than a few times a tick on a large grid. `NavGrid::Hash` is one pass over the grid (about 2.5 ms for a million cells on the cloud box), which the oracle pays on every hash a game registers the contributor for. The price of a shortcut is the digital line's, so ground a segment only grazes is priced as the line prices it and not by area crossed (the guarantee is on that price, a wall is never touched, and a segment can clip a dearer cell than the line visits: see Smoothing above). Strict line of sight refuses a shortcut a unit with no width could take, which is the corner rule's own strictness. The floats are in `NavBounds` and the stamp's boxes only (`SupersonicCore` compiles with FP contraction off); the search, the sight, the pricing and the smoothing are integers end to end. The pinned path hashes were measured on GCC 13.3 and Clang 18 and are equal; an MSVC build and a second CPU are the hand-off's ([docs/planning/2026-12-21-s24-local-handoff.md](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-12-21-s24-local-handoff.md)).

### 12b. Many fields over one map: a cost map, a search a budget at a time, and a direction (HS3)

`NavGrid` holds one field. A game with a dozen move orders under way asks `core/FlowFieldCache.hpp` instead: the costs are a `NavCostMap` (`core/NavCostMap.hpp`: cost, a change counter and a content digest that is a 64-bit sum over the cells kept up to date per write, so asking costs nothing), which `NavGrid` stores its own costs in and hands out as `CostMap()`, and `NavSystem::StampColliders` writes feed both. A field is a `FlowField` (`core/FlowField.hpp`) over a FROZEN copy of a map (fields built from one version share one copy).

**The queue is a radix heap** (33 buckets by the highest bit in which a key differs from the last taken; equal keys leave in push order). It needs no window sized by the dearest step, which is why the Dial array was dropped and the old map of buckets kept until now; measured on 512 by 512 it is never much behind a Dial array and ahead of both on wide costs. Distances are unique, so changing the queue moved no pinned value; `NavGrid::Build` runs the same search to the end.

**A field is visible whole or not at all.** `Step(maxCells)` settles at most that many cells and a field that is not complete reads unreachable everywhere, so what a unit does never depends on how far a budget got. The budget is a number the game sets and never a time, so the tick a field completes on is a function of the requests and the budget.

**The cache.** A key is the goal set (sorted, without repeats) and an opaque `agentClass` for units that see a different map (HS4 will give each size class its own). Per key: the newest complete field and at most one build. A request on a changed map returns the old field marked not current and queues a build; a build nobody started takes the newest costs; a started one FINISHES ON THE COSTS IT BEGAN WITH, so a map that changes every tick cannot starve it; a map changed back cancels the rebuild; a map of another size drops the old fields. `Step` spends the budget on the started build first and then by (tick queued, key), so the order of requests within a tick does not matter. Eviction happens at the start of `Step`, the least recently requested first and never one requested in the latest tick seen, so the capacity (default 16) is a soft cap. A field handed out is a `shared_ptr` and stays readable after it is replaced or evicted. The cache is in no scene snapshot and no save: after a restore a game calls `Clear()` and asks again, and the fields arrive over the following ticks, which is not what the run that was saved saw.

**Gliding.** `FlowDirection(x, y)` is a unit vector in cell axes down the gradient of the distances (a 3 by 3 Sobel difference in integers, a neighbour that cannot be entered counting as the cell itself), with two rules that keep it from leading anywhere wrong. A component toward a straight neighbour that cannot be entered is dropped. And the answer stands only if every cell a unit could cross into by it from ANYWHERE in the cell (the side cells ahead and the diagonal one) is enterable and strictly closer, else it is the eight-way step if that holds, else the closest straight neighbour. A unit reads the direction of the cell it is in and is at its middle only when it starts there: judged from the middle alone, two neighbours could point into their common edge and hold a unit on it for good, and a unit could leave a cell past a wall's corner. So a unit that takes the direction of its cell, from any place in any reachable cell, in steps shorter than a cell, enters no wall and arrives (`test_flowfield` checks over every cell of 810 fields that no chain of crossings comes round). One cell has no safe step: where mud on both sides leaves only a diagonal down, a unit can clip a side cell, so those two cells' directions are held to lead below the diagonal cell's distance. The price is less gliding beside walls and mud (on 48 by 48 maps with a fifth walls, 41% of cells glide and not 54%; with mud on a quarter of the open cells too, 27% and not 47%; on open ground, 94% as before). The one floating-point step is `(gx, gy) / sqrt(gx*gx + gy*gy)` in `double`; `NavBounds::Direction` turns it into a world vector on either plane. It follows the field's own angle and not a straight line to the goal: with ten and fourteen as steps, "mostly east" on open ground reads 21.8 degrees.

**In the oracle.** `NavSystem::PublishCostMap` and `PublishFlowFields` sit beside `Publish`, and the contributor of a name folds whatever is published under it (the grid, then the map's `Hash` of size, content and change count, then the cache's `Hash` of its keys, ticks and build progress). A name with only a grid folds what it folded.

**Cost.** A whole field is about 2 to 4 ms at 256 by 256, 10 to 22 ms at 512 by 512 and 42 to 80 ms at 1,024 by 1,024 on the cloud box with another build running (`tools/bench/flowfield_bench.cpp`); 2,000 cells a step is under 1 ms a step. A direction is some tens of nanoseconds (about twice what it was when it was judged from the middle alone). The budget bounds the search and not the tick: a `Request` walks no cells but copies the map once a tick when it has changed (for every key of its class, whatever their number), and the `Step` that first comes to a build begins its search, one walk of the map (`Begun()` counts them). So a map that changes every tick costs one copy a tick however many builds wait: 16 goal sets on 512 by 512 with a cell changed each tick took 0.04 ms a tick of requests (0.14 ms on 1,024 by 1,024) on the cloud box, where beginning every waiting search in `Request` took 0.81 and 3.8 ms. Nothing is threaded: fields are independent, so building them on workers is possible later without changing what they are.

### 12c. What a map is made of: sizes, buildings, terrain and placement (HS4)

Four things that write walls into a map or read one, none of which changes how a map is searched.

**Size classes** (`core/NavClearance.hpp`). A class is a radius in cells and a unit of it needs `2r + 1` cells across. `NavWallDistances` is a two-pass chamfer transform in the search's own integers (10 and 14), the outside of the map counted as wall, and `NavClearance::Map(base, r)` is the map with every cell no farther than `10r + 4` from a wall turned into a wall: at radius 1 the 3 by 3 block, at every radius the passage rule, and a corner rounded by a few parts in a hundred. An open cell keeps its own cost, so mud under a big unit's edge does not slow it. The class maps are cached per radius and remade when the base's content changes (one transform for all of them), and the radius is the `agentClass` a `FlowFieldCache` is asked with, so a change a class cannot see leaves its field current. A goal too close to a wall for the class is a wall in its map: aim at `NavNearestFree` of it.

**Placement.** `NavCanPlace(map, footprint)` and `NavClearance::CanPlace` (the same on a class's map, so it keeps a margin), and `NavNearestFree(map, from, out, maxRing)`, the open cell first in a fixed spiral: rings of growing Chebyshev distance, within a ring the cells nearest the middle of a side first, then row by row. Free is not reachable.

**Obstacles** (`core/NavObstacles.hpp`). A value the game owns beside a grid: `Stamp` blocks a footprint and counts it, keeping each covered cell's cost, `Unstamp` of exactly that footprint puts the cost back where no other covers the cell, and both list the cells whose cost changed in index order. A cost write bumps the map's version, so a `FlowFieldCache` rebuilds under its budget: no field is repaired in place. The static world is written first; a write under a standing obstacle is lost when it leaves. `NavSystem::PublishObstacles` folds `NavObstacles::Hash` (footprints and what is under them) after the cache; an unpublished name folds what it did.

**Terrain.** `NavSystem::StampHeightfield` blocks cells over ground steeper than a slope limit (rise over run in thousandths) or below a water level (millimetres). The terrain is placed as the solver places it and must be upright; heights are quantised to millimetres and a triangle is judged by its gradient in integers (`gx^2 + gz^2` against the limit). Unless the caller names `samplesPerCell`, a nav cell wholly on the terrain is judged by the triangles the solver collides that share some of it (each clipped to the cell, so no offset or turn of the grid hides a sample); a cell only partly on it, and every cell under a named `samplesPerCell`, is read in k x k squares cut like terrain cells, of which the whole ones on the terrain are judged, and a sample between their corners can be stepped over there. `StampHeightfields` walks the registry's terrains, as the solver would collide them. It only blocks, so it goes before the obstacles.

The determinism rule is the grid's: integers once past the heightfield read, no unordered container, no sort of a partial order, no clock. None of this is in a tick by itself; a game calls it, and what it writes is in the grid and, when published, in the oracle.

---

### 12d. Units that move over the grid: agents and steering (HS5)

`NavAgentComponent` (`core/NavAgentSystem.hpp`) is a unit the engine moves itself: no Rigid Body, no physics. It is authored as a radius, a top speed, an acceleration and a turn rate (0 is no limit), an arrive radius, a stuck time (0 is never), a size class (the grid eroded by that radius in cells, `NavClearance`) and three flags (turn to face the way it goes, stand on the terrain, arrive in a crowd). Its running state (orders, velocity, heading, path, progress) is in the state hash and the runtime checkpoint and not in a scene or a gameplay save. A restored run continues bit for bit for direct and path orders and for a crowd (which holds nothing between ticks); a `FlowTo` order does so only when the game, after the restore, clears its `FlowFieldCache` (not saved) and builds the fields again before the first tick, since a unit with no field waits. `core/Steering.hpp` holds the pure functions under it (seek, arrive, flee, pursue, wander, separate, limit).

**Who calls it.** A game, from a layer's `OnFixedUpdate`, with a `NavAgentWorld` it owns (the grid's `NavBounds`, the `NavGrid`, the class maps and a `FlowFieldCache`); nothing in the engine does, so no tick step is new. After `NavAgentSystem::Update` the game calls the cache's `Step`. Units are gathered in stable-id order, every step is worked out from the state as the tick began, and only then are positions and state written. Skipped: a switched-off unit, one with a parent, one with a non-kinematic Rigid Body, one whose position is not finite, and one its path follower moves (below).

**Beside a path follower.** A unit with both a `NavAgentComponent` and a `PathFollowerComponent` (7v) has two writers of one position, the follower in the tick's `physics` step and this system wherever the game calls it, so one gives way. While the follower has a path (`PathFollowerSystem::PathOf` is not empty: its route, or the spline it names), finished or still included, since it writes the position every tick, `NavAgentSystem::Update` leaves the unit alone. Its orders are accepted and kept, its running state and position are not touched, it is not in the crowd (the others do not avoid it) and does not count as arrived at a point, and while an order waits a warning says so, once per unit and scene. A follower with no path moves nothing and takes nothing; remove the component, or clear its route and spline, and the unit carries its order out from where it stands. Which system the tick runs first does not matter.

**Orders.** `MoveTo` (a point), `FollowPath` (a list of places: `NavSystem::FindRoute`'s `waypoints` are one), `FlowTo` (down the field of a crowd's goal cell, one request a tick for each cell and size class; the unit waits while it is built, a goal inside a wall becomes the nearest open cell, and a current field that does not reach means giving up) and `Stop`. `Retarget` moves the point of a straight order without restarting the unit's stuck window (what renews a moving goal every tick, so that a unit pushing at a wall still gives up), `Walkable` is the unit's own straight-walk test, `ArrivalRadius` how near a point others gather at counts as arrived, and `CanWalk` whether `Update` walks the unit at all (HS7 and HS10).

**A path's waypoint** is passed within `max(radius, maxSpeed*dt)` of it, or past it along the next leg within a cell, and only once the next can be walked to from where the unit is (its class's walls, or the grid's where the class's margin holds the unit or the waypoint), or on the waypoint itself (a tenth of a cell); at most two a tick. Until then the unit brakes onto it.

**A tick.** The orders say a velocity (the arrive rule brakes as an acceleration-limited unit can, `sqrt((a*dt/2)^2 + 2*a*d) - a*dt/2`, so that a unit at 20 Hz does not overshoot); the heading turns toward it at the turn rate and the speed is scaled by how much of the way the heading covers (the yaw follows the heading while it wants to go somewhere, turning on the spot included, and is left to the game while it wants nothing); the velocity changes by at most the acceleration. Against the walls a unit moves in substeps of at most 0.45 cells, slides along the axis that is free, does not cut a corner between two walls, does not leave the grid. A unit that stands in a blocked cell of its class's map (spawned beside a wall, or a building stamped on or next to it) walks out before going on with its order: from inside a wall of the grid only toward the grid's nearest open cell, so it does not cross to the far side; from its class's margin to the nearest cell open to its class that it can walk to (within 16 cells), never through a wall of the grid. The crowd keeps such a unit out of the grid's walls. On the XZ plane a unit that follows the ground stands on the highest upright, non-trigger heightfield under it.

**Arriving, and giving up.** Within its arrive radius a unit has arrived, and stays so until it is ordered again. A unit sent to a point that other units have already arrived at arrives within `arriveRadius + 1.2 * radius * sqrt(k)` of it (k of them) if nothing stands between, which settles a crowd in a disc instead of a fight for one point. Over a window of `stuckSeconds` a unit that has neither moved nor shortened its way by `min(0.25 * maxSpeed * stuckSeconds, max(radius, 0.1))` asks for another route (a path unit of size class 0, twice at most) or gives up (`Stuck`). The window is `stuckSeconds`, plus the time a half turn takes for a unit that turns slowly and the time a reversal at full speed takes for one that accelerates slowly (each only when it is more than half of `stuckSeconds`, so the defaults are measured as written), so that turning on the spot or speeding up is not giving up. A unit whose turning circle is wider than its radius and arrive radius together (`maxSpeed / maxTurnRate` above their sum) holds its speed to what lets it turn onto its aim, so that it does not circle it.

**Not in it.** Avoiding each other unless the world has a crowd (12e; `Steering::Separate` is the simpler alternative a game may use instead), flyers, naval units and ground height on the XY plane. `test_navagent` pins the traces of three runs as GCC 13.3 makes them.

### 12e. Units that keep out of each other's way: the crowd (HS6)

`core/CrowdAvoidance.hpp` is reciprocal avoidance written from the ORCA paper (van den Berg et al.), with no third-party code. **A crowd is opted into**: `NavAgentWorld::crowd` points at a `CrowdStore` the game owns, and `NavAgentSystem::Update` then works out every unit's wanted velocity, hands them all to the store, solves once and applies the turn and acceleration limits to what comes back. With a null crowd the movement is HS5's, bit for bit.

**What the solve does.** For each unit and each of its `maxNeighbours` (10) nearest, within `neighbourDistance` (5 m between edges), a half-plane of velocities it must stay in (`Orca::PairLine`): the pair each take half of the change that keeps them apart for `timeHorizon` (1.5 s), or resolve an overlap in one tick. A unit that cannot move (top speed 0) or is not solved takes none of it and the other takes all. Blocked cells of the unit's size-class map give hard half-planes (`Orca::WallLines`: its middle does not enter one within `wallHorizon`, 0.5 s; the unit's radius is not in it, the class map keeps a big unit off a wall). `Orca::Solve` takes the velocity nearest the wanted one inside all of them and the top speed; when none is, the one that enters the forbidden sides least, the walls still holding. Because two units that face each other exactly would only brake, a unit somebody is in the way of has its wanted velocity turned by `sideBias` (0.01) to the same side as everyone's.

**Idle units.** A unit with no velocity and no wanted velocity, whose neighbours have none either and none of which overlaps it, is not solved. A unit that wanted nothing and is given a velocity (because somebody is going to hit it) makes way without turning its heading or yaw. An avoider with room goes round a standing unit and does not move it; one with no room pushes it.

**Determinism.** The store is filled from the components each tick and holds nothing afterwards, so nothing new is in the hash, a scene or a checkpoint. `Solve` reads a snapshot and writes a second array; it runs in two passes (neighbours and skip flags, then lines and solve) as `JobSystem::Dispatch`es with a fixed group of 64, so the pool's size does not change one bit (`test_crowd` holds a 500-unit, 600-tick `StateHash` at no pool, one worker and three). Neighbours are ordered by (squared distance, stable id); the directions of two units on one spot come from their ids; only `+ - * / sqrt` and `DetMath` are used, with floating-point contraction off.

**Stuck.** HS5's rule is unchanged: a unit held in a queue for `stuckSeconds` with no progress gives up as before. A game with queues sets it longer, or 0.

**Limits.** Neither side of a pair has priority, so two streams meeting in a gap too narrow for two units to pass jam and untangle slowly (with the default `stuckSeconds` many give up; with 0 they do all get through). And the turn and acceleration limits are applied after the solve, which assumes a velocity is taken at once, so units with low limits overlap more than the defaults do.

**Cost.** `tools/bench/crowd_bench.cpp` prints microseconds a unit for the store and for the whole system at 2,000 and 5,000 units; on the shared 4-core build box of this card about 1.2 and 1.7 (not a gate, and measured on a loaded machine).

**Not in it.** Avoidance of anything that is not a unit or a blocked cell, priorities between units, a per-unit opt-out, a script ABI block. Formations are 12h.

### 12f. Telling units what to do: commands, orders and the command log (HS10)

**The record.** `core/Commands.hpp`: `Command {type, player, flags, sequence, target, point, units}`, the whole of what a player told their units. A point is whole 1/64 m (`Commands::Quantise`, refused past 2^30 units or not finite), made **at the edge** from the client's float; units are stable ids (`core/EntityIds.hpp`), never handles. Types `Stop` 1, `Move` 2, `Hold` 3, `Patrol` 4, `AttackMove` 5, and from 64 a game's own; the one flag is `kCommandQueue`. `SortAndDeduplicate` makes a tick's commands canonical (player, sequence, content; exact repeats dropped), so the order they arrive in cannot matter. `Encode`/`Decode` have one encoding per value (`core/net/BitStream.hpp`); `DecodeFrom(player)` refuses a payload that names another player. `CommandBuffer` holds commands until their tick and is not state.

**Applying and running.** `OrderSystem::Update(registry, commands, world)`, called by a game's layer before `NavAgentSystem::Update` (no tick step is added). A built-in order needs units, no target and no unknown flag. Each unit is dropped as dead, foreign (`OwnerComponent::player`; a unit without one is player 0's) or not orderable (no `NavAgentComponent`, or switched off), and every drop is counted in `OrderReport`. A unit's `OrderQueueComponent` holds at most 8 orders; without `kCommandQueue` a command replaces it and stops the unit first (so a replacement no way is found for leaves it standing), with it the order is added unless the queue is full or ends in an order that never ends. Then every queue is advanced, units in stable-id order: `Move` and `AttackMove` end when the agent says `Arrived` or `Stuck` for the target the queue gave it; a leg with something after it (a queued order, or a patrol's) also ends once the unit, with nothing in between, is inside the room the others still heading to its point take (`NavAgentSystem::ArrivalRadius`), since those that went on are no longer there for the arrival disc to count and a group would jam on the point; `Stop` stops; `Hold` stops and never ends; `Patrol` goes there and back to where it started for ever (a leg that is given up turns it round, unless the grid has no way to that leg's end from where the unit is, which ends the patrol as `noRoute` does, with flow fields as without); an order with no route is dropped and counted. A unit is routed by a flow field where the game has one, else a path over the grid, else straight (`OrderWorld::route` forces one). **The queue does not fight the game**: a unit whose agent was given another target or stopped by someone else waits until `OrderSystem::Resume` or a new command. A game's own command types go to the handlers it registers (`OrderHandlers`), which see only units the sender owns and that are switched on.

**State.** Scenes and gameplay saves keep the orders and the patrol, not what was handed to the agent (a loaded unit is handed its front order again). Runtime checkpoints keep both, so a restore mid-order continues bit for bit. The state hash folds `OwnerComponent` and `OrderQueueComponent` under domains of their own, only for an entity that has them.

**The command log.** `core/CommandRecording.hpp`: a text file of `command` lines by tick and `checkpoint` lines (`StateHash`, the first stepped tick, every 60th and the end), strictly parsed. A game calls `CommandSession::Step(registry, tick, commands)` once a tick before `Update`, with `tick = Commands::CurrentTick(registry)`: recording, it keeps them (and leaves the game's list as logged: canonical order, repeats once); replaying, it hands back the logged commands and keeps the first divergence; `Finish` compares the final state. It sits beside the raw input replay (which records devices) and changes nothing about it. A replay is the same scene, build and game logic.

**Lockstep.** The commands are a game's payload bytes (`core/net/LockstepSession.hpp`): each player's commands for a tick encoded into that tick's payload (at most 255 bytes, so a large selection is more than one command, and the rest of a full outbox waits for the next tick), and the compose function decodes every player's with `DecodeFrom(slot, ...)` into a `CommandBuffer` at that tick. The layer takes them out in the tick it runs. `tests/test_orders.cpp` is a match of this kind over a lossy loopback network, hash for hash equal to one host handed both players' commands.

**Not in it.** `follow` and orders that attack a target (the command's `target` field is kept for them), a built-in formation order (a game's own type, 12h), build and production orders, selection, a script ABI block.

### 12g. A match in turns of commands: the lockstep session layer (HS16)

**Turns.** `core/TurnSession.hpp` over `Net::LockstepSession` (§8f's account of S26). `ticksPerTurn` run ticks are a turn (6 by default). Each player says what it wants done in turn T in the packet it commits `delayTurns` (2) turns ahead: commands (12f), encoded once and cut into one piece per tick of the turn, at most `ticksPerTurn * 255 - 64` bytes of them; what does not fit waits for the next turn. An empty turn is still a turn. The first tick of a turn is refused by the input provider until every player's turn is assembled, so rendering goes on and the simulation stands (`Waiting()`, `StatusLine()` name who is awaited), and the layer takes the turn's commands from `Due` at that tick, in (player, sequence) order, identical on every peer. Run ticks, hash checks and the rest of the simulation are untouched: no tick step is added.

**The session's own commands** are types 32 to 47 and travel like any other: `Pause` and `Resume` (the world's hold, which game systems must skip by), `Speed` (the dial), `Delay` (the host's), `Seed` (the host's match seed, said in turn 0, reseeding `RandomService` before anything draws) and `Drop` (made by the session, never accepted from a packet). `ApplySessionCommands` takes them out of the list before `OrderSystem` sees it; a command log replay runs the same function, so a match is its command log.

**Agreement is checked.** Every `checkTurns` turns (10) each peer hashes its state at the turn's first tick (`StateHash::Compute`) and says it with a later turn. All peers assemble the same turns, so all compare the same hashes at the same turn: on a difference every peer stops before that turn's first tick, `Desync()` says which turn and what each had, and, with `desyncDumpPath` set, writes its `StateHash::Dump` for `FirstDivergence` (8c) to read. A player that was dropped is not waited for.

**A silent player** can be dropped by the host: by `RequestDrop`, or with `dropAfterMicros` set, when the run waits for them and they have not been heard from for that long (and, while the run waits for a player being dropped, anybody not heard from for that long, as the agreement needs every other player). The exchange agrees one cut tick (`core/net/LockstepSession.hpp`, THE AGREED DROP; it comes down only if the sole holder of the ticks up to it is dropped before passing them on): every tick below it is real for everyone, the player says nothing from it, and every peer carries out a `Drop` at the same turn, after which `IsPlayerDropped` / `IsPlayerAi` are true (by `dropPolicy`). Removing the units, or playing them, is the game's code, which runs alike on every peer. The dropped player, if still there, is told (`Removed()`); it may have run a few ticks past the cut with its own commands before that, and is out. The host cannot be dropped, and its silence stalls everyone: there is no host migration.

**Before the start** `SessionTerms::Hash` (scene path and content, engine version, settings, turn length, delay, check interval, drop policy) is the handshake's `worldHash`: a joiner who differs is turned away.

**Not in it.** A lobby, joining a running match (an observer is a lone host replaying the command log from tick 0, as fast as `SimulationHost::RunFrames` allows), snapshot join, host migration, NAT traversal, relays, dedicated servers, rollback and authentication.

### 12h. Formations (HS7)

`core/Formations.hpp`. A `FormationStore` the game owns holds groups of units that keep places in a shape. It adds no component, owns no unit and nothing in the engine calls it: a game calls `Update(registry, world, dt)` from its layer's `OnFixedUpdate` **before** `NavAgentSystem::Update` with the same `NavAgentWorld`, and then the flow-field cache's `Step` if it has one. A member is a stable id and is in one group at most.

**Shapes.** `Line`, `Column`, `Wedge` (rank r holds r + 1: a filled triangle), `Box` (the smallest square that holds them, or `columns` across), `Circle` (slot 0 at the front, clockwise seen from above) and `Custom` (the game's offsets, in slot order, front first). The engine's shapes are centred on their slots' mean, so the leader is the middle of the group. A slot is (right of, ahead of) the leader and turns with the leader's heading; `FormationSlots` and `FormationSlotPosition` are pure functions.

**The leader** is a point, not a unit. It is put at the members' middle (or, where no way leads to the middle from the nearest of them, as in a walled yard they stand round, on that member), facing as the lowest-id member faces, and with a goal goes at `speedFraction` (0.85) of the slowest member's top speed (a member `NavAgentSystem::CanWalk` refuses, one with no speed, a child, a dynamic body or one a path follower moves, is counted for neither the leader's place nor its pace, and is not waited for), braking onto the goal at the lowest positive acceleration among them. It goes straight where the largest member's size class can walk to the goal; else down the flow field of the goal cell for that class (`world.flows`); else along a path over the cells the largest member fits (`NavSystem::FindRoute` on the class's map), searched again when a wall has come onto a part of it still to be walked, or onto the leader; a group whose way is closed is `Stuck`. A goal in a wall becomes the nearest open cell (the spiral of `NavNearestFree`), a goal nothing reaches makes the group `Stuck`. A new `Move` turns the heading to the way at once; after that it turns at `turnRate` (2.5 rad/s).

**The members.** Slots are given out when a group is made or changes, and again only when the heading has turned more than `reassignAngle` (45 degrees) since they were. A group of up to `smallGroup` (24): each slot, in order, takes the nearest unit not yet taken. A larger one: units and slots in the order of their projections on the group's axes and paired a rank at a time (a circle: by angle), so that paths do not cross. Every tick each member is sent to its slot: straight (`Retarget`) where the walk is open, else along a path that is searched again only when the point it is aimed at has moved `repathCells` (2) cells from its end (or it has given up). A moving member is aimed a little ahead of its slot so that it passes it at the leader's speed; a slot in a wall or off the grid is moved to the nearest open cell, or to one just as near that the leader can walk to straight, so that a slot in a thin wall stays on the group's side of it. A member that comes to rest away from its slot (past one that stopped at once) is sent back. A group whose slots are given out again (a new shape, a lost member) is `Moving` again until they are all there; it is `Arrived` at once when nobody has to move.

**Status.** `Holding` (no goal: they form up where they are), `Moving`, `Arrived` (the leader is there and every member has arrived or given up), `Stuck`, `Broken`. `Stop` holds where the leader is; `Break` stops steering the members, who are the game's until `Reform` (the leader is put back in their middle) or a new `Move`: that is break-on-contact, and the game decides what contact is. A member that somebody else orders or stops (`MoveTo`, `Stop`, an order queue) leaves the group, and so does one that is gone, switched off or without an agent; an empty group is forgotten. The formation does not fight the game.

**A command.** There is no built-in command type (12f): a game registers its own, collects the units its handler is given, clears their order queues (`OrderSystem::Clear`), forms them and moves them after `OrderSystem::Update`.

**State.** `Publish(registry, name, &store)` and `FormationStore::RegisterContributor(name)` put the groups in the state hash and in runtime checkpoints (`Encode`/`Decode`, version 1, strictly read). A gameplay save and a scene do not carry them, `FormationSettings` are not state, and a game that replaces its scene calls `Clear`. A restored run resumes bit for bit with straight and path movement; where the leader goes down a flow field the game rebuilds the fields before the first tick (12d). A tick is about n log n in a group's members, plus its path searches; only a small group's slot assignment is quadratic. A group has at most 1024 members.

**Not in it.** A final facing, a leash that slows the leader for stragglers, per-role slots, formations of formations, combat, a built-in order, a script ABI block.

### 12i. Unit AI: brain files, a leaf registry and a think schedule (HS8)

`core/AiBrain.hpp` and `core/AiWorld.hpp`. A brain is a text JSON file (`.aibrain`) that says which leaves run and when: a behaviour tree (`"Tree"`) or a state machine (`"States"`), a typed blackboard (`Int`, `Float`, `Id`, `Vec3`) and a think `Period`. The leaves are the game's C++ functions, registered by name in an `AiLeafRegistry` (conditions and actions); the engine has none. An `AiWorld` the game owns holds the agents, keyed by stable entity id, and their blackboards in one arena a brain. It adds no component and nothing in the engine calls it: a game calls `Update(registry, inputs)` from its layer's `OnFixedUpdate` before `OrderSystem::Update`, then movement.

**The file.** Strictly read: a key that is not known, a duplicate, a wrong type or a number out of range is refused with `brain:line: message` and nothing is loaded. A brain that names a leaf the registry lacks is refused. Nodes: `Sequence`, `Selector`, `Parallel` (`Need`), `Inverter`, `Repeater` (`Times`), `Cooldown`, `Wait` (`Ticks`), `Condition` and `Action` (`Leaf`, `Args` of numbers, `Keys` of blackboard names). A state has `Enter`, `Update`, `Exit` actions and `Transitions` (`To`, `AfterTicks`, `When` of conditions, each possibly `Not`). Limits are in `AiBrain.hpp`.

**Who thinks.** An agent comes due on the tick that matches its id's phase (`tick % period == id % period`), so a period spreads the work without a counter. With `maxThinksPerTick` set, the longest waiting are taken first, by id among those of one tick, and the rest stay due; those chosen run in ascending id order. So the schedule is a function of the state, never of the machine or of the order the agents were added. An agent whose entity is gone is removed; a switched-off one waits.

**Trees.** A node's status is kept per agent. A composite resumes at the child it left running, unless it is `Reactive`, which starts again at its first child and resets the one it abandons; a guard is re-asked only when the sequence that holds it is reactive too. `Cooldown`, `Wait` and `Repeater` keep tick numbers, never time. A leaf that answers anything but `Running` or `Success` failed. `NodeStatus(id, node)` is the trace of the last think. **State machines** take at most one transition a think, the first in file order whose ticks have passed and whose conditions all hold.

**What a leaf is handed** (`AiContext`): its own id and blackboard, the tick, the arguments, positions, the spatial index (7s), its own random stream (`ai`, salted by the entity, so agents never share draws) and `Issue`, which appends a command for its own unit (12f) to the vector the game passes to `OrderSystem::Update`. It has no registry and no way to reach another agent's blackboard.

**State.** The tick, the command count and, per agent, its brain, period (and whether it was given one of its own), due tick, state, node statuses, memos and blackboard. `Encode`/`Decode` (version 1, strict, atomic; a brain is matched by name and fingerprint, so `Decode` refuses bytes written with a changed file) feed the runtime checkpoint and, field by field, the state hash, through `Publish(registry, name, &world)` and `AiWorld::RegisterContributor(name)`. Brains, settings and the leaf registry are not state: the game loads them the same way every run. A contributor is read in the first tick after a restore, so `SaveGame::Restore` accepts a checkpoint whose brain changed since it was written: the world is restored, the AI comes back with no agents and the failure is logged, and the game adds its agents again if it wants to play on. A gameplay save and a scene carry no AI, and a game that replaces its scene calls `Clear`. Loading a brain again restarts its agents and keeps the blackboard values whose key name and type are unchanged; an agent added with period 0 takes the new brain's `Period`, and one added with a period of its own keeps it.

**Not in it.** Perception, utility scoring, planning, a visual editor, leaves from the plugin or script ABI, halt callbacks, any-state transitions, shared sub-trees and a component. The debugger is 12j.

### 12j. Seeing what an agent is thinking: the trace, the overlay and the panel (HS9)

`core/AiTrace.hpp`, `core/AiDebug.hpp`, `editor/AiDebugPanel.hpp`. Everything here reads; none of it is state.

**The trace.** `AiWorld::Trace().Watch(id, thinks)` keeps a ring of the agent's last thinks (240 unless said), one record a think: the AI world's tick and the run tick (so that a line names a tick of a replay: after `run` ticks the world is the one that think left), the answer, the state, and in order what happened: a tree node asked with its answer, a running child a reactive composite abandoned, a transition taken, refused or too early, a state's enter, update and exit; then the blackboard values set by the game since the last kept think and written by this one; then the commands issued. The world writes the record into one scratch buffer as it thinks and swaps it into the ring, so a full ring allocates nothing and no pointer into a ring is held while a leaf runs. With nothing watched a think costs one branch and allocates nothing. `Clear` and a successful `Decode` empty the histories and keep the watches; loading a brain again empties its agents' histories, whose node numbers meant the old file, and so does adding an agent again (how a game switches its brain). Nothing of it is in `Encode`, the state hash or a checkpoint, and no leaf can read it.

**As text.** `AiDebug::Describe` is one agent now (its tree with each node's answer, or its states with the current one marked, and its blackboard). `AiDebug::Dump` is every watched agent's history, for a bug report, and `WriteDump` writes it whole or not at all (`core/AtomicFile`) and says so in the log under `Ai`. There is no launch option: a game or the panel writes it.

**In the world.** `DebugDrawSettings::ai` (`--debug-draw ai`, View > Debug Draw > AI agents) makes `DebugDraw::Emit` call `AiDebug::Emit`: for each watched agent of every published world, or every agent when none is watched, a cross; a `NavAgentComponent`'s way to where it is going and a ring there; a line to every entity a blackboard `Id` names and a cross at every `Vec3` changed from its default; its velocity and, with the game's `CrowdStore` given, the velocity it wanted before the crowd changed it; and a perception cone when the brain has a `Float` key `perception.range` (a whole angle in `perception.angle`, else a circle), aimed along its heading. `AiDebug::Settings` in the registry's context picks the plane (XZ unless said), the key names, the crowd and the sizes. Watched agents also get a label over the picture (`AiDebug::CollectLabels`, drawn with ImGui): a list of points and strings, not `UITextComponent` entities, which would be in the state hash. A world that is not published (`AiWorld::Publish`) is not drawn.

**The panel** (Window > AI Debugger) lists the published worlds and their agents with a "trace" box each, shows the chosen agent's `Describe` and last thinks, follows the hierarchy's selection, and writes the dump. It changes only what is traced.

`test_aidebug` holds the records against hand-written traces, the text, the lines, the labels, the panel on a headless ImGui frame, and that a run with all of it on has the state hash and the AI bytes of one with it off, a recording replaying while watched, with controls: one changed value and a label made as an entity both move the hash.

## Logging and assertions

`core/Log.hpp` is the one place a diagnostic goes: `Submit` takes one lock, writes the line to the console (stdout, or stderr for warnings and errors) as ONE write, to the file sink, and into a bounded ring the editor's Console reads, so the three agree and a line from a job worker never lands inside another one. A level spec (`--log-level`, `SUPERSONIC_LOG_LEVEL`) filters by level and category before all three; there is no `off`. Nothing in `Log` logs or asserts, because a call back into it would wait for its own lock. Logging and asserting are outside the tick's inputs and outside every hash: no run's outcome reads an entry's time or thread.

`core/Assert.hpp` has two kinds. `SUPERSONIC_ENSURE` is in every build: it counts, calls a handler and logs one line per call site, and returns the condition, so the code goes on. `SUPERSONIC_ASSERT` and `SUPERSONIC_VERIFY` are fatal when asserts are enabled (they break into an attached debugger under MSVC and abort) and, disabled, evaluate nothing (ASSERT) or only the expression (VERIFY). The engine uses `ENSURE` only, at sites that already returned early.

## Validation layers

`VK_LAYER_KHRONOS_validation` is requested on Debug builds by default, and in
every configuration with `-DSUPERSONIC_ENABLE_VALIDATION=ON` (`OFF` turns it off
everywhere). If it is not installed the engine prints a boxed warning and
continues without it.

This is worth stating plainly: **two showstopper bugs survived six commits
because validation was silently unavailable.** A null sampler written into a
descriptor and a framebuffer destroyed mid-recording both present as raw
`0xC0000005` access violations without the layer, and as immediate, precise
error messages with it.

Install the Vulkan SDK, or set `VK_LAYER_PATH` to a directory containing
`VkLayer_khronos_validation.json`.

**"Validation clean" is a claim about a tree, not about a run.** A Release tree
leaves the layers to `AUTO`, which is Debug only, so a clean `tools/check.sh frames`
or `device` run proves nothing about validation: the exit code is the same with the
layers off. `tools/check.sh validation` builds a tree with them on and proves they
loaded (`[Engine] Clean exit with validation active.`, and
`SUPERSONIC_REQUIRE_VALIDATION=1` making a device suite fail without them), then
runs two controls that must fail (the same checks against a tree with the layers
off). Its synchronization-validation legs set `VK_LAYER_VALIDATE_SYNC=1`, which a
layer that did not honour it would let pass as the plain legs do, so a third control
makes one hazard on purpose (`test_device` with `SUPERSONIC_TEST_SYNC_HAZARD=1`: two
writes to one buffer range with nothing ordering them): the layer must report it
with the switch on, and the same run without the switch must fail for not
reporting it. Every "validation clean" in a card or an entry means that tree.

### Testing the GPU passes

The renderer's own passes are tested in two tiers, both in `tests/`, both built on
`DeviceFixture` (a hidden window, an instance, a device and a command pool) and both
reachable from a game's suites through `Supersonic::TestHarness`.

- **`GpuHarness.hpp`, one pass at a time.** `ReadImage` copies one subresource of
  an image back as raw bytes and leaves it in the layout it found it in; `ToRgba8`,
  `ToR8`, `ToDepth32` and `ToFloat16x4` decode them; `OneShot` records, submits and
  waits; `DiffImages`, `CountIf` and `RegionMean` compare and measure (a NaN, or a
  difference involving an infinity, is an infinite difference to `DiffImages`, which no
  tolerance excuses). A test that
  drives a pass of its own (`test_gpupass` builds a depth-only pass from the shadow
  shaders and reads a D32 image) uses this alone.
- **`FrameHarness.hpp`, a whole scene.** The swapchain on the fixture's window, a
  `VulkanRenderer` (with a pipeline-cache file of its own, never the working
  directory's `cache/`), a `VulkanOffscreen` target and a registry the test fills;
  `Render` runs what a picture depends on in the app's frame (the scene's look
  pushed to the composite, world transforms, resource sync, `DrawFrame` with no
  ImGui draw data) and `Composited()` and `SceneHdr()` read the result back. The
  HDR scene image is only readable when asked
  (`VulkanOffscreen::SetSceneReadable`), so the images phones draw into keep the
  usage they always had. Share one between the cases that can (`ResetScene` empties
  the registry and puts back the context entries the renderer reads): about
  twenty-five pipelines are compiled when it is built. A case that needs another
  (a different sample count, a target that is not readable) builds its own once the
  first is gone, and the harness removes its pipeline-cache file after its renderer
  has been destroyed, since the renderer saves it on the way out.

**The rule: a picture is held against a CPU oracle with a stated tolerance, never
against a recorded value.** An analytic depth, the CPU twin of a shader
(`Light2D::Contribution`, `SpecularContribution`, `ShadowKeep`), a blend worked out
by hand: each is arithmetic that is the same on every machine. A golden recorded on
one GPU is a fact about that GPU, since two drivers disagree about the last bit of a
filtered sample, and the day it fails nobody can say whether the engine or the
driver moved. The same suite therefore runs on lavapipe and on every laptop, and a
failure on one is a finding about that GPU or a real bug, with the deviation
printed. Each check also has a way to fail built in: it requires its oracle to
expect something visible (a light's add, a shadow's darkening, a value above white)
before it compares, so a blank picture cannot pass. Two other checks compare
pictures, and neither is held against a recorded value from another machine:
`tools/verify-frames.sh` compares two runs of one binary on one machine, and
`tools/fixtures.py` below adds recorded md5s, as a same-machine oracle keyed by the
GPU, the one exception to the rule above.

### Fixture pictures: the one exception, and the rule it brings

There is one place a recorded picture is compared, and it is a different kind of check:
`tools/fixtures.py` (`tests/fixtures/`). It exists for the question a CPU oracle cannot
answer, *did this edit change a picture it did not mean to*, which is what a shader edit has
to be able to say about paths the two reference scenes never draw (`AllPasses` and
`MainScene` have no environment, probe, spot, non-casting sun, cut-out or 2D light). Nine
small scenes cover them, plus the two reference scenes, and it works because of what it
declines to claim:

- A baseline is an md5 recorded on ONE device and keyed by it (the selected GPU's name and
  the Vulkan version and driver number it reports). It is not a golden: another driver
  finds no file, and `check` reports `NOT CHECKED` (exit 77) instead of passing.
- Every picture is rendered twice and the two must be byte for byte equal before the md5
  is even looked at, and a run in the validation tree must say its layers loaded.
- The picture is a game's: the tool copies the engine beside a `game.manifest` and runs it
  as a packaged game, so a capture is the scene at exactly the window's size. The editor's
  viewport panel is not: its size follows the editor's layout and `imgui.ini`, and the
  editor draws its own grid into it, so a baseline of it would gate the editor's layout as
  much as the renderer.
- What it is for is `diff`: the same fixtures rendered by the engine before an edit and by
  the engine after it, on one machine. **The rule: every change that can move a pixel records
  the `tools/fixtures.py diff` of the old and the new build in its commit message** (identical
  for a change that claims to be picture-neutral; otherwise the differing pixels, their
  bounding box and where they were meant to be). The frontier-rendering roadmap's
  precedents are what a diff is held to: an environment changed 0 pixels outside the
  surfaces and the sky that read it, and a probe changed pixels only inside its volume.
- The fixtures are scene files, so they cover only what a scene file can author. The
  overlay, game-built meshes, the 2D eye and Light2D shadow strips come from code and are
  `test_gpupass`'s.
- A gate that cannot fail is not one: `tests/test_fixturescenes.cpp` takes each covered
  feature out of its scene and requires the claim to go false, and `tools/fixtures.py
  selftest` renders every fixture with its feature flipped and requires the picture to change.

### Measuring a frame: counts, GPU timers and capture labels

`Profiler` (the CPU zones) was the engine's only instrument, and a millisecond that moved said nothing about whether the
work or the machine had. Three more instruments sit beside it, all off or inert by default for a shipped game, and a
`--frames` run prints them at its end through the pure functions of `core/RunReport.hpp` (one header per block, each a
median and a worst per row, a row left out when it was zero all run, a header at the start of a line so a parser ends a
block at the next line that is not indented).

- **`SimCounts`** (`core/SimCounts.hpp`) is a plain struct in the registry's context that the physics step, the transform
  pass, animation, particles and scripts fill when it is there, at the point each number becomes known. GAUGES are
  assigned by each call (colliders and how many are static, kinematic, awake or asleep, joints, emitters, particles
  live) and FLOWS are added to (steps, broad-phase pairs, contact points, trigger overlaps, matrices composed, animators
  advanced, poses evaluated, scripts run), because the transform pass runs twice a frame and physics once per substep: a
  count that assigned would depend on which call was last, and a gauge that added would triple. `Reset()` is the frame
  boundary, called where `SupersonicApp::Run` takes the finished frame's sample. `SupersonicApp` puts one in the context
  for a `--frames` run and for the editor only; nothing reads it back (not `StateHash`, not a recording), and 120
  physics steps leave the same bits with it present or absent (`test_speed`).
- **GPU pass timers** (`renderer/GpuTimer.hpp`, opt-in: `GameManifest::gpuTimers` or `--gpu-timers`). One query pool per
  frame in flight, six stamps between the passes (after the command buffer begins, after the last depth pass, after the
  scene pass, after the bloom-and-composite chain, after the screen overlay, after the ImGui pass: never inside a render
  pass, which costs a tile flush on a tiler), five zones and a total (`GpuZone`). A frame reads the pool its slot holds,
  which is the frame two before it (the in-flight fence it just waited on is that frame's), with no wait.
  `GpuTimerRing` (`core/GpuTimings.hpp`) is the bookkeeping that keeps that honest through `DrawFrame`'s early returns: a
  slot whose recording was abandoned is never marked written, and a slot is consumed when read, so nothing is read twice or
  from a pool nobody wrote. Results land in `GpuTimings` (published as `const GpuTimings*` beside the Stats pointer, shown
  in the editor's statistics panel, the perf readout's fourth line, and appended before the suffix of the perf log line,
  only when valid), converted with `TicksToMs` (masked to the queue family's valid bits, so a wrapped counter gives the
  small difference). Pass level, not draw level: a driver that reorders or merges passes can book a pass's time against
  its neighbour. It is not fed to `DynamicResolution`, which would make a picture depend on the GPU's clock. One thing no
  cloud number can show: the submit waits for the swapchain image at COLOR_ATTACHMENT_OUTPUT and every stamp is bottom of
  pipe, which the specification orders after it, so the wait should sit in no zone; a driver that treats the stage
  differently would book it to one (`GpuTimer.hpp`, "THE ACQUIRE WAIT": for a real GPU to show).
- **Capture labels** (`renderer/DebugLabels.hpp`, opt-in: `GameManifest::debugLabels` or `--debug-labels`, and always on
  where the validation layers are, which want the extension anyway). `VK_EXT_debug_utils` is requested for the instance
  only when asked and only if the loader offers it, because it is the one change here that reaches a shipped phone's
  instance creation; the functions are looked up with `vkGetInstanceProcAddr` and null-checked, and `DebugLabels::Scope` over
  nothing does nothing. The validation layers report a label end with no begin and do not call a region left open an error
  (a region may span command buffers), so that every region nests, and in order, is counted by `test_gpupass` through the label
  functions and not proved by a validated run. The passes carry names (`Shadow cascade i`, `Shadow point slot s face f`, `Shadow spot slot s`,
  `Scene` with `World shapes`, `Bloom and composite`, `Screen overlay`, `ImGui`); the sky, opaque and blended regions inside
  the scene pass need a hook in `RenderSystem::Render` and are left for a second pass. Where the instance has the extension,
  images and buffers are named as they are made (`VulkanDevice::Name`): the render targets and shadow maps by what they are, a
  texture by its path, a mesh's buffers by its key, the per-frame buffers with their frame slot. Short-lived staging buffers,
  swapchain images, pipelines and descriptor sets are not named. `test_gpupass` records the names through the device's
  naming function.

**The speed suite** is the smoke alarm built from the first of them: `tests/SpeedScenes.hpp` builds four scenes from a fixed
seed (10,000 cubes, 1,000 bodies in stacks on a floor slab, 300 animated characters, a 2D level of 2,048 lit sprites with 48
lights and, in process only, 64 shadow strips: a `.scene` cannot carry them, because `Light2DShadowsComponent` is runtime
only); `test_speed` holds the `SimCounts` of each, exactly, to `tools/speed/counts.json`, and an allocation ceiling per
system keyed by toolchain, in an optimised build without a sanitizer; `tools/speed.py` runs the engine as a packaged game on
the same scenes (written by `speed_bench`), holds `[Counts]` and `[Sim]` exactly, and records milliseconds per machine,
warning and never failing. Counts are asserted because a count is a property of the engine's work and the same on every
machine; milliseconds are recorded because a threshold on one is flaky and gets deleted. `tools/check.sh speed` runs it.
A count is only as machine-independent as the scene it counts: every random draw in `SpeedScenes.hpp` is its own statement,
because an argument list is evaluated in an order the language leaves open (GCC right to left, Clang left to right) and a
layout built from two draws in one list differed between them; `test_speed` pins the order.

---

### The shader build path: one compiler, a lock, and what a cloud session may do

The renderer reads twenty-three `.spv` files from `assets/shaders`, and they are COMMITTED: a game ships them as they are, and the games
never build the engine's `Shaders` target. So a blob that is stale, or made by a compiler that is not the one the others
were made by, reaches players unseen. Three things hold that line (`AGENTS.md`, "Shaders", has the commands).

**One table, one pin.** The jobs are `cmake/ShaderJobs.cmake`, rows of `source|output|arguments`, read by `CMakeLists.txt`,
`tools/check.sh`, the pre-push hook and CI through `tools/shaders.sh jobs` (they used to read `CMakeLists.txt` with private
regexes that rejected a digit in a name). The compiler is `assets/shaders/compiler.pin`, a Vulkan SDK version and the
`shaderc` version its glslc reports; `tools/check.sh docs` holds it to the SDK every `Install Vulkan SDK` step of CI installs.

**A lock that anyone can read without a compiler.** `assets/shaders/shaders.lock` has, per job, a digest of the job's input
(arguments, source, every `#include` it reaches, CRLF as LF) and a digest of the blob. `tools/ShaderTool.cmake` classifies a
job CLEAN, STALE (the input moved), COVERED (stale, and a pending handoff lists it) or BLOB-DRIFT (the input is as locked and the
bytes are not), so a cloud session with no glslc still sees that it left a blob behind, and a blob that something else rewrote
is never excused. The tool is a `cmake -P` script because CMake is on every machine that builds the engine and the owner's PC has a
`bash` on `PATH` that is the WSL launcher; its floor is CMake 3.20 and `tests/shaderlock/run_shaderlock_test.cmake` runs it there.

**Blobs are made on one machine.** The cloud commits GLSL and a handoff file (`docs/handoffs/shaders/TEMPLATE.md`) and never a
`.spv`; the owner's PC builds the stale jobs with the pinned compiler (`tools/shaders.sh build`), writes the lock, and lands source,
blobs and lock as one commit. In the meantime the cloud iterates on blobs from whatever compiler it has
(`tools/shaders.sh scratch`, writing outside the tree), whose bytes differ from the pin's even for unchanged GLSL, so what makes
them trustworthy is a picture, not a byte: `tools/shader-equivalence.sh` renders committed and scratch blobs of the same sources and
classifies the pair. Since `assets/shaders/shaders.lock` has rows (28 December 2026), the `Shaders` target itself will not write a compiler's bytes into the source tree unless it is the pin.

This is outside the simulation entirely: rendering is outside the state hash, and nothing here changes a shader, a blob or a
picture. What it adds is a property of the BUILD: the same sources, arguments and compiler give the same bytes on every machine
that has the pin, which `verify` asserts and the lock records. Pictures are not assumed equal between two GPUs.

## Known departures from the manifesto

Listed rather than hidden.

- **Components carry some logic.** `getModelMatrix`, `getViewMatrix`,
  `getProjectionMatrix` and `updateCameraVectors` live on components. This is a
  pragmatic choice, but note it is what put the Vulkan Y-flip inside a component
  method — the source of a picking bug where `Raycast` unprojected through an
  already-flipped matrix. If you move projection construction into a system,
  make the clip-space convention an explicit parameter.
- **`TimeTravelDebugger`, `CameraSystem` and `ScriptRegistry` hold static
  state.** The debugger's history and the camera's first-mouse latch are
  genuinely global; the registry is a process-wide service. `ScriptEngine` and
  `ParticleSystem` no longer do — their state moved into components.
- **`LightFlickerScript` is native, not a plugin script.** It needs
  `LightComponent`, and the script ABI carries no way to reach one. The ABI is
  a long way past "only a transform" now — at version 8 it carries input, world
  queries (`raycast`, `isGrounded`), animation control, the UI canvas, authored
  parameters and per-entity state, contacts, spawn and destroy, velocity and
  force, and `loadScene` — but every one of those is a fixed function-pointer
  block, so a script still cannot name a component the ABI did not anticipate.
  Widening it is an append (a minor of the current major) or, for anything that is not
  an append, a major bump, and the layout pins in `ScriptPluginApi.h` are what make
  either impossible to forget - since version 14, when they became unconditional. For
  versions 11 to 13 this paragraph said so while the pins compiled to nothing.

## Platform support

| Platform | State |
|---|---|
| Windows | Working. Primary development target. |
| Linux | Builds, and every suite passes: GCC 13.3, Release, measured on 1 October 2026, and Clang 18.1.3 with libstdc++, built with `-Werror` and passing every ctest entry, measured on 28 November 2026 (libc++ has not been run). The engine itself has not been run on Linux hardware - that build had no GPU. |
| macOS | **A game runs.** GLFW, MoltenVK linked directly (`SUPERSONIC_MOLTENVK_LIBRARY`) or through a loader, CoreAudio. Measured on GitHub's macos-15 arm64 runner (Apple Paravirtual GPU): Penumbra's suites pass and its app bundle renders a level. The README's Platforms section says what it took. |
| Android | **A game runs** (not the editor). `src/platform/android/` implements the native-surface `Window` (`WindowBackend.hpp`), `InputPolling`, `NativeWindowControl` and `Gamepads` over NativeActivity, and owns `android_main`; the game builds as a SHARED library with a `SupersonicMain`, and its manifest names the engine's `SupersonicActivity` (`src/platform/android/java/`: immersive fullscreen, and the safe area behind `src/platform/SafeArea.hpp`). Measured on an API 33 x86_64 emulator (SwiftShader Vulkan 1.2): menu, taps, a level, suspend/resume with the surface rebuilt. The README's Platforms section lists what is not done. A game can read its assets from the APK through `Android::MakeApkAssetSource` or a pack in it (8ac, HU12), neither yet compiled with an NDK. |
| iOS | **Builds and starts a game; no frame drawn yet.** `src/platform/ios/` implements the native-surface `Window`, `InputPolling`, `NativeWindowControl` and `Gamepads` over UIKit and owns `main()`; the game defines `SupersonicMain`. In the iOS simulator the engine initialises and the game loads a level, then the first draw fails: the simulator's GPU (Metal family Apple 2) has no base-instance drawing, which `RenderSystem`'s instanced batches need. Builds for devices; not run on one (signing). |
