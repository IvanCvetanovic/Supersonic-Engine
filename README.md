<div align="center">

<img src="assets/branding/supersonic-logo.svg" alt="Supersonic Engine" width="720">

**A Vulkan 1.2 game engine and editor, written from scratch in C++20.**

Data-oriented ECS core · physically based renderer · dockable editor · hot-reloadable C++ gameplay

[![C++20](https://img.shields.io/badge/C%2B%2B-20-14171C?style=flat-square&labelColor=14171C&color=FF7A3D)](#requirements)
[![Vulkan 1.2](https://img.shields.io/badge/Vulkan-1.2-14171C?style=flat-square&labelColor=14171C&color=FF7A3D)](#renderer)
[![CMake 3.20+](https://img.shields.io/badge/CMake-3.20%2B-14171C?style=flat-square&labelColor=14171C&color=35D6E8)](#build)
[![Tests](https://img.shields.io/badge/tests-131%20suites-14171C?style=flat-square&labelColor=14171C&color=35D6E8)](#testing)
[![Warnings](https://img.shields.io/badge/%2FW4-zero%20warnings-14171C?style=flat-square&labelColor=14171C&color=6B7A85)](#code-standards)
[![License: MIT](https://img.shields.io/badge/license-MIT-14171C?style=flat-square&labelColor=14171C&color=FF7A3D)](LICENSE)
[![Free to use](https://img.shields.io/badge/price-free-14171C?style=flat-square&labelColor=14171C&color=FF7A3D)](#license)
[![Built with Claude Code](https://img.shields.io/badge/built%20with-Claude%20Code-14171C?style=flat-square&labelColor=14171C&color=35D6E8)](https://claude.com/claude-code)

</div>

> **Free to use, with no guarantees.** Supersonic Engine is completely free: use
> it, change it, ship it, sell it. It is provided **as is**, and Ivan Cvetanović
> takes **no responsibility** for anything that happens through its use — to your
> code, your game, your machine or your data. See [License](#license).
>
> **Built with Claude Code.** This engine was made using
> [Claude Code](https://claude.com/claude-code), Anthropic's AI coding assistant.
> It has tests and it is documented, but treat it like any code you did not write
> yourself: read it, build it, and check that it does what you need before you
> rely on it.

---

## What this is

Supersonic is a complete engine, not a renderer with a UI bolted on. Game state
lives in flat [EnTT](https://github.com/skypjack/entt) components; logic lives in
stateless systems over those components; every byte of GPU memory is allocated
through VMA. The editor is part of the engine rather than a separate application:
it edits the same registry the renderer draws and the physics steps.

It is a solo project, written with [Claude Code](https://claude.com/claude-code),
and built to be read as much as to be run. Where the
implementation departs from the design, the departure is written down in
[ARCHITECTURE.md](ARCHITECTURE.md) instead of being left as an aspiration the
code quietly contradicts.

<div align="center">
<img src="docs/images/editor.png" alt="The Supersonic editor: dockable panels, gizmo, live statistics" width="880">
<br>
<sub>The editor running the sample scene — shadow-mapped PBR, normal-mapped surfaces, skeletal animation, glTF and procedural geometry, live frame statistics.</sub>
</div>

---

## Features

### Renderer

| | |
|---|---|
| **Physically based shading** | Cook–Torrance GGX with metallic / roughness / ambient-occlusion inputs, per-material — as constants, as a packed ORM map in glTF's channel order, or both, since the map multiplies the constants |
| **Lighting** | Clustered forward: the view frustum is cut into 16x9x24 froxels and each fragment loops only the lights that reach it, so the count is bounded by what overlaps one small box rather than by the shader. Directional, point and spot, with distance attenuation and a smooth cone falloff; directionals are never clustered because they reach everywhere |
| **Cascaded shadows** | Four 2048² D32 cascades in one array image, fitted to the camera by bounding sphere and snapped to the texel grid so edges do not crawl; per-cascade normal offset, 3×3 PCF, and a cross-fade across each split |
| **Normal mapping** | Tangent-space, with glTF-convention `vec4` tangents (handedness in `w`) generated for procedural meshes too |
| **Camera views** | A second camera draws over the main one from its pose through its own lens: a depth-only clear for a view-model, render-layer masks on cameras and renderables, priority and enabled flags, a Cameras list in the editor. No split screen ([ARCHITECTURE.md](ARCHITECTURE.md) 5f) |
| **Frustum culling** | Gribb–Hartmann plane extraction; the scene pass culls against the camera, the shadow pass against the light, so nothing off-screen pops its shadow in and out |
| **HDR + bloom** | Floating-point scene target, luminance-thresholded bright pass with a soft knee, separable half-res blur, then tone map and sRGB encode — exactly one encode, at the end of the chain. A scene can instead declare its values display-encoded (UNORM textures, no bloom, a clamp) for 2D art authored against an 8-bit framebuffer, optionally cut to RGB565 |
| **Transparency** | A blended pass after the opaque one and after the sky, sorted back to front, with depth writes off — per-material, mixed, added or premultiplied, and particles ride the same pipeline |
| **Alpha cutout** | A per-material alpha threshold discarded before shading, so foliage and grates keep a hard edge and stay opaque instead of sorting against themselves in the blend pass — and it reaches the shadow too: a leaf casts its holes, on a second depth pipeline that culls neither face, while a blended surface casts nothing rather than a rectangle |
| **Sky and fog** | A procedural gradient sky drawn as a fullscreen triangle where nothing else claimed the depth, and exponential-squared distance fog, both authored per scene |
| **Emissive** | A per-material emissive colour and strength, driven above 1.0 to trip the bloom threshold. A lit material may also name an emissive map (`EmissiveTexture`) that the emission is multiplied by, carried in the overlay slot; the shader samples it from shader batch W6-1, so until then the whole surface glows |
| **Blended soils** | A lit material may blend four soil pictures by a weight map (`SoilBlend`: red, green, blue and alpha are soils A to D, each repeated `Scale` times across the mesh's UV), for a ground that is one mesh. The shader samples it from shader batch W6-1, so until then such a ground draws with its own maps |
| **2D sprites** | An unlit material can be drawn as a 2D sprite: its texel times its tint times an ambient, plus an additive overlay map (a baked lightmap) that the tint does not dim, clamped per draw as an 8-bit target would — carried in the per-draw record's unused fields, so the record stays 128 bytes. Lit by 2D point lights through a normal map, lying flat or standing up (an upright statue lit up its height), with an optional Blinn highlight from a gloss map |
| **Ground bias for decals** | A blended mesh that lies on another one (a ring under a unit, a scorch mark) flickers by rounding; `Ground Bias` in the material inspector draws it with a small depth bias toward the camera, so it wins the tie and nothing else changes. The recipe: a mesh that follows the ground, Transparent on, a sorting layer below zero, Ground Bias on. Off by default, and no pipeline is built until something asks ([ARCHITECTURE.md](ARCHITECTURE.md)) |
| **2D draw order and nine-slice** | A **sorting layer** is the first key of both passes (in the blended pass it overrules depth, so a HUD strip sits over a nearer sprite; in the opaque pass it only reorders the calls, since depth still decides what is in front), **y-sort** ranks a draw by its origin's world y plus an offset so a lower sprite is drawn later, and a scene that sets neither is drawn in the order it always was. A **world nine-slice** (`NineSliceComponent`) is a panel or a ground strip of up to nine quads whose corners keep their pixel size while its edges stretch to a box of any size; its size is the box, so the scale tool writes the size and leaves the scale alone. A sheet of 64 cells is one draw call and 64 separate PNGs are 64 (counted device-free in `test_renderplan`). A texture's filter, wrap, mip chain and alpha border can be set in the editor's **Texture Import** panel (click a texture in the Content Browser; *Pixel art* is nearest, clamped, one mip level), which writes the `.meta` keeping its identity |
| **Texture sampling** | A generated mip chain and anisotropic filtering, both guarded on the device actually supporting them; a picture whose `.meta` says nearest is sampled with no anisotropy, so its texels stay whole |
| **Anti-aliasing** | 4× MSAA, resolved into the image the editor samples |
| **Pipeline cache** | The driver's compiled pipelines persist to disk between runs, validated against vendor, device and driver UUID before reuse |
| **Grid** | Procedural infinite ground grid, depth-tested and analytically anti-aliased |

### Assets

- **glTF 2.0** import via tinygltf — meshes, materials, texture references, **skins and animations**
- **Wavefront OBJ** import
- **Textures** through `stb_image`, with per-material descriptor sets cached by their four maps and given back to the pool when a texture is reloaded or dropped
- **Procedural geometry** — cube, sphere, plane, and a heightfield **terrain generator**; and **terrain from a heightmap** — a 16-bit or 8-bit grayscale PNG or a raw 16-bit file, read once and drawn and collided as one grid ([Terrain from a heightmap](#terrain-from-a-heightmap))
- **Shared materials** as `.material` assets — one asset, many entities, edited once; create and assign them from the content browser, or detach an entity with *Make Unique*
- **Scenes and prefabs** as readable JSON (`.scene`, `.prefab`), parsed by a hand-written reader with no external dependency

### Simulation

- **Input** — named actions and axes over keyboard, mouse and gamepad; any bound source satisfies an action, so a pad and a keyboard drive the same game without either knowing about the other. The pointer can be **locked** for mouse-look: the editor takes it back between plays and losing the window always releases it, so a captured cursor cannot trap you. **Gamepads** have four sticky slots (a pad keeps its slot while it is plugged in and a returning one takes its own back, and two pads of one model keep theirs when the first is unplugged), a binding can name a slot, a stick's dead zone, saturation and curve are the game's to set (the defaults are the old arithmetic to the bit), and rumble and the phone's vibrate are a request a tick may make and a replay never repeats. The controls are an `.inputmap` file (the manifest's `InputMap` key; `assets/input/default.inputmap` is the engine's own) that the editor's **Input Map** panel edits beside a live Pads monitor, and a game's controls screen rebinds through `Input::BeginListening` and saves only what the player changed (`SaveControlOverrides`: what the game's own code bound is not written down)
- **Fixed-step physics** with an accumulator capped so a hitch costs fidelity rather than exploding the solver
- **Time control** — a game's own time scale (0 to 16), pause, hit-stop (real seconds) and a world hold that freezes the engine's physics, flipbooks, scripts and contact events while layers keep ticking, through `TimeControl` in the registry's context. It paces the loop and never changes what a tick does, so a run reproduces itself under any pacing and a replay does not record it; three rules enforce that (a hold only inside a tick, a pause refused inside one, a script's requests expire by themselves), and a `--frames` replay that a per-frame pause has stopped fails instead of passing. The editor's Step is exactly one tick, and the toolbar has a time-scale slider. A script gets three requests of it from ABI 14.2; `assets/scenes/TimeStutter.scene` records a run whose pacing keeps changing
- **World queries** — a ray (the nearest hit, or `RaycastAll`: every collider it meets, one hit per entity, nearest first), an overlap by sphere, box or capsule (`OverlapShape`, with the way out and how deep in `OverlapShapeHits`), a point query (`OverlapPoint`) and a ground check, against *colliders* rather than render bounds, and against the shapes the solver collides: an oriented box, a true capsule, a hull's faces and terrain, not the bounding box of each (a ray that grazes the empty corner of a rotated box, a capsule's shoulder or a chamfered hull no longer hits it). One `QueryFilter` carries the ignore, trigger, layer and mover-mask rules, and `approximateShapes` gives a game the old answers while it moves. `ShapeCast` and `ShapeCastAll` sweep a sphere, a capsule or a box along a motion against every collider kind (and terrain in the solver's own model) and report the first or every contact: the fraction, the point on the target, the normal toward the shape and whether it began overlapping, with a resting band so a character standing on the floor is not "overlapping" it and an accept hook for one-way platforms (translation only; targets are static; concave level geometry waits for HP11). A hot-reloaded script has `raycast`, `isGrounded`, `raycastAll`, `overlap` and `shapeCast` (ABI 14.7)
- **Collision** — sort-and-sweep broadphase; a narrowphase of four shapes and four pair tests, because a sphere is a capsule whose segment has no length: nearest points between segments for the round pairs, segment-against-box for a capsule or sphere against a crate, the separating axis theorem over fifteen axes with Sutherland–Hodgman clipping for box against box, and a heightfield for terrain — which is a function rather than a triangle soup, so the cells a shape can touch are an index range and the seams need no internal-edge filtering. Mass-weighted impulse response with Coulomb friction, slop-limited positional correction so stacks settle instead of vibrating, speculative contacts so a fast body lands on a wall rather than through it, immovable collider-only obstacles, and non-resolving trigger volumes (a trigger reports a kinematic body, and a contact event carries where, how hard and how fast; layers can be named in a scene and two entities told to pass through each other). The solver's tuning numbers (iteration counts, slop and correction, rest speed and bounce burial, the sleep numbers and wake distance, the material of a bare collider, and the rate of the solver inside a game tick) are a block of the scene's physics settings with defaults that are the values it always had: nothing about a scene that sets none of them changes, a scene file carries only the ones that differ, the state hash folds them only then, and the Inspector shows them under World Physics
- **Joints** — point, distance and hinge constraints between two bodies or between a body and a fixed point in the world, solved in the same iteration as the contacts so a body held by a rope *and* resting on the floor satisfies both at once. A rope resists stretching only, so a chain can fold; the position pass sweeps four times re-reading as it goes, which is what makes a five-link rope hang at its length rather than half a per cent longer
- **3D audio** with a from-scratch WAV decoder (8, 16, 24 and 32-bit), Ogg Vorbis through `stb_vorbis`, FLAC through `dr_flac` and MP3 through Media Foundation on Windows and `dr_mp3` everywhere else, loop points read from a WAV's `smpl` chunk and an Ogg's `LOOPSTART`/`LOOPLENGTH` tags, a primary Audio Listener (or the primary camera) in world space, four rolloff models, spatial blend, a planar mode for 2D games, listener-relative panning, volume groups and a voice cap with priority stealing, a duck rule that turns one group down while another sounds and a master limiter (both off until a game asks), a low-pass for each voice and a distance rule that closes it as a source walks away (`AudioPlayParams::lowPassHz`, `AudioSourceComponent::lowPassAtMaxHz`; off until set; there is no reverb), long music streamed from its Ogg, MP3 or FLAC file on request instead of decoded whole (`AudioPlayParams::stream`), all of it summed by the engine's own software mixer (XAudio2, ALSA, AAudio or CoreAudio only play the result; ALSA is the one of the four that has been built and run: the Windows output device is written and not yet built, and the AAudio and CoreAudio edits have never been compiled, see UPGRADING.md's S10 step 5 entry)
- **Audio diagnostics** (S34) - meters of what the mixer outputs, the time its blocks take, the voices and groups, and what each backend knows of its stream (callbacks, underruns, latency), from `AudioEngine::Diagnostics()`, which never waits for the audio thread; `--audio-stats` prints an `[Audio]` block at the end of a `--frames` run, the perf overlay, report and log line gain a sound segment once a sound has played, and the editor's statistics panel has a SOUND section. The limiter's deepest cut and the factor each ducked group is at appear in all of them while there is something to say. The device backends' counters other than the headless one have been exercised only against ALSA's null device
- **In-game UI** — text, panels, buttons and a text field, anchored so a HUD authored at one resolution survives every other; a script reads what was typed and hears it submitted; and, since S14, a check box, a radio group and a slider (the pointer rules are pure functions, a value that moves is part of what a tick is handed, so a replay reproduces a menu session), buttons that take a picture per state, a tap that lands on UI is not also the game's (`pointerOverGame` is decided before the ticks), opt-in focus navigation with a pad or the keyboard and a focus ring, and a script that reads, writes, enables and focuses them through `ctx->widgets` (the sample plugin's `SettingsMenuScript` is a settings menu)
- **Particle systems** with per-emitter pools, so two emitters cannot starve each other, and with a spawn sequence that is the same every play, at every frame rate and on every standard library (a stateless draw keyed by the run seed, the emitter and the spawn's number)
- **Deterministic random numbers**: `RandomService` in the registry context gives named, optionally salted streams on one portable integer generator (SplitMix64), with the engine's own float, range and shuffle conversions instead of `std::uniform_*`; a scene load restarts them, they are in the state hash from the first draw, a claimed run seed travels with a recording, and a script draws through the plugin ABI (14.3) from a shared stream or its own entity's
- **Job system** — a worker pool with a counter fence, used where the work is genuinely independent: terrain generation, per-vertex tangent bases and particle integration. Command recording, the transform hierarchy, scripts and collision response stay on the main thread on purpose, and the code says why
- **Skeletal animation** — glTF skins and animation channels with LINEAR, STEP and CUBICSPLINE interpolation; joints are reordered parent-before-child at load so a pose is one forward pass, the joint palette lives in a storage buffer indexed per draw, the shadow pass skins from the same palette, and the render bounds follow the pose so an animated character is not culled against its bind box. The palette holds 8,192 matrices a frame (every skin's joints share it; `"SkinPaletteMatrices"` in `game.manifest` changes it, 64 bytes a matrix in two buffers); when a crowd needs more, the skins on screen are served first, the rest stand in their bind pose, the `[Counts]` block says `Skinned dropped` and the log warns (HK1)
- **Levels of detail** (HK3) — a `LodComponent` lists a mesh and a switch distance per level (level 0 is the entity's own mesh); the camera's distance to the bounds chooses, with hysteresis so a unit on a boundary does not flicker, and the shadow passes draw the same mesh. A rigged unit's levels share its rig (compared joint by joint), or are marked unskinned and drawn rigid. Culling, picking, physics and the material stay the entity's own mesh's. `[Counts]` says how many units were drawn at each level and the triangles drawn, only in a scene with levels.
- **Animation events, tweens and sockets** (S18) — a sprite flipbook names the cells that fire an event (`SpriteEventsComponent`, scene key `SpriteEvents`) and a skinned model's clips name times that do (a sidecar `<model>.events.json`), and what fired is read by QUERY: a script or a layer reads the sprite list, which is this tick's (on the simulation tick, so it is in the replay), and a LAYER reads the skeletal one in `OnUpdate`, which is this frame's (on the frame clock, for a footstep sound and never for a hit; a script is given none, because a tick that read it would make the hash a function of the frame rate); both have a `finished`, the tick a one-shot ran out. `TweenSystem` moves a position, rotation, scale, material tint, camera height or a script's state value over a duration along one of 31 easing curves (`Easing`, built on `DetMath` alone and held bit for bit to a Python transcription), once, looped or ping-ponged, on the tick, and hashed only while one runs. A `BoneAttachComponent` makes a prop ride a named joint of a skinned entity, as a PRESENTATION pass after the pose is evaluated, so where a hand is drawn never changes what the simulation reads. A script gets the tweens, the flipbook control and the sprite events through `ctx->animationEx` (script ABI 14.12); the Inspector edits the keys and the socket and lists the tweens that are running. Nothing in the existing flipbook arithmetic, scene, hash or picture moved (ARCHITECTURE.md 8g, UPGRADING.md)
- **Driving a rig** (HK2) — a switched-to clip can start partway in (`startPhase`) or where the last one was (`keepPhase`); `SocketSystem::JointWorld` tells a layer where a joint is in the last frame's pose (one frame behind, never for a hit), and an emitter on a socket spawns there; a `JointOverrideComponent` turns up to 8 joints over the clip (a rig with no clip stays in bind pose) in their local space, additive or replacing, with a weight, so a turret or a torso aims while the walk plays (runtime only: in no scene and no hash). Off unless asked for (ARCHITECTURE.md 8g)
- **Feedback and juice** (S27) — an effect is a prefab with an emitter and, usually, the built-in `TimedDestroyScript`, whose `Lifetime` is read as TICKS of the fixed step (`Effects::LifetimeTicks`: the nearest whole tick, never under one), so an effect entity is in the state hash and is gone on exactly the Nth tick at every frame rate; `Effects::Play(registry, prefab, position, parameters)` makes one (a tint, a count scale and a lifetime applied on the way in) and `Effects::Stop` ends one gracefully, and a script does both through `ctx->effects` (`playEffect` returns the token the root WILL have, queued to the end of the tick that asked, like `spawnPrefabEx`; the sample plugin's `EffectDemoScript` over `assets/prefabs/SparkBurst.prefab`; plugin ABI 14.15). What is HEARD is presentation: a `SoundCue` (a `.cue` JSON file: clips with weights, `Random`, `Shuffle` or `NoRepeat`, a volume range, a pitch range, a cooldown) is chosen by `SoundCue::Resolve`, a pure function of the cue, its memory and a request, over a stateless draw keyed by the cue, a counter, a caller key and the draw's index (`PresentationRandom`: integer arithmetic only, held bit for bit to `tools/cue_ref.py`, no simulation stream touched), and an audio source's optional `Cue` key plays what its cue chooses. A sprite or skeletal event whose name starts with `cue:` or `fx:` starts a cue or an effect (`AnimationFeedback`): a sprite event is hashed state, so it may do both, a skeletal event is frame-clock state, so it may start a sound and never an entity. Nothing a cue starts is in the ledger or the hash, an effect's entities age in ticks and its particles by the dial's `worldDelta`, so a hit-stop or a hold freezes both and a time scale slows both, and there is no pool: an effect costs 5.8 microseconds to make and destroy (`spawn_bench`)
- **Scene switching with persistent entities** (S19) — a level change that keeps the player, the camera and the HUD: tick an entity **Persist on load** in the Inspector (scene key `"PersistOnLoad": true`, written only when set; `PersistOnLoadComponent`) and ask for the next scene as a **Switch** (`SceneManager::RequestLoad(path, LoadMode::Switch)`). A Switch keeps every tagged entity and everything that hangs from one, destroys the rest one entity at a time, and loads the file beside them: a kept entity is the same entity (handle, stable id and components as it was), a kept entity whose parent goes becomes a root where it stood, a kept joint whose other end goes hangs from the world, and a file entity that asks for an id a kept entity holds is given the next one with the references to it following. Every call that does not say Switch is the Replace it always was and ignores the tag, and so do Stop, Undo, Redo, a New scene and Play. A load leaves a `SceneLoadInfo` (from, to, mode, generation) in the registry's context for a layer to read inside `OnSceneChanged`, `SceneManager::LastLoadFailed()` says whether the last load that was applied failed, and a recording that crosses a load is indexed by the RUN's tick (`SimulationClock::runTick`) and carries a `load` line, so a replay of a two-scene run reproduces and a corrupted checkpoint after the load fails at its tick. What outlives a level that is in no entity is the **globals** (`GlobalState`, `core/GlobalState.hpp`): named floats and strings in the registry that every load leaves alone, that are in the state hash while there are any, and that the editor's Play and undo snapshots carry (so Stop forgets what a play session set) and a scene file never does (section 8i of `ARCHITECTURE.md`). A script reaches both through the plugin ABI's **globals block** (14.16: `ctx->globals`): `getGlobal`/`setGlobal` and `getGlobalString`/`setGlobalString` act at once, `loadSceneMode(path, 0 or 1)` asks for a Replace or a Switch at the end of the frame, and `lastLoadFailed` answers whether it worked; the sample `LevelSwitchScript` over `assets/scenes/LevelSwitchReplace.scene` and `LevelSwitchSwitch.scene` carries a score and a visit count across both kinds of load, and `tools/check.sh replay` pins the two recordings
- **Scenes beside the open one** (X4) — `SceneManager::RequestAdditive(path, id)` opens a second scene BESIDE the world that is running and `RequestUnload(id)` takes it away, both applied at the end of the frame they were asked in (an unload before a load, each in request order, after any Replace or Switch asked the same frame). Ids are the caller's, 1 and up; 0 is the primary scene's. The primary scene alone owns the physics, environment and rendering settings, the clock, the random streams and the event queue: an additive file brings entities and nothing else, they are marked `SceneMember{id}` (runtime only, in no file), numbered as a Switch numbers them (the file's own id where no live entity holds it or still names it, else the counter's next, with the file's references following; the counter never hands a number out twice, but a number a destroyed entity held can come back, so an id is not a handle across an unload), and an unload destroys exactly them one at a time (a child that is not a member is re-rooted at its world pose, a joint across the boundary is released). A refused request, whatever the reason (a file that is not there, an id already loaded, scene 0), changes nothing and says why. It is recorded as `load <tick> additive <id> <path>` and `unload <tick> <id>` lines, so a replay of a run that streamed a level reproduces, and a world that never used the calls hashes as it always did (section 8k of `ARCHITECTURE.md`).
- **Loading a level without a hitch** (X4) — `AssetPrefetch` (`core/AssetPrefetch.hpp`) reads a level's pictures, glTF models and clips on the job system's workers BEFORE the level is asked for, and the registries take a finished decode where they used to decode: `SceneManager::Prepare("assets/scenes/Level2.scene")` while the player is in level 1 (a door, a trigger at the exit) parses the file with the real loader, asks for every asset it names and returns at once; `Progress` and `IsPrepared` feed a loading bar from a layer's `OnUpdate`; `RequestLoad` then swaps as ever, and a swap that arrives before the workers are done waits for them and is applied by the same call, so the load happens at the tick that asked for it whatever the decoders did. Nothing here is in a hash, a recording or a tick: a run's recording is the same file byte for byte with the cache off, on, slow or failing, and `IsPrepared` and `Progress` are unavailable inside a tick because a number that depends on how fast a machine decodes is not something a tick may read. GPU uploads stay on the main thread and `SceneManager::PrewarmStep` bounds how many a frame does (the app calls it with two). The cache is off in the library and the app switches it on unless the run is `--hidden`, `--headless` or `--replay`; a game that never calls `Prepare` or a `Request*` loads exactly as it did. `tools/bench/spawn_bench.cpp` prints what it saves on the machine it runs on (the sixth measurement; 24 pictures and four clips: about 48 ms of decoding on the main thread against about 4 ms of Prepare, swap and takes, on a shared four-core box with no GPU upload in either, so read it on yours; section 8k of `ARCHITECTURE.md`).
- **Scripting** — built-in components plus a **hot-reloadable C++ plugin**: rebuild the script target while the engine runs and the new code is swapped in without a restart (the editor can run that build itself: **Rebuild scripts**)
- **3D camera rigs** (HU18) — a `CameraRig3DComponent` on any entity is a virtual camera: **follow**, **orbit**, **strategy** (pan, zoom and rotate inside bounds, edge pan), **first person** (the eye on a target, HP10's aim deciding the look) or **rail** (an HU8 spline). The highest priority active rig drives its camera and a change blends over a number of ticks along an easing curve; a sphere cast pulls a camera in from the world, and a trauma shake is drawn and never simulated. It runs on the tick, so a layer that aims through it replays; a scene with no rig is the engine as before, bit for bit (`tests/smoke/camerarig3d.scene`, ARCHITECTURE.md 5e)
- **Switching entities off, and tree prefabs** — `Activation::SetActive(registry, entity, false)` takes an entity and everything under it out of the world without deleting it: no collider (its contacts end and a body hung from it falls), no script, flipbook, particle, animation or light, no drawing or shadow, no row or click in the UI, no voice (a source on it falls silent), never the camera, the sun or the listener; the flag is saved as `"Active": false`, undone, hashed only while set, shown in the editor (an *Active* box, dimmed rows) and set from a script by `setActive` (plugin ABI 14.6, queued). `tools/verify-activation.sh` renders a scene with a subtree switched off and the same scene with it deleted and requires the same PNG, byte for byte. A prefab may be a TREE (an entity with children saves its subtree; every parent and joint link is rebuilt inside each instance, and a root that hangs from a parent is saved where it stands), `destroyEntity` and the editor's Delete take the subtree, and `Ctrl+D` copies it. POOLING needs no engine type: switch the entity off instead of destroying it, keep your own free list, and to place one from per-frame code write its transform and then call `SetActive(true)` in the same step (a write to an interpolated entity outside a tick is draw-only and the next tick puts it back; switching an entity ON forgets that it was drawn where it was, so it appears where you put it, and a `SetActive(true)` on one that is already on changes nothing). From a script `setActive` is queued and order-independent, every switch-on before every switch-off, so a pass that releases and re-acquires the same entity leaves it off: take a just-released entity from your free list on the next pass. Switching a body off ends its contacts, and their Exit events come in an unordered container's order unless `PhysicsSettings::sortedContactExits` is set, so set it if you read contact events by index while deactivating bodies that touch something. A hidden or switched-off quad no longer holds a texture-coordinate slot, which was what both games' hand-rolled pools worked around. A `PrefabPool` was measured and NOT built: re-applying the document to a reused instance (`spawn_bench`) is 1.2x faster than instantiating and destroying one, and the plan's gate is 2x
- **Names, groups and signals** — find an entity by name or by group (`EntityLookup`, and the plugin ABI's lookup block from 14.1), put it in a group from the Inspector or from code (groups are saved in the scene, a prefab and every undo step, and are part of the state hash), and signal between parts of a game through an `EventQueue`: an event arrives one tick after it is emitted, in an order that does not depend on who emitted first, and is refused outside a tick, so what a replay sees never depends on the frame rate. `assets/scenes/SignalDemo.scene` runs an emitter and two listeners from the sample plugin
- **Player files and settings** (S20) - a per-player folder that a run can move (`--user-data <dir>`, `SUPERSONIC_USER_DATA`) and a file layer that survives a kill (`UserFile::WriteAtomic`: a unique temp, flushed and synced, an optional `.bak`, a rename; `ReadRecovering`: a refused file is moved aside and its backup read), a JSON writer that cannot make a document the reader refuses (`Json::Writer`) and `PlayerSettings`, the options a player chose (window, fullscreen mode, present, frame limit, render scale, UI scale, volumes by group name, language, the controls they changed, and a game's own keys) read tolerantly per field and applied through the objects the engine already publishes. Nothing here is simulation state, and a replay reproduces under any settings file for a game whose ticks do not read one (the ways a setting does reach a run - the UI scale a script can read, the window shape a camera rig is fitted to, the frame cadence of a parented or interpolated world - are in 8j). A game opts in; the engine never loads one on its own. [ARCHITECTURE.md 8j](ARCHITECTURE.md#8j-where-a-game-writes-and-why-a-players-settings-are-not-state-s20).

- **Save slots** (S20) - `SaveGame::Write`, `Read`, `List`, `Delete` and `Restore` (`core/SaveGame.hpp`), a game's saves as files in the player's folder (`<UserDataDirectory>/saves/<name>.sav`) over the file layer above: an envelope of `Slot` (a name, a play time and a `SavedAt` that THE GAME gives, never a clock the engine reads), `Globals` and `Snapshot` (the scene codec's document, entities named by their stable ids); a slot name that cannot leave the folder; a rotation of N generations (default 3: `x.sav`, `.bak`, `.bak2`) that a process killed at any step leaves whole; a `List` that reads the head and the last bytes of each file and never a snapshot, and tolerates a truncated, hostile or newer file; a version number and a migration table (one pure function per hop; a slot from a newer build is refused with a sentence and never loaded or moved); and `Restore`, which is a REPLACE through the scene-change path at the frame boundary (a failed restore destroys nothing and is `SceneManager::LastLoadFailed`), recorded as `load <tick> replace saves/<slot>.sav`, so a replay needs the same slot; call `Write` and `Restore` from a tick (a layer's `OnFixedUpdate`, a script), not from per-frame code, whose load lands on whatever tick the frame ended on. A slot brings back what the scene codec writes (every entity's transform, body velocity and mass, collider, parent, stable id, the globals, gravity, the environment) and NOT what a run adds: a body's sleep state, a script's `state`, the scene clock and the random streams, measured and tabled in 8j (a restore alone continues differently from the original; with those four put back by hand the 61 hashes are identical in that world), and a restore also RESETS, as a scene load does, what the engine holds beside the world: the time dial and any hold or hit-stop, events not yet delivered (the next tick gets `SCENE_LOADED`), the audio ledger, the frame's animation events, the collision exceptions and the contact tracker's memory (a pair already touching is announced as an `Enter` again), each measured in 8j. A game opts in; the engine never writes a slot, and a run that uses none records and hashes as it did. A game that needs the run to continue exactly asks `Write` and `Restore` for `SaveGame::SnapshotMode::Runtime` (S20R): the slot also carries sleep, script, clock and random-stream state, entity handles, pool order, contact memory and the game's own contributors, and a restored run gives the same hash at every tick (same build, step and inputs); the default stays `Gameplay`. [ARCHITECTURE.md 8j](ARCHITECTURE.md#8j-where-a-game-writes-and-why-a-players-settings-are-not-state-s20).

- **Lockstep networking, the wire and the tick's input (S26, round 1 of three)** - a tick is fed by a `TickInputProvider` (`core/TickInputProvider.hpp`: live, recording, replaying and QUEUED, the last handing the tick that was pushed for a run tick and refusing a tick that was not), one function feeding a tick for all four, so a networked run is a replay whose file arrives over a wire; and `core/net` holds the wire alone: a bounds-checked, endian-fixed `BitWriter` and `BitReader`, an abstract datagram `Transport` (at most 1,200 bytes) with a `LoopbackTransport` on a virtual clock (one latency on a virtual clock, which is what makes every test of it exact: a datagram is lost only by an inbox that is full or an address nobody holds, and a latency changed between two sends reorders them; a link that loses, duplicates and reorders on a schedule is round 2's), and a per-tick command packet (the last N ticks' commands repeated in every packet, CRC-32 sealed with the game's protocol id: the seal catches a corrupted datagram and another game's, it is NOT authentication, since the id is public and the slot is the sender's own word, so round 2's ring binds a slot to its source address). The queue takes a tick from the one the run is at to 1,023 ahead of it and no further, so a flood of far-future ticks costs a counter and never the tick the run waits for. Nothing opens a socket yet, no peer exchanges ticks yet, and no game sees a difference: a second `SimulationHost` with the same input bindings is now allowed in one process (a second peer takes turns by frame; ARCHITECTURE.md section 3 states the limits measured: the quit latch, the plugin's scripts, which belong to the host that loaded them, and what a refused tick has already latched), and one with other bindings still throws. The plan is `docs/planning/2026-11-27-plan/cards/S26.md`.
- **A bad link, a clock and a lockstep session (S26, round 2 of three)** - `core/net` gains `LinkSimulator` (a `Transport` that wraps a `Transport`: MTU, loss, a burst chain, a bandwidth cap, latency and jitter, reordering and duplication, seeded by a generator of its own and pinned per named preset), `NetClock` (round trip and offset by the sample of least round trip, a suggested input delay and a planned start), a second sealed packet kind (`SyncPacket`: the ack and the clock) and `LockstepSession`: a per-player tick-indexed ring over any `Transport` that fills a `QueuedInputProvider`, composing a tick ONLY when every player's input for it is held and with each player's own bytes, with redundancy, acks, a local input delay and a stall report that says who is missing and for how long; a silent peer is reported and never replaced by an input. The wall clock decides only WHEN a tick runs, never what it computes: `test_netlink` runs a real pacer and session per player over every preset and holds every executed tick to an oracle. Still nothing opens a socket, and no game sees a difference (`UPGRADING.md`, additive); round 3 is the real UDP transport and the demo.
- **Real UDP, a reliable channel, a handshake and the end-to-end proof (S26, round 3 of three)** - `core/net` gains `UdpTransport` (a non-blocking datagram socket drained once a frame from the main thread: no thread; `127.0.0.1` in every test; `SocketRuntime` owns Winsock's start and stop and `SupersonicCore` links `ws2_32` on Windows), `WallClockTime` (the ONE file of the folder that may read a clock: the wall clock decides only WHEN a tick runs), `TransportDemux` (one socket shared by the input exchange and the control channel), `ReliableChannel` (a minimal reliable ORDERED message channel: cumulative acks, the oldest window repeated on a fixed interval, a window of 32, dead after a timeout; for handshake and control only, never for input) and `HandshakeHost` and `HandshakeClient` (slots, the table, a check that both loaded the same world, and the start tick and the instant to begin on each machine's own clock, chosen with `PlanStart` from the joiners' measured round trips). The proof is real: `test_netproof` runs two or three `SimulationHost`s of `MainScene` over every link preset, each at its own frame rate and on its own clock, and holds the hash INSIDE every tick equal across the peers and equal to a lone host fed what the players sent, with a negative control whose first mismatch is exactly the tick whose input was damaged; and `tools/check.sh net` does it with two and then three PROCESSES over real UDP on `127.0.0.1` (`tests/net_peer_host.cpp`, `tools/verify-net-udp.sh`), plain, over a lossy `LinkSimulator`, and with the control. It finds the lockstep layer's edges as well as its claims: the two real defects it found (a push that must be retried after every pump, a pump after the host is gone) were in the glue and are held. **What the layer guarantees:** a tick runs only when every player's input for it is held, each player's own bytes; loss, delay, duplication and reordering cost stalls and never a different tick; a silent peer stalls the run and is reported, never replaced. **What it does not:** rollback, prediction, replication, a lobby, NAT traversal, encryption or authentication, and lockstep between machines whose arithmetic differs (arm64, Apple and MSVC are unmeasured). No game sees a difference (`UPGRADING.md`, additive; the one new Windows link is `ws2_32`).

### Editor

| | |
|---|---|
| **Dockable layout** | ImGui docking with saved layout presets |
| **Hierarchy** | Full transform parenting via drag-and-drop, with cached world matrices; a search box that finds an entity by name in a scene of hundreds; `Delete` deletes the selection AND everything under it (the row's menu also has *Delete (keep children)*, which promotes them to roots where they stood), and `Ctrl+D` duplicates the selection and its whole subtree, every component included, beside the original (a joint hung from a body outside the subtree stays hung from it; one hung from a body inside is hung from the copy). A row dims when its entity is switched off, or sits under one that is; *Save as Prefab* writes the subtree as a tree prefab (a root that hangs from a parent is saved where it stands), and placing it again selects the new root |
| **Inspector** | Every component editable, with a dynamic *Add Component* menu and *Remove Component* on each header's context menu, and an *Active* checkbox beside the name: unticked, the entity and everything under it are out of the world (no collider, script, drawing or sound) without being deleted. The Sprite Animation section edits the flipbook's event keys (a frame and a name each; a key past the run is flagged), a Bone Attach section picks the skinned entity and a joint from its skeleton's own list with an offset, and a read-only list shows the tweens a script has running (S18). |
| **Gizmos** | ImGuizmo translate / rotate / scale, `W` `E` `R`, with absolute grid snapping (translate rounds to the grid itself, not to the drag's start; rotate and scale step by degrees and by a factor; Ctrl inverts the toolbar's Snap), a Local / World toggle, an Origin / Center pivot, and in a 2D view only the axes that lie in the plane (S23: the toolbar's second row in the viewport); and the Collider tool, `C`: the selected collider's outline and handles (a box's faces and, in a 2D view, corners; a sphere's radius; a capsule's radius and ends), correct under rotation, scale and parenting, one undo step per drag, Ctrl snaps to 0.25; and the Path tool, `P`: the points, Bezier controls and Hermite tangents of a selected spline dragged on the view plane, snapped with the translate step, one undo step per drag (HU8) |
| **Selection** | Viewport raycast picking against real mesh bounds, not an assumed unit cube; a collider's `center` offset and a capsule are honoured, and an invisible trigger volume is selectable while Debug Draw > Colliders is on |
| **Play / Pause / Stop / Step** | Snapshots the scene on Play and restores it on Stop, so a scene can be authored, tried, and got back. Save, Reload and New wait for Stop, so the simulation cannot be written over the authored file - and Stop puts the editor back on the file Play started from, whatever a script loaded in between |
| **Undo / redo** | 64 steps over the scene serializer — `Ctrl+Z`, `Ctrl+Y`. Unsaved edits are starred in the toolbar and asked about (Save / Discard / Cancel) before a reload, a new scene, a scene opened from the browser, or Exit |
| **Animator** | Clip, speed, loop, the start phase and keep-phase of a switch, and a scrubbable time slider — poses evaluate every frame, so scrubbing shows the result immediately |
| **Time-travel rewind** | Scrub backwards through recorded simulation frames |
| **Fly camera** | The viewport has its own camera, so framing a shot in the editor does not move the game's; `F` frames the selection, `Home` frames everything drawn, and (S23) axis views, orbit, pan and dolly: see *Placing things and moving around* below |
| **Statistics** | Per-frame CPU zone timings, a frame-time graph plotted from the raw delta so a hitch is actually visible, entity count, draw/cull counts per pass, contact count, worker threads, script-host state |
| **Console** | Levelled, categorised engine log: level checkboxes, a category list, substring filtering (`a,-b`), times on request, repeats collapsed with a count, Copy, mirrored to a file beside the binary |
| **Interface** | Inter and Font Awesome embedded in the binary, an accent palette from the engine's own branding, image thumbnails in the browser, a floating viewport HUD, and DPI scaling from the monitor |
| **Packaging** | One-click standalone build of the current scene, and named export presets (`export_presets.json`, *File > Export...*) that choose the output folder, the manifest and the asset trees, refuse an export they can see is broken, and remove what the last one left (ARCHITECTURE.md section 9); `SupersonicEngine --package <dir>` does it from a command line or CI, and every package carries the licence texts in `licenses/` |

#### Placing things and moving around (S23)

Everything here is the editor's and lives outside the tick: it is in no scene, no hash and no recording, and a packaged game never runs it (`ARCHITECTURE.md` 7r).

| | |
|---|---|
| **Toolbar** | The viewport's second row: *Snap* (with an arrow that opens the steps: move in world units, rotate in degrees, scale as a factor; the defaults are 1, 15 and 0.1, and Snap starts off), *Local* / *World* and *Origin* / *Center*. Holding Ctrl inverts Snap while it is held. None of it is saved |
| **Snapping** | Absolute: with a step of 1 an object at 0.37 dragged along X lands on a whole number, not on 1.37 (ImGuizmo's own snap rounds the distance dragged). Only the axes the drag moved are rounded, in the parent's frame (the numbers the inspector shows) or the world's under *World*. Rotate and scale step relative to where the drag began (a bare click changes nothing). The scale tool always works along the entity's own axes (ImGuizmo's rule). The lattice is the parent's, and the entity's origin is what is rounded (with the Center pivot too) |
| **2D view** | An orthographic camera square to Z hides the Z handles; the XY grid is drawn at the snap step, thinned when it would be denser than 64 lines, with the x = 0 and y = 0 lines coloured (*View > XY Grid (2D view)*). It is drawn only while editing, never in Play, a packaged game or a game screenshot |
| **Navigation** | `Alt` + left drag orbits (3D), middle drag pans, the wheel dollies toward the pivot (the selection's centre, else the point ahead), the wheel with the right button down sets the fly speed, `Numpad 1` / `3` / `7` look along Front / Right / Top (with Ctrl: Back / Left / Bottom), `Numpad 5` flips perspective and orthographic (View > Camera has the same), `Home` frames everything drawn and switched on, `F` frames the selection (`Home` and `End` act on the scene only while the viewport is hovered or focused: they are ImGui's navigation keys too). In a 2D view the pan keys need the right button, so `W` is the gizmo's |
| **Dropping** | Drag a prefab, mesh or texture from the content browser onto the viewport: it lands on the first thing under the cursor (the ground within the far plane, in a Left or Right view the x = 0 plane, else a point ahead; in a 2D view, the z = 0 plane), snapped when Snap is on, as ONE undo step. *Edit > Drop to Ground* (`End`) rests the selection, and what hangs from it, on what is below it |

Not held by any suite on a machine without a person: a pointer drag, the orbit, the wheel, a drop, `Alt` on a desktop that takes it, the numeric keypad. The checklist for them is `docs/planning/2026-12-19-s23-local-handoff.md`, and `placement_host` (see `AGENTS.md`) runs the real editor with the grid and a placed gizmo for a picture.

### Platforms

Developed and tested on **Windows** with MSVC. **Linux** and **macOS** (MoltenVK)
build from the same tree.

**Android runs a game, as a NativeActivity shared library.** (macOS and iOS:
below.)
Measured on 28 September 2026: Penumbra (a game built on this engine in its
own repository) boots to its main menu on an API 33 x86_64 emulator, renders
through this Vulkan renderer (SwiftShader, Vulkan 1.2), takes taps on the menu
as clicks and loads its first level. What that took, all of it under
`src/platform/android/` or behind `#if !SUPERSONIC_WINDOW_GLFW` /
`if (ANDROID)`, so a desktop build compiles exactly the code it did:

- **The seam.** `src/platform/WindowBackend.hpp` names the window system a build
  reaches the screen through: GLFW on desktop, a *borrowed* native surface on
  Android. `Window.hpp` has a second class for the latter - the same public
  face plus a surface from the native handle, the drawable size, a clock and a
  callback for the window being taken away. iOS joins by adding itself to that
  one condition and implementing the same functions over a `CAMetalLayer`.
- **The entry.** The NDK's `android_native_app_glue` is compiled into the
  engine and `android_main` is the engine's (`AndroidApp.cpp`): it waits for a
  window, then calls the game's `SupersonicMain(argc, argv)`, and pumps the
  looper from `Window::PollEvents`. A game builds a `SHARED` library instead of
  an executable; everything else links as on desktop.
- **The ABIs.** The same tree builds for arm64-v8a, armeabi-v7a and x86_64. The
  32-bit build is where a non-dispatchable Vulkan handle is a `uint64_t` rather
  than a pointer (`VK_DEFINE_NON_DISPATCHABLE_HANDLE`), so a `reinterpret_cast`
  through `uintptr_t` is ill-formed there and, where it compiles, keeps half
  the handle; `renderer/VulkanHandle.hpp` is the one way the engine turns a
  handle into the 64-bit number an ImGui texture id or a draw key holds, and
  back, on both builds. A `size_t` product is 32 bits there too: a tilemap's
  cell count and a nav grid's cap check are computed in `uint64_t` for that
  reason. Since 28 October 2026 the engine compiles and its suites pass at 32
  bits (GCC `-m32` on Linux as the stand-in; the NDK's armeabi-v7a links); no
  32-bit device has run it.
- **The lifecycle.** The swapchain and surface are destroyed inside
  `APP_CMD_TERM_WINDOW` and rebuilt on the next window; the frame waits while
  the app is paused or has no window, and restarts its clock instead of
  counting the time away as dropped. Focus loss reaches `Input::WindowFocused`,
  and frames keep running for a quarter of a second after the activity pauses
  (while it still has its window) so that a game pausing on focus loss sees it:
  Android reported the pause before the focus in most Home presses measured.
- **The swapchain** presents with an IDENTITY pre-transform and the window's
  extent, lets the compositor rotate, and does not rebuild on the
  `VK_SUBOPTIMAL_KHR` Android returns for exactly that; composite alpha is
  chosen from what the surface offers.
- **Input**: touch contacts (up to eight, ids stable across moves, pointers
  going down and up mid-gesture), the first finger of a gesture as the mouse
  (position and left button, with a tap too quick for any frame held for one),
  Back as Escape, keyboard keys, and gamepads through
  `src/platform/Gamepads.hpp` (platform-neutral, every connected pad into the
  four pad slots; buttons latched like keys; whether a pad has a vibrator is
  asked once, the first frame it is seen, and rumble and the phone's vibrate go
  through `SupersonicActivity.vibrateDevice`: written and not built). Measured: taps and holds, Back, and injected gamepad
  buttons reaching the game. Not measured: more than one finger at a time
  (`adb shell input` injects one pointer) and pad sticks, triggers and hats.
- **Audio**: AAudio, with `AudioMixer` pulled from its data callback. The
  stream is closed when the activity pauses and a NEW one is opened when the
  app is certainly in front (focus gained with a window, a finger on it, or a
  second after the resume on a phone that never sends the focus; never from the
  resume itself), retried on a 1, 2, 4 ... 30 s schedule if the open fails, and
  reopened when the output device goes away or the client sees the stream
  disconnected. **Nothing was ever heard on a device**: the emulator ran with
  `-no-audio`, and only `dumpsys audio` was read (the stream started, paused on
  Home, started again on return, released on quit). A report that the sound is
  gone after a minimise on an Android 17 phone (2026-11-08) has NO confirmed
  cause; this lifecycle is the defensive answer, its policy is tested on the host
  (`test_audiowake`, `test_audiostreamkeeper`), and the log says what a device
  did (`AAudio suspend` / `AAudio resume` lines, the frames pulled two seconds
  after). The AAudio calls themselves, and the reopen on a disconnect, are
  unexercised.
- **Vulkan**: the vendored headers (the NDK has no `vulkan.hpp`), the NDK's
  loader, VMA's entry points fetched at run time (`libvulkan.so` below API 28
  does not export the 1.1 ones), no validation layers.
- **The Java side**, one small class: `SupersonicActivity`
  (`src/platform/android/java/`), a NativeActivity a game's manifest names in
  its place. It does the two things only the UI thread may do: immersive
  fullscreen (both system bars hidden, and hidden again after Home and resume;
  measured with gesture and three-button navigation), and the window's
  **safe area** - whatever still covers the window, a bar that shows or a
  cutout - handed through JNI to `SafeArea::Get()`
  (`src/platform/SafeArea.hpp`, window pixels, zero on the desktop). The window
  itself is kept out of a display cutout (`LAYOUT_IN_DISPLAY_CUTOUT_MODE_NEVER`),
  so a game draws all of its picture where it can be seen: measured with the
  emulator's tall-cutout overlay, the window became 1184x720 beside a 96 px
  letterbox and the insets stayed zero. (Laid into the cutout instead, the
  insets read 96 px on the left.)
- **A report of how the last run ended**, opt-in: a game that sets the
  manifest meta-data `supersonic.reportUnexpectedExit` (and `supersonic.reportLog`,
  its log relative to the files directory, and optionally
  `supersonic.reportSkipWhenFile`, a file whose presence marks a scripted run, and
  `supersonic.reportTitle`, the game's name for the dialog's title, below)
  gets `PostMortem.java`. On Android 11 and later `SupersonicActivity` reads the
  system's `ApplicationExitInfo` records of the game's last processes and the
  end of its log before the native thread exists (which is what overwrites the
  log); when the newest unseen end was a crash, an ANR, a start that ended
  itself with an error status, or a kill of a process that was on the screen
  (`FOREGROUND_AT_MOST`), it shows a dialog - the build, how the process ended,
  the last log lines, a Share button for the longer text - and holds
  `android_main` back (`nativeSetHoldStart`, at most ten minutes, events still
  read) until it is closed, so a start that fails again cannot take it away. An
  end is marked seen once its dialog is up, and given up after three offers.
  **The title names the game**: `<name> closed unexpectedly last time` (Portuguese:
  `O <name> fechou sozinho da última vez`), with `<name>` taken in this order from the
  manifest meta-data `supersonic.reportTitle` when it is present and not blank, else the
  application's label (`android:label`, as the system's `loadLabel` answers it: the
  application's class or package name when the manifest declares none), else the neutral
  word `The game` (Portuguese `O jogo`), which is what is left when the label cannot be
  read or is blank; both are trimmed. A game whose label is its name sets
  nothing: Magic Portals Enhanced, labelled `Magic Portals Enhanced`, is titled with that,
  and a game labelled `Penumbra` gets, to the byte, the title this report had when the
  name was written into the sentence. The key is read as a string, like `reportLog` and
  `reportSkipWhenFile` (`reportUnexpectedExit` is a boolean): a value the manifest compiler
  stores as another type - digits, `true`, `1.5`, a colour such as `#abc` - reads as
  absent, and the label is used; a name of that kind is given as a string resource
  (`android:value="@string/title"`). The key is unrelated to the C++ `reportTitle` of
  `PerfOverlay::Settings`, which titles the performance report. The name is joined to the
  sentence by plain concatenation, never as a format pattern, so a quote, a percent sign
  or a brace in it is shown as written.
  The wording is `ReportText.java`, plain Java with no `android` import, run on a host by
  `test_reporttext` (Testing, below), whose pins cover that class only; the glue
  (`PostMortem`, `SupersonicActivity`) is compiled against `android.jar` and no device or
  emulator has yet shown the dialog with the new title.
  Measured on an API 30 emulator with a released APK: a native crash of the
  foreground game goes to the launcher with no message of its own, and its record
  reads `APP CRASH(NATIVE)`, status 11, importance 100, `trace=null` (Android 11
  keeps no stack for it, so the log's last line is what names the stage); a
  force-stop, a normal start and a kill of a cached process show nothing. No
  real phone has run it.
- **Two opt-ins for a GPU that cannot shade what a window asks of it**, both a game's `GameManifest` fields (not read
  from or written to `game.manifest`'s text), both measured on a Xiaomi Pad 5 (Adreno 640, 2560x1600) where a lit 2D
  menu drew at 8.8 frames a second, the GPU saturated and the game's thread idle (half the width and height of the scene
  target: four times the speed; MSAA, shadow passes and the present mode: nothing).
  `spritesOnlyScenePipelines` builds the scene pipelines with constant 0 of `shader.frag` set (`SPRITES_ONLY`, which only
  widens the unlit test), so the driver compiles the physically based surface, the clustered lights, the cascades and
  the probes away: for a game whose every scene draw is unlit, the same bytes (fixed-step captures of a menu and two
  levels, byte-identical on the tablet's GPU) from a shader the GPU schedules better (menu 117 to 75 ms, level 33 to
  25 ms). `dynamicResolution` (`DynamicResolution.hpp`) sizes the scene target by how fast the GPU draws it: the median
  frame of each 1.2 s window against a target (58 frames a second), the scale falling by the square root of the
  shortfall (a step that does not speed the frame up, as on a CPU-bound phone, is taken back and not tried again for half a minute, then a minute, then two), rising slowly after eight calm seconds (only an unpaced loop can show them), never for a capture or fixed-step run, the target created at its start size and stretched to
  the window by the same `ImGui::Image` as ever. On the tablet, together: menu 61.7, level 2 61.7, level 1 76 frames a
  second, from 8.8, 27 and 27.
  Three refinements of the controller, each opt-in on `DynamicResolutionConfig` and off by default (a game that sets none of
  them has E41's controller, decision for decision): `relaxedRise` opens the way up at 1.25 x the target instead of 110
  frames a second (on trial for 20 s; a rise that does not hold waits 60 s, doubling to 480; never on a loop the display
  paces, which the engine tells the controller from the present mode), `minTargetHeight` is a floor in lines of picture
  (`DynamicResolution::ForWindow` works the declared floor out for the window's height, and the engine again when it
  changes), and `emergencyBelowFps` lets that floor give way only where the game would run slower than that at it. A game's
  options screen can ask for the size through `RenderScaleControl` (published in the registry context like
  `WindowControl`): Automatic, or Fixed at a share of the size the controller started at, held by
  `DynamicResolution::Pinned`, or (E50) Capped, the game's own controller never above such a share
  (`DynamicResolution::Capped`: every floor and the fall kept, no lower tier, and a ceiling under 1.25 x the pixel floor made
  that floor where an emergency floor lies under it), so a pick made for frames still falls where the GPU needs it to.
  Two tiers and a memory per scene (E50), opt-in and off by default as well: `lowTierFps` gives the controller a lower tier
  that keeps that rate (30) at the largest size that holds it wherever the target cannot be held at a quality floor of
  `qualityTargetHeight` lines (never more than `qualityMaxShare` of the window), probing back up when the frames say the
  upper tier would hold there (seen, or predicted from the CPU's wait for the GPU), and `RenderScaleControl::NoteScene`
  names the game's scene, so that each keeps its own tier, size and holds for the session; a game that sets neither has
  the controller frame for frame as before.
- **Measuring a game where nobody can attach a profiler**, three more opt-ins of the manifest (never in `game.manifest`'s
  text, all off or as before by default). `perfOverlay` draws a panel over the picture (`PerfOverlay.hpp`, ImGui, so it
  is touchable on a phone): the frame rate, the median, 95th-percentile and worst frame, where the frame's time went
  (waiting for the GPU or display, the game's own work, recording the scene, shadows, resource sync, idle waits - the
  profiler's zones, read at the top of the next frame before they are zeroed) and a one-line verdict (`FramePerf.hpp`:
  GPU or display bound, CPU bound, mixed, stalls), a **Share** button (Android's share sheet with the end of the game's log
  appended, `Android::ShareText`; the clipboard elsewhere) and buttons that FIX the scene target's scale
  (`DynamicResolution::Reconfigure`) so a player can measure the part of the frame that follows the pixel count and the part
  that does not. `perfLogSeconds` writes the same numbers as a log line every so many seconds. `assetWatching` false skips the
  watcher's polls and the registry sweep (a shipped game's files do not change under it; a phone's texture keys are not
  files at all); `assetWatchOverlays` (false by default) is whether the sweep also watches the screen overlay's own files. The profiler gained a `QueueDrain` zone and a count: every wait for a queue
  or the device to go idle (a texture's first use is three, a mesh upload two, a resize one) is timed and counted wherever it
  happens. Three fixes beside them: an empty shadow pass no longer depends on the light matrix (a camera-following cascade of
  four 2048x2048 depth targets was cleared and stored on every scroll step in a game with no shadow casters); the dynamic-
  resolution hold is released against the speed at the size it went back to, and a step that bought 15% is kept; the
  renderer's pipeline cache is created first, so the bloom chain's and ImGui's pipelines use it.
- **Shadow settings.** A scene says how far the sun's shadows reach and how the four cascades share it (`ShadowDistance`,
  `ShadowSplitLambda`; 60 and 0.85 when unsaid). A manifest sizes all the maps (`shadowMapResolution`) or the point and spot
  lamps' apart (`lampShadowMapResolution`), `--shadow-maps <sun>[,<lamps>]` does it for one run, and a graphics menu resizes them
  while the game runs and caps the sun's reach (`ShadowQualityControl`; `settings.json` remembers the choice). How many point lamps and spot lamps may
  cast is a number too (`shadowCasterBudget`, `--shadow-casters`, `ShadowQualityControl::RequestCasterBudget`; two of each by default, 0 for none),
  and their maps are made for it.
- **GPU pass times and capture names**, two more opt-ins of the manifest (`gpuTimers`, `debugLabels`; never in `game.manifest`'s
  text, off by default) with a flag each (`--gpu-timers`, `--debug-labels`). `gpuTimers` stamps a timestamp between the passes
  of every frame, reads it two frames late, and shows where the GPU's own time went (shadows, scene, post-process, overlay, UI):
  a `[Gpu]` block in a `--frames` run, a fourth line in the perf readout marked as not the frame's time, and a `, gpu` segment in
  the perf log line (`GpuTimings.hpp`, `FramePerf.hpp`). `debugLabels` brackets every pass with a `VK_EXT_debug_utils` label so
  that RenderDoc, Nsight and AGI show "Shadow cascade 2", "Scene", "Bloom and composite" and "ImGui" instead of a flat list; it is
  off by default because asking an instance for the extension is the one thing here that reaches a shipped phone's instance
  creation (it is on whenever the validation layers are, which want it). A run with neither prints and draws what it always did.
- **The physics world, drawn** (`DebugDraw.hpp`; `--debug-draw colliders,joints,contacts,hitboxes|all`, and View > Debug Draw in the editor; off by
  default, and in no scene and no hash). Every collider ENTITY is outlined as the solver collides with it (the colour says level
  geometry, awake, asleep, kinematic or trigger), joints show their anchors, a hinge its axis, limits and current angle, a
  Distance joint its strain, and the last tick's contacts are arrows along their normals. It draws through opaque geometry by
  default, into a second list of the world-space shape buffer drawn with the depth test off (`WorldShapes` also gained sphere,
  capsule, oriented-box, arc, arrow and cross primitives). `test_debugdraw` holds the drawing to the solver. A `--frames` run with
  it on prints a `[DebugDraw]` block. Not shown, and measured rather than assumed: the ground plane of `PhysicsSettings` (no entity,
  no contact), and the sideways extent of a heightfield under a non-uniform scale (the solver's broad phase is narrower than its
  narrow phase there; `ARCHITECTURE.md` section 7n).

Not done: the editor (it needs GLFW), text entry from a soft keyboard, and
a gamepad or multi-touch run on real hardware - `adb shell input` injects
one pointer at a time. Penumbra's `tools/build_android.sh` is the working
build and packaging (NDK toolchain, javac, d8, aapt2, zipalign, apksigner -
no Gradle); `platform/android/` here still describes the older attempt at the
editor.

**macOS runs a game; iOS builds one and starts it.** Measured on 28 September
2026 on GitHub's macos-15 arm64 runners (Xcode 26.3, MoltenVK 1.4.2), through
Penumbra's `.github/workflows/apple.yml`: on macOS Penumbra builds, its 17
suites pass, and its `Penumbra.app` renders a level on the runner's "Apple
Paravirtual device" through GLFW and MoltenVK, with CoreAudio pulling from the
runner's virtual sound device. For iOS it builds for the simulator and for
devices; in the simulator the app launches, the engine initialises completely
and the game loads its level - and then stops at the first draw, because the
simulator's GPU (Metal family Apple 2) cannot draw with a non-zero base
instance, which `RenderSystem`'s instanced batches use (`gl_InstanceIndex`
into the instance buffer). No iOS device has run it. What it took, all of it
under `__APPLE__`, `SUPERSONIC_PLATFORM_IOS` or `if (APPLE)` / `if (IOS)`:

- **MoltenVK linked into the program** when a build names one
  (`SUPERSONIC_MOLTENVK_LIBRARY`: a `libMoltenVK.a` from the release's static
  xcframework, or a dylib), with the frameworks it needs - no loader, no ICD
  manifest, and no validation layers. iOS has no loader to link; a Mac app
  bundle is simplest this way too. Unset, the SDK and loader lookup is as it
  was.
- **GLFW on macOS**: `glfwInitVulkanLoader(vkGetInstanceProcAddr)`, so GLFW
  uses the Vulkan the program linked instead of looking for
  `libvulkan.1.dylib`; `GLFW_COCOA_CHDIR_RESOURCES` off, so `glfwInit` does not
  move the working directory into a bundle's `Resources` after
  `AnchorAssetRoot` chose it. Objective-C is enabled beside Objective-C++, or
  CMake compiles GLFW's `.m` files as Objective-C++, which fails.
- **Portability**: the enumeration extension and bit only where the instance
  offers them (MoltenVK without a loader answers for itself), and
  `VK_KHR_portability_subset` enabled on the device when it is advertised.
- **The iOS backend** (`src/platform/ios/`), the native-surface seam Android
  uses: `main()` hands the process to `UIApplicationMain`; a scene delegate
  owns a window whose view is backed by a `CAMetalLayer`, sized to the safe
  area's width (black beside the notch) and running to the bottom edge; the
  surface comes from `VK_EXT_metal_surface`. The game's `SupersonicMain` is
  entered from a run-loop timer, and each `Window::PollEvents` runs UIKit's run
  loop until it has nothing to deliver, drains a per-frame autorelease pool,
  and waits there while the app is in the background. Touches become contacts
  (eight stable ids, the first finger the mouse), a hardware keyboard's keys
  and GameController's pads are read, a loss of focus is latched for one frame
  (resign-active and enter-background usually arrive together), the surface is
  released in the background and rebuilt on return. `SafeArea::Get` answers
  what remains unsafe inside the view (the home-indicator band).
- **Array and cube image views** are only sampled (every attachment is a
  per-layer view), and on Apple say so with `VkImageViewUsageCreateInfo`:
  MoltenVK refuses an array view of an attachment image on a GPU that cannot
  render to layered attachments (the simulator's).
- **Metal argument buffers off where they are Tier 1** (the simulator, A11 and
  A12 devices): MoltenVK's encoder path killed the simulator's Metal service
  writing ImGui's sampler descriptor.
- **Audio**: CoreAudio's output unit (the default output on macOS, RemoteIO on
  iOS) pulled from `AudioMixer`, stopped with the app and with audio-session
  interruptions on iOS, and an ambient `AVAudioSession`.

Not done on Apple: a run on an iOS device (it needs a signing identity), the
base-instance draw on the simulator (a renderer change), signing and
notarising a Mac build, the editor on iOS.

---

## Getting started

### Requirements

| | |
|---|---|
| **Compiler** | C++20 — MSVC 2022, GCC 11+, or Clang 13+ (built and tested: MSVC, GCC 13.3, Clang 18.1.3 with libstdc++ — [AGENTS.md](AGENTS.md#requirements)) |
| **CMake** | 3.20 or newer |
| **GPU** | Any Vulkan 1.2 capable driver (a game can accept 1.1 or 1.0 with `GameManifest::minimumVulkanMinor`; below 1.1 the GPU must allow 7 storage buffers in a shader stage, or 4 for a game that declares every draw unlit, `GameManifest::compactSceneForOldGpus`) |
| **Vulkan SDK** | Strongly recommended — see below |

Every third-party dependency is vendored under `third_party/`. There is no
package manager step and nothing to fetch: GLFW, GLM, EnTT, ImGui, ImGuizmo,
stb, dr_mp3, dr_flac, tinygltf, VMA and the Vulkan headers are all in the tree.

> **On Linux, that is not quite the whole story.** GLFW needs X11 development
> headers to configure at all, and GLFW 3.4 defaults to building a Wayland
> backend and hard-fails with `Failed to find wayland-scanner` unless the full
> Wayland toolchain is present. ALSA's headers are what decide whether the
> engine gets real audio or compiles its documented no-op. What CI installs:
>
> ```bash
> sudo apt-get install -y libvulkan-dev libx11-dev libxrandr-dev >   libxinerama-dev libxcursor-dev libxi-dev libxkbcommon-dev >   pkg-config libasound2-dev
> cmake -S . -B build -DGLFW_BUILD_WAYLAND=OFF
> ```

> **On the SDK.** The engine builds and runs without it, falling back to the
> vendored headers and the loader that ships with your driver. But without
> `VK_LAYER_KHRONOS_validation`, invalid Vulkan usage does not produce an error
> message — it produces an access violation, or nothing at all until the code
> runs on someone else's hardware. The SDK also supplies `glslc`; without it
> CMake cannot rebuild the shaders and falls back to the committed SPIR-V, so
> GLSL edits are silently ignored. CMake warns when that happens. The SDK that
> the committed blobs are meant to reproduce under is the one in `assets/shaders/compiler.pin`
> (not yet confirmed by a run of the pinned compiler: `frag_compact.spv` has never been compared with it).

### Build

```bash
# Single-config generators (Ninja, Makefiles) — build type is chosen here
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

```powershell
# Visual Studio is multi-config: it ignores CMAKE_BUILD_TYPE, so pass --config
cmake -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
```

### Run

Asset paths resolve relative to the working directory, so **launch from the
project root**:

```bash
./build/SupersonicEngine                    # Linux / macOS
.\build\Release\SupersonicEngine.exe        # Windows
```

Visual Studio's debugger working directory is already set to the project root,
so <kbd>F5</kbd> works with no further setup.

Full command reference, including validation-layer setup, shader compilation and
the script hot-reload loop: **[AGENTS.md](AGENTS.md)**.

**With no window at all.** `SupersonicHeadless` (built beside the editor; `SUPERSONIC_BUILD_HEADLESS`) runs a scene in virtual time with no window, no GPU and no audio, and
links no Vulkan loader, GLFW or ALSA symbol, so it starts on a box that has none of them (`SupersonicEngine --headless` is the same run but needs the loader to start):

```bash
./build/SupersonicHeadless --scene assets/scenes/MainScene.scene --frames 180 --record session.replay
./build/SupersonicHeadless --scene assets/scenes/MainScene.scene --replay session.replay
# [Headless] scene=assets/scenes/MainScene.scene step=0.0166666675 frames=180 ticks=180 recorded=180 hash=146038be260a03e0 result=ok
```

It prints one result line, and exits 0 (it ran, and a replay reproduced), 1 (a replay diverged, stalled or ended short) or 2 (it never ran or died); the pinned replays of
MainScene, TimeStutter, RandomWalk and SignalDemo are reproduced by it exactly as by the app (`tools/check.sh headless` runs them, and the corpus's parented and interpolated worlds K9 to K12, through the real binary with both corrupted-checkpoint controls), and every recording of the corpus made by one is replayed by the other, both ways, with its last checkpoint corrupted required to fail at that tick (`tools/check.sh corpus`: every trace column of the two programs equal on every line, `vp` and `asp` included at equal `--window`, measured on one box). What it leaves out
(a layer must `find<>` the renderer's context pointers; the script ABI's animation calls read as absent) and the full contract are in
[AGENTS.md](AGENTS.md#running-with-no-window-device-or-audio-at-all---headless) and [ARCHITECTURE.md](ARCHITECTURE.md).


**Where a game writes.** What belongs to the player goes in `UserDataDirectory(<name>)` (`%APPDATA%`, `~/Library/Application Support`, `$XDG_DATA_HOME`), never beside the install. `--user-data <dir>` (or `SUPERSONIC_USER_DATA`) moves the root for one run, so a capture, a test or a replay can never touch a real save, and an unusable override is an empty folder and not a fallback to the real one; both `SupersonicEngine` and `SupersonicHeadless` accept it. A game reads and writes `settings.json` through `PlayerSettings` (`core/PlayerSettings.hpp`) from a layer's `OnAttach` and from `main`: `Load` merges and never fails a first run, `ApplyToManifest` runs before the window exists, `Apply` once the engine's controls are published, `Save` when the player leaves the options screen. The file layer is proven against a killed writer, a full disk, a read-only folder, a truncated or zero-filled file and a file replaced under a read, on Linux; the Windows and macOS legs are written and not run (the guarantees and their limits are in [ARCHITECTURE.md 8j](ARCHITECTURE.md#8j-where-a-game-writes-and-why-a-players-settings-are-not-state-s20)). `tests/settings_host.cpp` is the program the owner's checks use.

**Logging and assertions.** The engine's log (`core/Log.hpp`: `SUPERSONIC_LOG_INFO(category) << ...` and its siblings, `_ONCE`, `_EVERY_N`) writes whole lines to the console, to a file and to the editor's Console. `--log-level <spec>` (`warn`, `info,Vulkan=trace`) or `SUPERSONIC_LOG_LEVEL` hides the lines below a level (errors cannot be silenced), and `Log::SetFileSink(path, {keepPrevious, maxBytes})` keeps the last runs' logs and caps the file. `core/Assert.hpp` has `SUPERSONIC_ENSURE` (in every build, not fatal, one Error line per call site) and `SUPERSONIC_ASSERT` / `SUPERSONIC_VERIFY` (fatal where asserts are enabled: `SUPERSONIC_ENABLE_ASSERTS`, Debug by default); `--fail-on-ensure` makes a failed ENSURE fail a `--frames` or `--headless` run, and a suite using `TEST_MAIN` fails on one.

**Text in the player's language (HU4).** A label, a button or a text field's placeholder can name a key in place of its literal: the string comes from `assets/lang/<language>.json` (`{"language": "de", "strings": {"hud.lives": {"one": "{count} Leben", "other": "{count} Leben"}}}`), with `{name}` and `{1}` placeholders, the CLDR plural forms of the eleven languages the games ship, and a fallback to the language subtag, English and then the key. The language is `--language <tag|pseudo>`, else the player's saved one (`PlayerSettings`), else the system's; `pseudo` shows accented, lengthened English so that a clipped layout is seen before a translator is. A script sets a key with `ui->setTextKey` and its values with `ui->setTextArg` (ABI 14.17), and `SupersonicEngine --check-strings assets/lang` reports missing, unknown, mismatched and unused keys. A project with no tables draws what it drew. The contract is in [ARCHITECTURE.md](ARCHITECTURE.md) section 10.

**Arabic, Hebrew, Japanese and Chinese text (HU5).** Arabic letters are joined and right-to-left text reads right to left (a simplified bidirectional order of the engine's own, no HarfBuzz or FriBidi), Japanese and Chinese wrap between characters with kinsoku, a label can be limited to a number of lines, cut with an ellipsis, clipped or shrunk to fit, and the whole HUD can be mirrored for a right-to-left language (`"UIDirection": "language"` in `game.manifest`, or `--ui-direction rtl`). A label that needs none of this is drawn as it always was. The fonts must have the glyphs: add faces to the font table (`--fonts`).

**UI fonts.** The engine ships one ImGui font; a game that shows Arabic or Japanese names faces in a table (`{"Fonts": {"body": ["fonts/Latin.ttf", "fonts/Japanese.ttf"]}}`, file paths relative to the table's own folder, each later file filling in the code points the ones before it lack) and a label, button or text field names one in its `font`. The table is read from `--fonts <path>` (one run), else the manifest's `"Fonts"` key, else `assets/fonts/fonts.json` when that file exists; a packaged game carries it and its faces (`assets/fonts` is packaged, and a table or face outside `assets/` fails the package), and one whose face file is missing stops at startup naming the file. No table and no `font` is what it was. The contract is in [ARCHITECTURE.md](ARCHITECTURE.md) section 10.

### Building a game against the engine

A game lives in its own repository and builds the engine as a subproject — a
git submodule pinned to a commit, say, at `engine/`:

```cmake
cmake_minimum_required(VERSION 3.20)
project(MyGame LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_subdirectory(engine)              # the library; no editor, plugin, headless program, suites or games

add_executable(MyGame main.cpp MyGameLayer.cpp)
target_link_libraries(MyGame PRIVATE SupersonicCore)

enable_testing()                      # the engine enables it only for its own suites
add_subdirectory(tests)               # supersonic_add_test(test_mygame) in there
```

Built that way, the engine contributes these and nothing else:

| | |
|---|---|
| `SupersonicCore` | The engine. Its include roots, the GLM configuration every translation unit must share, C++20 and the platform definition all arrive through its PUBLIC interface |
| `Supersonic::TestHarness` | `tests/TestHarness.hpp` on the include path |
| `supersonic_add_test(name)` | One suite from `<name>.cpp` in the calling directory: the harness, `SupersonicCore`, `/W4` (`-Wall -Wextra` elsewhere) and `add_test`. The engine's own suites are built by the same function (`cmake/SupersonicTesting.cmake`) |
| `Shaders` | Recompiles the GLSL (the jobs of `cmake/ShaderJobs.cmake`) into the engine's `assets/shaders` - with the compiler `assets/shaders/compiler.pin` names; once `assets/shaders/shaders.lock` has rows (today it is a placeholder, and until then the guard is off and every compiler writes there as it always did) any other compiler writes into the build tree unless `SUPERSONIC_SHADERS_INTO_SOURCE` is ON (AGENTS.md, "Shaders"). Only the editor depends on it, so a game's build leaves the committed SPIR-V alone unless it builds this by name |
| `supersonic_add_surface_shader(target source.frag dir)` | Compiles a game's own surface shader into `dir/<name>.spv` and makes `target` depend on it (below; `cmake/SupersonicSurfaceShaders.cmake`) |
| `SUPERSONIC_ENGINE_DIR` | The engine checkout's root |
| `SUPERSONIC_ASSET_ROOT` | Where the game finds the engine's runtime files when run from anywhere else — below |
| `SUPERSONIC_BUILD_EDITOR`, `SUPERSONIC_BUILD_SCRIPT_PLUGIN`, `SUPERSONIC_BUILD_TESTS`, `SUPERSONIC_BUILD_HEADLESS` | ON only when the engine is the top-level project. The last builds `SupersonicHeadless`, the engine's run with no window, device or audio (`--headless`); a game that builds the engine as a subproject gets neither the option nor the target unless it asks, and calls `RunHeadless` (`core/HeadlessRun.hpp`) from its own `main` where it wants a headless run of its own world |

**A game runs from anywhere.** A game opens the engine's files — every shader
first — by paths relative to its working directory, which is why the editor is
launched from the project root. A game settles that directory before anything
is opened: its executable's own folder if it is packaged, else the working
directory if it holds `assets/shaders`, else `SUPERSONIC_ASSET_ROOT`, which
CMake sets to the engine checkout when the engine is a subproject and leaves
empty when it is built for itself. The rule and its reasons are in
[ARCHITECTURE.md](ARCHITECTURE.md#where-a-games-files-resolve-from); the one
thing it costs is that a relative `--screenshot`, `--record` or `--replay` path
then resolves from the engine's root, so pass those as absolute paths.

**A game's own surface shaders.** A material may name a fragment shader of the game's (`MaterialComponent::surfaceShaderPath`, scene key `SurfaceShader`, with twelve numbers in `SurfaceParams`)
that draws its surface instead of the engine's. Write it against `surface_interface.glsl` (`src/renderer/surface/`, which says what a shader is given), and build it with the CMake function:

```cmake
supersonic_add_surface_shader(MyGame shaders/lava.frag ${CMAKE_CURRENT_SOURCE_DIR}/assets/shaders)
```

It uses the compiler the engine found (with none, nothing is built and the configure warns) and the engine's pin guard: once the engine's shader lock has rows, a compiler that is not the pin writes into
`<build>/shader-scratch/surface/` instead of your folder (`-DSUPERSONIC_SHADERS_INTO_SOURCE=ON` writes your folder anyway). Put the `.spv` where "Package Standalone Game" copies from (`assets/shaders` or
`assets/materials`, or a folder an export preset names). A `.spv` rebuilt while the game runs is read at the next start. A game's `.spv` must be built again whenever the contract changes
([UPGRADING.md](UPGRADING.md) says when). The engine refuses a `.spv` that is cut off or has no fragment `main` and draws the material with the stock shader; it does not validate the module, so a
complete file with a broken instruction is left to the driver (lavapipe refuses it with an error; **other drivers are unverified**), and a shader that breaks the contract is undefined behaviour that only
the validation layers report. The clock macros (`SURFACE_TIME_WORLD`, `SURFACE_TIME_REAL`) do not compile until the engine's scene block has the member they read.

**A game's script plugin.** A packaged game (`game.manifest` with `"Game": true`)
loads `GameScripts` from beside its program only when the manifest also says
`"ScriptPlugin": true`; the editor's packager writes it when it ships the plugin,
and a game that declares its manifest in code sets `GameManifest::scriptPlugin`.

**Moving a game to a newer engine.** The engine may change what a game sees, and
[UPGRADING.md](UPGRADING.md) is the ledger of every such change: what differs, what
the game has to do, and which of its tests are expected to move. Read it from the
commit the game is pinned at to the one it is moving to.

---

## How a frame runs

The frame order in `SupersonicApp::Run` is deliberate, and two of the steps are
load-bearing in ways that are not obvious. (The tick inside it, twenty named steps, is
`SimulationDriver::Simulate`, which `Run` calls between the editor's two gates; the
steps, their order and the frame's other phases are tabulated in
[ARCHITECTURE.md](ARCHITECTURE.md) 8f, and `SupersonicHeadless` runs the same phases with no window.)

```mermaid
flowchart TD
    A["Poll events"] --> B["Apply pending viewport resize"]
    B --> C["ImGui::NewFrame — computes input capture"]
    C --> D["Camera input"]
    D --> E{"Playing?"}
    E -->|yes| F["Fixed-step physics, audio,<br/>scripts, particles, recorder"]
    F --> H["Resolve world transforms"]
    E -->|no| H
    H --> I["Editor BuildUI — mutates the registry"]
    I --> J["ImGui::Render"]
    J --> K["Resolve world transforms again"]
    K --> L["Mesh and texture uploads"]
    L --> M["Shadow pass → scene pass → UI pass"]
    M --> A
```

- **The viewport target may only be recreated at the top of the frame.**
  Recreating it frees its framebuffer, images and ImGui descriptor set. Doing
  that after `ImGui::Image` has recorded the texture ID into the frame's draw
  data leaves a draw call pointing at a released descriptor — and
  `vkDeviceWaitIdle` does not save you, because the offending command buffer has
  not been submitted yet.
- **World transforms are resolved twice.** Once before the editor, so the gizmo
  and picking act on current matrices; once after, so rendering reflects the edit
  the user just made rather than lagging a frame behind it.

---

## Repository layout

```
src/
  core/        ECS components, systems, serialization, asset loading, scripting
  renderer/    Vulkan device, swapchain, pipelines, shadows, culling, registries
  editor/      Panels, gizmos, editor camera, undo history
  platform/    Window and OS integration
assets/
  shaders/     GLSL sources and committed SPIR-V
  branding/    Logo and mark
  models/  textures/  audio/  scenes/
plugins/       Hot-reloadable C++ gameplay scripts
platform/      Android and Apple target scaffolding
tests/         Pure-logic regression suites
tools/         check.sh, CI's checks run locally; fixtures.py, md5 baselines of the fixture scenes keyed by GPU; speed.py, the four speed scenes counted exactly and timed per machine (bench/ holds the benchmarks, speed_bench, transform_bench and skin_bench among them); verify-replay.sh and .ps1, which prove a corrupted replay checkpoint is caught (and, with `--headless` / `-Headless`, through `SupersonicHeadless`); verify-sim-corpus.sh, the simulation corpus (HU17) held to the unmodified app's traces and, since `modes`, the windowed run to the headless one; verify-headless-link.sh, -two-process.sh and -exit-table.sh and verify-startup-paths.sh and verify-ui-fonts.sh, the gates of `tools/check.sh headless` and `frames`; verify-net-udp.sh, the gate of `tools/check.sh net` (two and three processes of `net_peer_host` over real UDP on `127.0.0.1`, the hash of every tick equal, and a negative control); verify-terrain-scenes.sh, the gate of `tools/check.sh terrain` (the two large heightmap scenes run headless to their recorded hashes); verify-mingw-syntax.sh, the gate of `tools/check.sh mingw` (a MinGW syntax-only pass over the Windows branches: not MSVC, no link, nothing run)
docs/          Screenshots, and the planning records under docs/planning/
cmake/         The suite rule and harness a game builds against, the Vulkan import library
.github/       CI: manual-dispatch only (Actions -> CI -> Run workflow)
```

**The games are not here.** The three ports that measured this engine were
built under `games/` until 19 September 2026. Each now lives in its own
repository with the engine as a submodule pinned to a commit, beside its suites
and its planning records:

| Game | Repository | The port |
|---|---|---|
| Wolf Brigade | [The-Wolf-Brigade](https://github.com/IvanCvetanovic/The-Wolf-Brigade) | `supersonic/`, beside the Godot original |
| HUSK | [Test-Game](https://github.com/IvanCvetanovic/Test-Game) | `supersonic/`, beside the Rust original |
| Magic Portals | [Magic-Portals-Remake](https://github.com/IvanCvetanovic/Magic-Portals-Remake) | the repository itself: `game/`, `tests/`, `docs/planning/` |

How they build against the engine: [Building a game against the
engine](#building-a-game-against-the-engine).

Roughly 39,500 lines of engine source across 101 translation units, or 57,000
lines counting headers — the desktop build, editor included, excluding
vendored dependencies, the Android and iOS backends, and the four translation
units that exist only to compile VMA, tinygltf, stb_vorbis and stb_image.

---

## Testing

```bash
ctest --test-dir build -C Release --output-on-failure
```

131 suites, each a plain executable with no test framework behind it —
pulling one in for pure-logic checks would cost more than it returns.

Two of them, `test_device` and `test_gpupass`, run the renderer's own code against a real Vulkan
device: they need one, and somewhere to open a (hidden) window. Without either they print
`SKIPPED: test_device needs a Vulkan device ...` and exit 77, which ctest lists as
**Skipped** - not as a pass. A GPU is enough; so is Mesa's lavapipe in software
(`xvfb-run -a ctest --test-dir build -R 'test_device|test_gpupass'`, with `mesa-vulkan-drivers` installed).
`ctest -L device` picks them out and `ctest -LE device` leaves them. `test_device` checks the
device-facing code (uploads, registries, the pipeline cache); `test_gpupass` is the one that looks at
pixels the engine's passes produced, against a CPU oracle and never a recorded picture
([ARCHITECTURE.md](ARCHITECTURE.md), "Testing the GPU passes"). Where a device is
expected, `SUPERSONIC_REQUIRE_DEVICE=1` turns a missing one into a failure instead of a
skip (`tools/check.sh device` and CI's lavapipe job set it). Only the machine's own
absence is ever a skip - no display, no Vulkan loader or driver, no GPU the engine
accepts. A device that is there and that the engine then fails to set up is a failure,
so a change that breaks device creation cannot hide as "Skipped".

A device suite answers to five environment variables, read in one place
(`tests/DeviceFixture.hpp`): `SUPERSONIC_REQUIRE_DEVICE`, `SUPERSONIC_REQUIRE_VALIDATION`
(a failure unless the validation layers loaded, because a Release tree builds without
them and its "zero validation errors" is then vacuous), `SUPERSONIC_TEST_VULKAN_1_0` (an
instance made for Vulkan 1.0), `SUPERSONIC_TEST_COMPACT_SCENE` (the compact scene set) and
`SUPERSONIC_TEST_DEBUG_LABELS` (the instance asks for `VK_EXT_debug_utils` as `--debug-labels`
does, which `tools/check.sh device` runs in the Release tree, where the layers are off),
each of the last three asserted to have taken effect. `tools/check.sh validation` runs the
device suites and a rendered scene in a tree with the layers on and shows them loaded,
and runs a control that must fail ([AGENTS.md](AGENTS.md)).

ctest also lists two tests that are not suites and not in the table below.
`test_shaderlock` is the shader build path's tool (`tools/ShaderTool.cmake`, with the job
table in `cmake/ShaderJobs.cmake` and the compiler pin and the lock beside the blobs in
`assets/shaders`) held to what it promises: a `cmake -P` script, `tests/shaderlock/run_shaderlock_test.cmake`,
that needs neither a GPU nor a glslc (a stand-in compiler built beside it plays the one its
compiler legs need), and that runs under CMake 3.20 and 4.x alike. The other,
`test_reporttext`, is the Android crash report's wording, which is Java. It compiles
`ReportText.java` and `tests/java/ReportTextTest.java` with a JDK's `javac`
(`--release 8`, `-Xlint:all,-options -Werror`: the Android packager compiles for Java 8,
measured on JDK 17 only) and runs
them with `java`; `tests/java/run_java_test.cmake` does it. CMake looks for the JDK when
it configures, in `JAVA_HOME` and then on `PATH`. **Without one (or with a `javac` or
`java` that does not answer `-version`, as the stubs macOS ships without a JDK are
reported to, not tried on a Mac here) the test is still
registered and ctest lists it as Skipped**, with `SKIPPED: test_reporttext needs a JDK`
in its output: the wording was not checked on that machine, which is not a pass (ctest's
percentage line still counts a skipped test among the passed; its "did not run" list is
where it shows). A JDK that is there and cannot compile or run the test is a failure.

There is also a scene that exists to be rendered rather than to be played:

```bash
./build/Debug/SupersonicEngine.exe --frames 40 --fixed-step   --scene assets/scenes/AllPasses.scene --screenshot shot.png
```

`AllPasses.scene` puts every pass the renderer has into one frame — opaque
geometry, a multi-surface model, the sky, four blended panes across two
materials, and particles — and the `[Counts]` block it prints is what a change
to the draw path is checked against (a `--frames` run also prints a `[Sim]` block after it, what the simulation
did in quantities — bodies by kind, broad-phase pairs, contact points, matrices composed — and a `Dropped draws` row in
`[Counts]` when the renderer refused any; after it, three `UI ...` rows when a run updated a HUD image (`UIImageStore::Update`: images copied, their bytes, and those the upload budget left waiting); like every row it is left out when it was zero all run). It was written because the sample scene
does not: it reaches the blended pass through a shared material asset and
never with two materials in it, so **no before-and-after in this project had
ever exercised the blended batcher**, and a refactor of it would have been
verified by a screenshot of geometry it never touched.

| Suite | Covers |
|---|---|
| `test_transform` | Matrix and projection conventions |
| `test_hierarchy` | Parenting, world-transform caching, play/stop snapshots. Also that Play then Stop restores the ids and the counter, and that Play numbers an id-less entity before it snapshots |
| `test_prefabtree` | Entity subtrees (card S5): the one codec that turns an entity's parent and joint links into array indices and back (a scene, a tree prefab and the editor's duplicate share it), the subtree primitives (collect each root's subtree in an order that is a function of the registry, destroy it children first, decompose a world matrix), tree prefabs (a root with a child and a grandchild saved and instantiated twice keeps every link inside each instance; a joint's partner is remapped, an outside one left on its world anchor; malformed trees are refused before anything is created), a parented root saved at its world placement, the version per file kind (a tree prefab 3, a flat one 2, the scene and material readers keep theirs), and that a flat prefab is the file it always was |
| `test_activation` | Switching an entity or a subtree off (card S5), and that it means ABSENT: `IsActive` is a pure function of the flag and the parent links (reparenting under an inactive parent switches an entity off, promoting a child out of a deleted one switches it on), `SetActive` never asserts, the `Active` key is written only when set and follows the layering contract and survives a snapshot, an undo and a prefab; the state hash moves only while something is off (a world pinned from the unmodified tree reads the same value); the interpolation rule that makes pooling safe (an inactive interpolated entity is still put back by `BeginTick`, so the hash does not depend on the frame; write-then-`SetActive(true)` snaps while the same write alone is restored); a world with an inactive body and a hinge is, bit for bit over 120 steps, the world without them, and its queries answer the same, a zone it was in reports Exit and a body hung from it falls; the UV-slot and palette gathers stop counting hidden and inactive entities; the primary camera, the ambient light and the listener skip inactive ones; a script, a flipbook, an emitter, a light, a 2D light and a nav collider are as if deleted; a switched-off UI subtree takes no row and no click; and an audio source on a switched-off entity falls silent (on a headless audio engine, so it runs on a machine with no sound card) |
| `test_frustum` | Plane extraction, AABB transforms, the zero-to-one near-plane convention |
| `test_cascades` | Split distribution, slice fitting, texel snapping, depth range |
| `test_skeletal` | glTF skin import, joint reordering, all three interpolation modes, palette packing (and which skins a full palette serves first, by membership of the view and never distance, against a transcribed copy of the old assignment for a scene that fits), and re-reading a re-exported rig; S18: the `<model>.events.json` sidecar (named after the full model path; a bad key dropped, the clip capped at 256 keys), `ClipEvents::Crossed` by hand and against a stepped clock (forwards, backwards and across laps, a cut advance listing the same keys as the whole), the animator's per-frame event list and its `finished` (a clip that plays once; the outgoing clip of a cross-fade fires nothing; a load empties both lists), the joint model matrix equal to what the pose composed, sockets (`SocketSystem`: the prop is `world(skinned) * joint * offset` against a reference built from the clip's own keys, children follow, `Restore` gives the next tick the matrices it would have had to the bit, what cannot be placed is left where the transform pass put it, order does not matter, a cycle hangs nothing, a reloaded rig is looked up again, and the app's own frame order is held in its text), the `BoneAttach` scene key, and a headless ImGui frame of the real Inspector over a socket, a flipbook's keys and running tweens (more picture with the section than without, the warnings for a joint the rig does not have and a key past the run, and no number changed by a frame nobody touched), and the rule of the joint combo (`SocketSystem::DescribeJoint`: a joint with no name and a later joint of a repeated name are listed and cannot be chosen, and no two share a label).; HK2: a switch's start phase and keep-phase, the joint query against what the socket pass gives a prop, an emitter on a socket, and the joint overrides (bit for bit without them, the turn of a joint and its child, Replace and weights, after a cross-fade, sockets and bounds, not in the hash or the scene, gone after Stop) |
| `test_simanimation` | Skeletal animation on the tick (HP5, `core/SimAnimator.hpp`): the deterministic sampler (`AnimationSystem::SamplePoseDet`), a normalised lerp for linear rotation keys and cross-fades against its closed form (the frame path's slerp differs there, so the oracle can tell them apart), the short way round, the other channels bit for bit the frame path's, and only the asked joints sampled; the `Simulated` scene key written only when set; a marked animator ticked (the clock a count of ticks, a clip change, a scrub, a pause, a cross-fade), agreeing with the frame path within a stated tolerance, loaded and run headless, and resumed mid-fade from a Runtime slot; a joint asked for on the tick (bit for bit the drawn palette, only the asked joints and their parents) and the picture drawn between the last two ticks; a simulated animator in the state hash by its state and its rig's content, a frame-clocked one not; a replay that reproduces and diverges for another speed or a changed rig file; a run that also runs the frame's animation system hashing as one that does not; the smoke scene's two benders, one on the tick and one not |
| `test_raycast` | Viewport picking, slab intersection, depth ordering, a collider's centre offset and capsules in the pick volume, collider-only entities with `PickOptions` (the oriented box, the exact sphere and capsule, nearest wins, a switched-off one skipped), and the ray against a sphere and a capsule held to a march along the ray |
| `test_queries` | The query layer (S3): the pure ray tests of `core/RayGeometry` against a box turned 45 degrees, a capsule's shoulder, a prism's hypotenuse and a scaled hull, with the convention they share (a ray from inside is distance 0, normal opposite it, flagged; a hit at exactly the range counts; non-finite input is a miss); `Raycast`, `RaycastAll`, `OverlapSphere`, `OverlapShape`, `OverlapShapeHits`, `OverlapPoint` and `IsGrounded` through a registry on hand-numbered scenes (a diamond, a capsule off its shoulder, a triangular and a chamfered prism, an L cut into two pieces answering once, an origin inside each kind with `hitFromInside` off, a tie going to the collider gathered first, a hit exactly at range, `ForMover`'s two-sided mask, a hull and a terrain on one entity gathered once as terrain, a collider at NaN or infinity, terrain included, invisible, a squat capsule a sphere to every query, an uneven lateral scale taking the larger radius, a point in either piece of an L, a flattened hull not there, each way out of each kind of collider, `approximateShapes` returning every old answer, the old signatures keeping their defaults, `entt::null` as the ignore); an ORACLE written from the definition of each shape and sharing no code with the engine (a ray is the first root of a convex function found by ternary search and bisection, an overlap a GJK distance, a point the shape's own distance function) run over 140 seeded random scenes of boxes, capsules, spheres and prisms, rotated, scaled and parented, with rays that begin inside, graze and miss, every comparison a sandwich between the shapes grown and shrunk by 2 mm; the solver differential (a sphere, a capsule and a box probe against every collider kind, a scaled and turned terrain included, on a pose grid, `OverlapShape` against a real `PhysicsSystem::Update` contact list, with the old sphere query shown to disagree); a query's answer the same bits on a cold memo, a warm one and one a legacy query filled, and a moved, resized or recycled collider seen on the next query; every query leaving the registry, the hash and every transform bit for bit; and 600 ticks of queries in two fresh worlds giving the same bits (printing the numbers the laptops compare); and the cases of its review pass: a terrain under an uneven scale answering as the old bodies did (rays to the bit, points, spheres and `IsGrounded`), a round shape past what a float can square a miss and never a NaN hit, a capsule hit from within a rounding error of its surface (two exact cases found by a long-double oracle, and 20000 surface origins), a ray at 100, 1000 and 4000 units hitting a small sphere it clearly meets, `OverlapSphere` of +infinity, a mover on layer 0, flat and tiny and axis-aligned box probes against a prism hull, a collider with a negative size, the far end of a 2 mm capsule, and the documented behaviours that nothing held (`RaycastAll` and the old shapes, `IsGrounded`'s trigger flag and its closed ground plane, the ray bound's slack) |
| `test_shapecast` | Shape casts (X1): `ShapeCast` and `ShapeCastAll` by hand numbers (a sphere, a capsule and a box onto a sphere, a box, a capsule and a hull: fraction, normal, the point on the target; a hit exactly at the end of the motion; touching, grazing and separating on a flat and a tilted floor; a thin wall in a fan of directions and a diagonal pass at a hull's edge; initial overlap reported at fraction 0 or skipped, the resting band, and every kind of target buried in; `ShapeCastAll`'s order, one hit per entity, `maxHits`, the filters and the accept hook; the 2D platformer scenario; a world 500 m out; forty terrains of distinct descriptors; bad input and two creation orders; a cast leaving the registry and the hash bit for bit), the SETTLED-BODY case (a box, a capsule and a sphere settled for 300 ticks on a box, a rotated box, a hull and terrain: the deepest resting depth, 5.68 mm, printed and held to be at most half of `kShapeCastRestDepth`), the pure sweeps' safety nets through `SweepOracle` (an oracle that overestimates found again by the refinement, an iteration cap and a step function that never lands in the band, the grazing rule, that a result carries the oracle's pose at the fraction it reports, and an oracle that breaks its contract), a capsule's gap held to a double-precision GJK distance at the pose it reports, the contact point on the target's surface at a coarse tolerance, and the CORPUS: 864 seeded poses of a sphere, a capsule and a box against a box, a rotated box, a capsule, a sphere, a prism, a chamfered prism, a two-piece L and the cube hull, including starts a few centimetres from the target, grazes, slides along a face and a touch at the very end, each held against TWO references that share nothing with the sweep (the solver's own narrowphase sub-stepped at 2048 samples through `OverlapShape`, and a double-precision GJK oracle whose first contact is the first root of a convex function), every comparison a sandwich between the shapes within a few tolerances and shrunk by 0.3 mm, with the hit pose's depth, the head-on hits' tightness and the contact point's distance from the target checked, and the maximum iteration count and a hash of every hit's bits printed for the laptops to compare; terrain in the solver's model against an independent oracle over random grids (sphere, capsule and box, the solver's own contact functions sub-stepped beside it), a box's vertex meeting an edge or starting inside it, the tolerance divided by a grid's scale, and a capsule and a box over a terrain that is moved, turned and doubled; `Manifold::axisOverlap` against the true distance of 3000 random box pairs; and the reason the cast does not ask `CollideCapsuleObb` for a capsule's gap; and, from the review pass, 600 casts at a MIRRORED hull (a sphere, a capsule and a box against five placements: the cast hits where the unmirrored hull does), a body resting 5.7 mm in the ground meeting a crease, a seam or a ramp (the edge the face-over-edge rule drops resumes where the foot reaches the face; 240 landings and 80 slides over flat ground's seams; a 5 degree ramp met where the foot reaches it, cut 2 mm short still touching at its end), a box's corner landing on a face keeping the face's normal, `ShapeSweep::UnitNormal` branch by branch and a normal that is unit for a collapsed placement, the resting band held at both ends (stacks of one to five boxes, 11.5 mm, 12.5 mm and 3 cm deep), and a shape SUNK in the ground (a box at rest in it, cast down, hit at fraction 0 where the solver feels it) |
| `test_meshgen` | Primitive generation, winding, tangents, OBJ parsing |
| `test_gltf` | glTF import against real assets in the tree, including a `.glb` with embedded textures, and crafted files (an image view that wraps past its buffer, a zero normal, a very deep node chain). X4's review pass: an embedded image is written whole or not at all (a 6 MB image, one loader and a watcher of the final name, then four loaders at once: the name is never seen with fewer bytes than the image has, and no loader is handed a short file) |
| `test_serialize` | JSON reader, scene and prefab round-trips, including the scene's encoding and quantisation as words written only when chosen, a rigid body's `IntegrateAfterSolve` written only when true, the clear each encoding gets, a 2D light under its own key with each missing field at its default, and a text label's alignment written as a word only when it is not Center. Also the scene format version (3) against the prefab and material versions (2), and that a registry with no ids writes the text it wrote before ids existed. Also that `Groups` is written sorted and unique directly after the tag and only when an entity has any (removing the one line gives the plain scene back). Also the solver keys of the Physics object: none written at the defaults (the Physics line is the line it always was), each field alone under its own key, every field bit for bit through the file, the snapshot and the text of a load, gravity still at six digits beside them, and a hand-edited block loaded clamped or defaulted with one warning; the collision layers' names (S1: written only when one is not empty, escaped, read with the failures a hand-edited file has). And an audio source's new fields (`SpatialBlend`, `Rolloff` as a word, `RolloffFactor`, `Group`, `Priority`) and a listener's `Space`, written only when not the default, through a scene and a prefab, an old scene that has none of them, a hand-edited block read clamped or defaulted, and the runtime audio state that is never written. S14 adds a button's skin, a toggle and a slider (saved by what is authored and only when set, `BlocksGame` only when it is not the default).. S19: `"PersistOnLoad": true` is written only when the tag is set (a scene with none is the bytes it was), read back by a scene, a snapshot, a prefab instance and the editor's duplicate, and follows the codec's layering contract (an absent key leaves the entity as it is, a value that is not a boolean is no answer, `false` takes the tag off). Step 4: a snapshot carries a `Globals` block only while the store holds an entry and a scene text and a file never do (a registry with none writes the bytes it did, the same store set in another order is the same text), every number comes back to the bit (-0 and the extremes included) and every string byte for byte (quotes, a NUL, UTF-8), a snapshot with no block empties the store and `restoreGlobals = false` leaves it, a file load neither reads nor empties it, and a hand-edited block loads what it can with one warning |
| `test_undo` | Undo/redo stacks, redo invalidation, snapshot round-trip stability. Also that an entity with no id in a registry that is in use records no phantom step across undo, redo, Play and Stop, and that undo restores a deleted entity with its id. Also that a group change is an undo step, and that undo, redo and Play then Stop keep an entity's groups. Also that an edit of a solver setting is one undo step (a mid-drag zero is recorded as the 1 it is used as), is given back by undo and redo to the bit, and is discarded by Play and Stop; a layer-name edit is one undo step (S1). And that an Audio Listener's space and an Audio Source's blend, rolloff, factor, group and priority survive an undo. S14 adds the `blocksGame` flags, a toggle and a slider surviving undo, redo and Play then Stop. S18 adds a flipbook's event keys and a socket (`BoneAttach`, its target by stable id included) surviving undo, redo, four edits that are each a step and a Play then Stop, and a tween being discarded by each (it is runtime only).. S19: keeping an entity across scene switches is an undo step that survives undo, redo and Play/Stop, and Stop takes back a tag the play world wrote. Step 4: the globals are in the snapshot, so Stop puts back the values Play found and takes away what Play made (a Play that began with none ends with none), and a change to them is an undo step that undo and redo give back. S25: a heightfield collider's `Source` survives an undo, a redo and a Play and Stop, and an edit of it is a step |
| `test_materials` | Material asset round-trip, shared edits, Make Unique, link persistence, reloading in place, not reading our own save back, the count of material descriptor sets a dropped texture gives back, and the fourth map: each slot's own neutral (black for the overlay), the 2D sprite record, the switches and light mask sharing the flags word with the shader's copy, the premultiplied blend's factors, and the overlay, the 2D block and the third blend word surviving a save. And the 2D light buffer the shader declares: its record, its header, its cap and the mask's width. And the fifth map, the gloss: its white neutral, its binding, the stand-up's base line and the highlight's strength and power in the record, and all of them surviving a save while a sprite that uses none saves as before. And what a texture's `.meta` makes of its upload: nearest, clamp, one level and the alpha border each on its own, and a nearest filter nearest between levels too |
| `test_input` | Action mapping, press/release edges, stick deadzone, gamepad fallback, and a `--hidden` run reading no live pointer or pad. Also the mouse's movement on the tick (`TickMouseDelta`): every pixel since the last tick, handed to one tick and zero to the rest of a frame's ticks, dropped when nothing ticks, and what a recording stores. S9: `CursorMode::Confined` (the visible, fenced pointer) is requested, vetoed by the host and by the window's focus with the request kept, rebased to zero delta on entering and leaving it, and keeps raw window coordinates and the mouse's contact (not made while the host holds the pointer, still made while only the window is unfocused); and `Input::CursorShapeIsEngineOwned()` is true exactly while the effective mode is not Normal. S12: four pad slots (`RawInputState::pads`) and bindings that name one (`BindActionPadButton(..., pad)`), a slotless binding hearing every pad, a disconnected slot driving nothing, the tie between pads going to the lower slot, a trigger read as 0..1 with +0.0 at rest and as an action past a threshold, a d-pad as an axis, additive `BindAxisKeys` (arrows and WASD on one axis), the stick's dead zone, saturation and curve (`StickProcessing`, axial or radial), `GetVector` held to length 1, `PadMask` and `IsGamepadConnected` answered from the recorded tick during a replay, and the default stick processing held bit for bit, the sign of a zero included, against a copy of the old arithmetic over 2,011 stick values at both scales, and fifteen more that no stick makes (NaN, infinity, an overshoot past full deflection, the smallest numbers and the largest). S14 adds the six navigation actions (`UIUp` to `UICancel`): their default bindings and a rebinding kept, and the capture that holds back the keys and pad buttons of other actions while the ring shows (and not the stick or the mouse). |
| `test_pads` | S12: the slot rule (`PadSlots`): a pad keeps its slot while present, a slot frees when its pad goes and the next newcomer takes the lowest free one, a returning pad takes its own slot back if it is free, a fifth device is ignored and looked at again, the listing order never reshuffles anyone, the memory is bounded, the same sequence of lists gives the same slots, and (review pass) a pad is told by its device id AND its model, so two pads of one model keep their own slots through unplugging, replugging and a changed id (`PadIdentities`); and a hidden run lists no pad at any door of `Gamepads`; and (stage E) rumble: `PadRumble` on an injected clock (a request lasts exactly its seconds, only changed slots are reported, a replacement restarts, bad requests are dropped, a lost window focus stops every commanded slot and the remainder resumes, a stop for a slot never commanded sends nothing and one for a commanded slot sends exactly one zero, a slot that cannot shake loses its request, a command a device refused is asked again on the next pump up to five times and then let go, never asked again while it stays the same, and asked afresh for a new one), `Input::Rumble`, `Vibrate` and `PumpRumble` (dropped while a tick is replayed and in a hidden run, an empty slot and a pad with no motor), and a script that rumbles through the 14.10 input block hashing the same live and replayed on a machine with no pad; `Input::PadAxisValue` (what a binding reads from one pad's axis, for the panel's monitor). The platform scan and every real motor need a controller and are run by hand (`docs/planning/2026-12-09-s12-local-handoff.md`). |
| `test_inputmap` | S12: the `.inputmap` asset (`InputMap`, `core/InputMap.hpp`): the key, button and axis name tables are bijections, a valid file reads, dozens of malformed ones (every missing, extra and mistyped member of every source kind) are each refused naming the element's path and leave the destination untouched, a newer version is refused with the standard message, Serialize is a fixed point and keeps every float, `assets/input/default.inputmap` is exactly what `LoadDefaultBindings` binds, `Input::ApplyMap` swaps the tables without a phantom edge and is refused during a replay, sources a Bind call would refuse are skipped, Save and Load round-trip through a temporary folder, the manifest's `InputMap` key (startup rule: a map that cannot be read leaves the defaults); and rebinding: a listen ignores what was held when it armed, takes the first new key, button or stick past half deflection once, is cancelled by Escape and answers nothing during a replayed tick, `Conflicts` names every other user of an input (slot-aware), `DiffAgainst` and `Overlay` are inverses over the base's names, and the player's controls file is read only by a game whose manifest names a map, ignored whole when corrupt, and removed when nothing differs; and the editor's Input Map panel (`InputMapPanel`): a source as a person reads it, what a heard control becomes in an axis, the working copy that Save and Apply act on, the watched file that a clean copy follows and an edited one does not, the pad monitor's sticks, rings and buttons read from the snapshot, and one headless ImGui frame (a connected pad draws more); and (review pass) a file is read strictly (a repeated key, a control character in a name and a text over 8 MiB are each refused, a float that does not fit a float is refused, the writer's decimal point holds under a locale with a comma, and that leg says NOT CHECKED, the suite ends Skipped, where none is installed), a game's own `Bind*` calls are idempotent and are not saved as the player's (`CodeBoundMap`, `ResetControlOverrides`, a stick the code set against an authored one said out loud), `Conflicts` through `ConflictIndex` at the format's limits, and the panel's guards (a listen that cannot hear a click on the panel, Open keeping unsaved edits and Revert, every edit of a list ending a listen and marking the copy changed). |
| `test_jobs` | Dispatch coverage, the Wait fence, throwing jobs, pool restart. X4 adds `Submit` and its `JobHandle`: inline when no pool runs and on a worker when one does, a handle's `Wait` that is one job's and not the pool's (it returns while another job still holds a worker) and may be called from inside a job on a pool smaller than the jobs, and that runs only the jobs it owns while it waits (a decode queued ahead of its own work is not run on the waiter, and a job that waits for its own dispatch does not run the next job inside its wait), an exception kept on the handle with the fence still opening, a value returned by `SubmitValue`, four threads submitting at once, and a handle that outlives `Shutdown`, and (step 3) `Dispatch` handing back its own completion: waited on from inside a job on pools of one and three workers, and returning while an unrelated job still holds a worker, which the pool-wide `Wait` cannot do |
| `test_physics` | Integration, broadphase, narrowphase, mass-weighted response, triggers, raycast and overlap queries. Also the solver's settings (`PhysicsSettings::solver`): the thirteen defaults pinned to the constants they replaced, that a default context and none step a mixed world in every bit, that each setting is READ (iterations settle a six-box stack further, slop sets the depth a body rests at, the three sleep numbers and the wake distance, rest velocity and bounce burial, the material of a bare collider and not of one with a material or a body), that `Sanitised()` and `Substeps()` hold their ranges and the old expression to the bit, and that unsafe values set from code step as the sanitised ones do. S1: a static trigger reports a kinematic body and a kinematic trigger a wall (and the pairs that stay unreported), the new pairs leave the solve bit for bit as it was, a contact's point, impulse and approach speed, the list of pairs about to touch and the sweeps that the tracker's approach memory is held to (twelve landing phases, tick rates from 60 to 480 Hz, a ball shot down at 70 m/s), layer names, and per-pair collision exceptions, which wake the sleepers of the pair they change (`tests/physics_s1_cases.hpp`). S2: a body's gravity scale, its two speed limits (after gravity and the locks, on the post-solve velocity for a body that integrates after the solve) and the rest thresholds a stronger pull needs (a scale of 3 comes to rest and sleeps), the impulse API with the inertia held against what the SOLVER does with a spin (a kinematic sphere driven into each kind of body at an offset), `MoveKinematic` to the bit and across substeps (a rider is carried by the tick, not the step), the planar preset, and the partners the solver will not pair (`tests/physics_s2_cases.hpp`) |
| `test_character` | The kinematic character controller (S2, `core/CharacterController.hpp`): standing, walls and the skin's gap, a ceiling, a 45 degree tile walkable at the default limit of 46 and a 60 degree one a wall, an idle walker bit-stable on a slope for 1000 ticks (and the control that creeps), floor snap down a slope and no snap after a jump, steps climbed within `stepHeight` and refused above it or under a low ceiling, a walker at 200 m/s against a 5 cm wall, a plane-locked walker whose z stays +0, depenetration bounded per tick, a crate pushed only when `pushImpulse` asks; a rider on a constant, a ping-pong and a spinning platform at 60 and 20 Hz held in the platform's frame to 1e-3, a platform moved after the character (one tick late, no more) and a parented floor (not carried, said once); the partners the solver is told to ignore, and the bodies a joint holds apart, walked through while the queries still see them; the refusals; an INDEPENDENT double-precision reference (an analytic sphere-against-box sweep and a collide-and-slide written from the rules) over 264 seeded scenes, and properties over 259 more for capsules and boxes; and the hash of the controller's state, folded only for an entity that has the component, with two runs of `assets/scenes/PlatformerDemo.scene` equal to the bit. The review pass of S2 added what it found: a tie between two surfaces broken by stable id and not by slot (one world in two creation orders hashes alike), a carry cast without its floor (a lift rising at 6 m/s or falling carries its rider exactly, at 20 Hz too), the walking speed up and down a slope for a game that carries the returned velocity, `TrySetHeight` under a scale and a tilt, a solid child that is not an obstacle, an overflowing or non-numeric motion refused, a locked axis that is not stepped along, a box that crosses the seams of a floor of tiles, and the order of two scripts |
| `test_heightfield` | Terrain collision: the grid against the mesh vertex for vertex, seams, ridge crests, grooves, buried recovery, and the cell march a ray does. S25 step 1: the procedural height is `DetMath`'s sine and cosine and no longer the C library's: 25 coordinates (the ordinary ones and the ones where glibc and the transcription part) and six whole grids, 64 x 64 to 257 x 33 and 200 x 200, are pinned bit for bit from `tools/terrain_ref.py` (a golden block checked by `tools/check.sh docs`), and `Heightfield::Build` refuses a height that is not finite |
| `test_meshcollider` | The triangle-mesh static collider (HP11): welding and its refusals, which edges are ridges, seams and valleys, and a bounding-volume tree held to a brute-force walk over random triangle soups (boxes and rays) and built twice byte for byte; sphere, capsule, box and hull contacts against brute-force and sampled oracles, seams a sliding body does not catch on, stairs, one-sided meshes; the cache, the scene file, the hash and a Runtime checkpoint; the solver (rest, roll, a body in a corner against a room of boxes, two runs the same bytes); rays, overlaps, shape casts, the character and a piercing shot against oracles in double precision; the step's counters, the debug view, the editor's view of it, and the smoke scene `tests/smoke/meshcollider.scene`. Every oracle has a control that must disagree |
| `test_heightmap` | The heightmap decoder (S25, `core/HeightmapImage.hpp`): the two committed fixtures (a 16-bit and an 8-bit grayscale PNG, and the same ramp as raw little-endian 16-bit) decoded to the numbers of their formula, and the grid they build facing the way the grid does; a 16-bit PNG keeping every bit and an 8-bit one keeping its own white (255, and never stretched to 65535); a gray picture with an alpha channel read as gray and colour (RGB, RGBA, palette) refused with a sentence that says so; a raw file read little-endian from row 0 and refused with both numbers when its length is not 2 x width x depth; a file that is not a PNG, a truncated one, one whose header claims more than the caps (checked from the header, before anything is allocated) and one over the byte limit refused and leaving nothing behind; `Load` choosing the reader by the extension; the sample-to-height conversion pinned bit for bit against `tools/terrain_ref.py` (147 rows, white is exactly the height scale), the content hash against its transcription, and what each of its inputs changes. Step 3 adds the cache and the collider: a file read once and shared by every scale (a held grid needs no picture), a file that cannot be read said once and cached, `Invalidate` reading it again and seeing one that appears, `Trim` keeping the pictures a throng needs and bounding the grids by count and bytes, a ball resting on what the file describes and falling through a file that is not there, a ray, the scene and the prefab carrying `Source` (an empty one writing the old line), the state hash covering the file and not the cache, and a recording made over one file diverging at tick 0 over another, over none or over one of the wrong size. Step 4 adds the mesh: the bake as the collider vertex for vertex (the grid's own vertices, a central-difference normal one-sided at the edges, a texture coordinate over the whole map), the cap refused with its sentence and nothing left behind, the change key and what it ignores, and the sync on a fake mesh registry (one upload, a replace on a change of scale or of the file, nothing for a settled frame, a file that is not there drawing nothing until it is, a grid over `HeightmapMeshSettings::maxVertices` said once and drawn when it is raised, the entities that leave handed back to the resolve loop, the last one included, a missing collider said once, a non-uniform scale said once). Step 5 adds what the editor decides: the side of the square a raw file holds from its length (and none for a rectangle, an odd length or a square past the caps), what dropping a file on the collider does (a PNG taken as it is, a raw square sizing Width and Depth, an unknown extension refused and the collider untouched), what the inspector reads of a source through the shared cache, and a headless frame of the real inspector over the Source row (each state drawing what it needs, and a frame nobody touched changing no number). The mutation pass (`docs/planning/2026-12-21-s25-mutants/`) adds what its mutants and its statement sweep found nothing to catch: two terrains with two meshes and an edit replacing only its own, a terrain that drew and is then refused drawing nothing, a missing collider said again when it goes missing again, what the cache's digest says of a file named and of one that decoded, exactly the cap of pictures kept, the empty-file sentence, a scale 5 percent off one called not uniform, a failed decode emptying the picture it was handed, the baked tangents, and a depth alone changing a terrain's key. The review pass adds what the cache does with a drag and a working set: a NaN Height Scale or Thickness said once with the file's name and again only after a fix and a break, the readers that keep nothing (`Read`, the sync and the summary: two hundred frames of drag leave the cache as they found it), the grids the last step asked for kept whatever the count and the bytes (forty grids and eight 2049 x 2049 ones made once), a raw file of the wrong length refused with no byte read, and a PNG's pixel data held to what its header describes (fourteen sizes, depths and interlace methods with the bound on both sides, a 60 MB bomb in one and in seven chunks, a header claiming 8192 x 8192, the chunk walk, a `CgBI` file refused by that name) |
| `test_joints` | Constraint arithmetic: momentum conservation, the rod/rope difference, off-centre anchors, the hinge axis, limits, motors, welds, and every degenerate case |
| `test_convexhull` | Hull building and collision: Euler's formula, convexity, a cube's six faces, the vertex cap, agreement with the box path, and dropping only the hulls built from an edited file |
| `test_decomposition` | Concave collision: watertightness, the L's volume against its hull's, that the pieces cover the mesh and invent nothing, and that the notch stays empty |
| `test_environmentmap` | IBL on the CPU: the cube face mapping, a constant sky irradiating to itself, both prefilter endpoints, and the Radiance decoder (from a file and from memory); (S21 A2) the convolutions with their rows on three workers give the serial loop's bytes (a changed texel is seen), a set cancel flag stops them, and one set while the rows run stops them at the next row and not only before the first (serial and on workers, the rows counted), the bake without a device (`EnvironmentBake`) is the read, the intensity, the projection and both convolutions, and the disk cache (`EnvironmentCache`) gives a bake back byte for byte, misses on a flipped, short, long, other-version or other-key file and another intensity, keeps at most sixteen files, oldest dropped, sweeps a day-old temp that a killed process left for any of them (and no other file's), and a folder that cannot be written costs a warning |
| `test_assetdatabase` | Asset identity: minting, sidecars, rename-by-content adoption, which route a reference resolved by, and re-pointing a scene that is already open. And the import settings beside the identity: the filter, wrap, mip chain and alpha border, read, carried through a re-import, never written when default, and the default when a later build's value turns up. S14 adds the pictures of a button's skin, a toggle and a slider repointed through a rename. S15 adds the writer of those settings: the Guid and Hash kept, sixteen combinations round-tripped, no key written for a default, nothing rewritten (not even the file time) when nothing changed, the file replaced and no temporary left, every refusal (no `.meta`, none readable, no Guid, a non-texture, a missing file), and the Texture Import panel's model (what it opens, applies, reverts and refuses, with a reload hook) and one headless ImGui frame of it X4 adds the database under threads: a `ScopedLoadContext` that keeps the counts of its thread and leaves the shared ones alone (nested, quiet, and two loads at once each counting their own), the copying `PathForGuid`, and readers that resolve while the database is scanned and imported again and never see half of it |
| `test_audio` | WAV decoding including the shipped clip, MP3 decoded from three synthetic streams (dr_mp3, and on Windows compared with Media Foundation on the same bytes), decoded as far as it goes when cut short or damaged and refused when it is not MP3 at all or too large, Ogg Vorbis refusing what it cannot read, and reloading a clip without freeing what is playing it. And, from step 5, FLAC (mono, stereo, 24-bit and an ID3v2 tag in front, each against the samples it was made from; more than two channels, a truncated file, a damaged one, one claiming a length it does not have and one past the size cap), 24-bit WAV read at the right level through the real mixer, and the loop points a file carries (a WAV's `smpl` chunk wherever it sits, an Ogg's `LOOPSTART` and `LOOPLENGTH` tags parsed strictly, and the claims that do not fit the clip refused rather than clamped). And, from the closing pass of S11, each way an ID3 tag in front of a FLAC can be wrong (a footer, a size that is not a size, a tag longer than the file, a file that is nothing else), the decoder's guards for a size past `INT_MAX` and a null buffer, the first of two `smpl` chunks and tag numbers that wrap round 64 bits or hold a colon. `test_audio --mp3-dir <folder>` decodes every `.mp3` in a folder of your own and reports; `test_audio --play <file> <seconds> [pan] [loop]` plays one file on the real output device (the Windows A/B of S10, for a loopback capture; it counts nothing). And streaming (card HK19): a file's length read from its headers agreeing with the whole decode (or declining) for every fixture and damaged copy, the Ogg, MP3 and FLAC readers and the ring of a stream, a streamed voice the whole clip sample for sample (any block size, through seeks and loop changes, with the worker thread too), a late decoder heard as silence that is counted, and the audio side taking no lock the decoder holds |
| `test_audiospatial` | The audio engine's voice core, listener and spatial model (card S10), on a HEADLESS engine (a mixer with no device and no thread, `AudioEngineOptions::headless`, pumped by hand with `PumpHeadless`): a real voice for a generated clip, the samples it renders against a double-precision reference, a one-shot that is over once its frames are rendered and freed by `ReapFinishedVoices`, and the auto-pump that `AudioSystem::Update` runs by the frame's delta, carrying the fraction of a frame so sixty updates of 1/60 s render exactly 48000 frames. And the voice cap at the engine and at the component: `Play`'s status saying why it refused (a missing file, no device, the cap), the legacy looping `Play` at priority 192, Magic Portals' shape (one music loop and seventy effects on 64 slots: seven effects taken from, the music never), the one log sentence, a non-looping `AudioSource` that plays once (and again after Playing off and on, another file, or loop), a looping source the 256 ceiling refused retrying without being marked failed to load, and a stolen one-shot source that is over and does not steal back. And the spatial model, as the volume and pan a source is heard with: the listener is the primary `AudioListenerComponent` (not the first camera), a scene without one hears from the PRIMARY camera and pins the numbers the old formula gave for a grid of positions, a parented source is heard from its world position, a listener of scale 3 or 0 pans like scale 1 and makes no NaN, `spatialBlend` 0, 0.5 and 1, every `rolloff` model continuous and exactly silent at `maxDistance` with its closed form at the reference distance, the midpoint and where the last tenth begins, and a planar listener that ignores depth; and the duck rule, the limiter and the end-of-run line of what was cut through a headless engine (card HK17) |
| `test_audiotransport` | The transport of a voice (card S11), on a mixer with no device, rendered through its own `Mix` in blocks of one frame, of 4096 and of odd sizes (the same bits whichever): pause and resume through the 128-frame ramp and then a FROZEN voice (cursor, start delay, fade and loop stand still, nothing wraps, no event), no step larger than the ramp allows at either edge, a pause repeated every frame that still lands; seek (clamped, a NaN ignored, a one-shot sought to its end finished at once, a loop wrapping at its start); a live loop flag and loop points (an intro played once, a wrap that keeps the fraction it overshot by, held to a double-precision oracle over a thousand wraps; points that are not part of the clip are the whole clip); fades landing on exactly the frame round(seconds x rate) frames in, linear and equal power, a snap for a NaN or non-positive time, one cancelled by another volume, a fade-in counted from when the voice is first heard; a scheduled start sample accurate across blocks and counted in OUTPUT frames of the mixer; position and duration in seconds of the clip; the three events in their order, once, from a virtual voice as from an audible one, bounded to 256 with the dropped counted, and none from a voice that was removed or taken by the cap; a group pause and a group's gain over a time, Master's pause freezing everything. And the engine's calls on a headless engine: the transport forwarded, a Play with a delay and a fade-in, a loop flag set through the engine that a component's own flag overrides on the next frame, loop points, a group's gain over a time, group pause and the simulation's pause (who follows it by default; Music and Ui carry on; an explicit pause outlasts the simulation's; a source's voice stands still and the component pass does not undo it). And, from step 3, the AUDIO LEDGER and the clip-length service under it: lengths told, forgotten and cached as zero when a file cannot be read; handles from a counter at 1 with 0 and unknown handles inert; the finish tick held to the double recurrence (rate, pitch clamped, a pause, a seek, a start delay and offset, a stop with and with no fade, a fade of the volume, a fade in, the 256 cap and its one warning); the hash (no ledger, an empty one and a reset one are the same number, every tick-written field moves it, nothing of the engine does, no contributor registered); the same answers and hashes with no engine, a headless engine and odd blocks; the resets (Play, Stop, a scene load, a recording's start, a rewind) and the engine voices they stop; the engine's half (volume, fade, pitch, pause, seek, stop, group gain, a bounded queue) and a positional one-shot heard from where it is with no entity; and the driver ticking it after the layers and not while the world is held. And, from step 4, the script audio block (ABI 14.9): every call of the block does what the same call on the ledger does (held by the ledger's fold after every tick), what it refuses (a null, empty or over-long path, a position that is not finite, a group that is none, a handle that is none or retired, a block with no world, a full ledger) and that it makes no ledger where none is needed, a path the script reuses is copied before the call returns, a script that restarts a sound on `wasFinished` plays the same with no engine, a headless engine and odd blocks (the hash after every tick equal), and a script's play is advanced by the real driver's ledger tick in the same tick. And, from step 5, the loop a clip carries: a voice that loops uses it and a one-shot plays past it, a live loop flag, a voice's own points override it and zero is the whole clip, a loop that does not fit is ignored, it is in source frames at any rate and pitch, the clip-length service and the engine carry it, and the ledger loops inside it as the voice does (the two agree to the frame, at the loop's end as the same instant). And, from the closing pass of S11 (each case written for a defect the pass made on purpose and no suite saw, `docs/planning/2026-12-12-s11-mutants/README.md`): a voice the cap takes from that was paused fades out in silence, a time of a billion seconds is a long ramp and no step, an offset past a loop's end, a one-shot that starts at its end is over before a block is asked for, the event queue keeps the newest of any voice, a fade clamped to [0, 1] and one of another shape to the same level a new fade, Master's pause one ramp for a voice in any group and freezing it, a group's pause repeated every frame landing, what a reset gives back and what it drops, the ledger's clamps and the calls it does not repeat, a step of more wraps than the cap, a stop with a time fading the engine's voice flat or placed, and the script block's negative group and non-finite position.; a name declared streamed measured from its headers, and an undeclared one still decoded whole (card HK19) |
| `test_scripts` | Script registry and dispatch, and the plugin ABI's version and layout as the engine first pinned them (14: the 64-bit entity at offset 48, a world block of 13 pointers, 14 as of 14.5 and 17 as of 14.6); from 14.2 a script drives the time block through the real ABI and the real `TimeControl` (a scale of 0 lands on 1/16, a hit-stop, a counted hold, and the script's own floor holds outside a tick too); and from 14.3 a script draws through `ctx->rng` the numbers the engine's own streams give (per entity with the flag, shared without), and the streams it drew from are in the state hash. From 14.4 (S9) `SUPERSONIC_CURSOR_CONFINED` is 3: a script asks for the fenced pointer through the real ABI and reads 3 while it is in force and 0 while the host or the window's focus holds it back, and a number the engine does not know is ignored; the 14.5 physics and world slots driven as a plugin drives them and held to the C++ queries they stand for (S1), `isGroundedEx` on the world's ground plane under every mask, and `layerMask`'s warning once per unknown name with at most 64 remembered. From 14.7 (S3 and X1) the physics block is ten pointers (S1's four after `isGrounded`, then `raycastAll`, `overlap` and `shapeCast`) and the minor is 7. From 14.8 (S2) the character block (`move`, `moveKinematic`, `addImpulse`, `addImpulseAtPoint`, `trySetHeight`) is driven through the real engine, the own-entity rule (a move of the script's own entity survives the write-back; a teleport the script just made is where the controller starts), and the suite REALLY LOADS the sample plugin (`GameScripts`, in place, `SUPERSONIC_TEST_SAMPLE_PLUGIN`): its `PlatformerCharacter` walks, jumps (coyote time, buffering, the cut of a released jump, the fall limit) and rides its `PlatformLiftScript` lift exactly when the lift's script runs first (the script added later runs first) and one move late when it runs second; with no plugin built it ends Skipped (77), not failed. From 14.9 (S11) the audio block's minor, and the suite loads the sample plugin's `AudioDemoScript` and runs it over the ledger (a sound every `interval` ticks, started only once the last has ended, its ends counted). From 14.11 (S14) the widgets block (twelve pointers) is pinned by size, a registered script hides each kind of UI element through `ui->setVisible` and reads its own widget write, and the suite loads the sample `SettingsMenuScript` and drives it with a slider moved on one tick and the event heard the tick after. From 14.14 (S16) the camera block (five pointers) is pinned by size and the suite loads the sample `CameraDemoScript` and runs it with the rig as the tick runs them: the shake and the zoom on the turn, the cut in the same tick, exactly. From 14.12 (S18) the animation block is pinned by size and event record (32 bytes), the suite loads the sample plugin's `AnimationDemoScript` (a position tween that ping-pongs, a scale tween that loops, a tint, a state value, a one-shot spin it restarts when `tweenIsFinished`, and a flipbook whose events it counts and whose finish it restarts) and runs it twice to the same hash, and a context with no animation block makes it do nothing. From 14.13 (X6) the emitter block (six pointers) is pinned by size, and the suite loads the sample `EmitterDemoScript` and runs it beside the frame's particle update (it plays on its first tick, asks for a burst every interval, pauses and plays again, stops and clears; a context with no emitter block is returned from). From 14.16 (S19) the suite loads the sample `LevelSwitchScript` over the two sample scenes and runs it as the driver does (the scripts, the commands, the frame's end where the load is applied): as a Replace the player goes and as a Switch the tagged player stays, the globals the first level wrote are what the second level's first tick reads, they are in the hash, and a second run is the same to the bit; a context with no globals block is returned from. |
| `test_scriptabi` | The script plugin ABI as a contract (`core/ScriptPluginApi.h`, versions 14.minor). Every slot of every block the engine hands a script is wired, the layout pins are unconditional and hold for every minor (the header is read, and a conditional that names the version or the minor, in any spelling, or a pin standing inside one, fails the suite, which is itself held against a dozen such spellings), and the version gate is a pure function held to every case: a plugin of the last major refused naming both versions, one with no minor export refused naming the symbol, one missing several symbols told about all of them at once, one built against a newer minor refused, an older minor accepted. `input->mouseDelta` and `ui->wasSubmitted` are called through the blocks and answer about the tick and not the frame, and every slot that takes an entity converts its token and does nothing for one that names nothing. The 64-bit entity token: id plus scene generation, 0 for none, a destroyed entity's token and a token of a replaced scene name nothing, a destroyed contact partner reads as 0 and no id is minted for it. And what a script can read and write of another entity's position: the world as it stood when the pass began whatever order scripts run in, but for what the character block moves at once (for another script's position read, for a ray and for a grounding query), the 14.8 character block's layout and its calls wired slot by slot (S2), a world position composed from the locals and never the frame cache and costing the depth of the hierarchy and not its square (checked as how the time grows with the depth, a wall clock being noise), `setPosition` queued and resolved in a canonical order, and the log block (From 14.1: the lookup and events blocks are wired slot by slot, their layout and the 40-byte event record are pinned, a plugin of 14.0 is accepted by an engine of 14.1 and one of 14.1 refused by an engine of 14.0. From 14.2: the `timeControl` block is wired slot by slot with its three requests pinned at their offsets and the context's own at 56 + 9 pointers, a plugin of 14.1 is accepted by an engine of 14.2 and one of 14.2 refused by an engine of 14.1, naming both.) From 14.3: the random block is wired slot by slot and keyed by the entity's identity (an entity with the same id draws the same numbers in a registry that loaded its scene once and one that loaded it three times, whatever its token and its handle), `lo == hi` draws nothing, a chance always draws one, a block made with no binding draws nothing and makes no service, a 14.2 plugin loads in a 14.3 engine and a 14.3 plugin is refused by a 14.2 one. The table has its 14.4 row (no block grew) and the gate holds 14.3 against 14.4 both ways; the 14.5 row of the slot table and its offsets (S1). From 14.6 (S5) the world block has three slots more (its row is 17 pointers, their offsets frozen) and the gate holds 14.5 against 14.6 both ways; `setActive` is queued (the target runs the pass that switched it off, is skipped from the next, two scripts that disagree leave it inactive in either pool order, a request for an entity destroyed in the same batch is harmless, and `isActive` reads the world as the pass began); `spawnPrefabEx` hands back the token the root will have (it names nothing before the boundary, the 257th in a tick answers 0, two fresh registries running one script hand out the same tokens, a spawn that fails leaves its token naming nothing, a tree prefab's token is its root's); and `destroyEntity` takes the subtree (children first, each entity once however the roots are listed, one `ENTITY_DESTROYED` per entity that goes) and a fresh registry running the same spawn and destroy script hashes the same at every tick. From 14.7 (S3): `raycastAll` and `overlap` are driven through the real glue by a registered script (hits nearest first and cut to the capacity, the entity as a token, the trigger and starts-inside flags, an ignored token and a layer mask; an overlap by a sphere, a capsule and a box, the members a kind does not read ignored, an unknown kind, a radius of 0, a NaN, a null array, no room and no shape each answering 0 and writing nothing), the table has its 14.7 row and the gate holds 14.6 against 14.7 both ways. X1 adds `shapeCast` to that block, driven through the real glue by a registered script (a sphere, a capsule and a box onto a box: the first hit's token, fraction, point and normal, the starts-overlapping flag, the skip flag, a layer mask, an ignored token and the trigger flag; an unknown kind, a radius of 0, a NaN anywhere, a null shape, motion or hit, and a motion of 0 each answering 0 and writing nothing) and pins the 48-byte `SupersonicScriptShapeHit` and `shapeCast`'s offset (slot 9, after S1's four at 3 to 6 and S3's two at 7 and 8). S14 adds a `widgets` column to the table of slots per minor (the 14.11 offsets and the context's size), the toggle's and the slider's read and write, the radio group, a change that is the tick's and never the script's own write, enable, focus and navigation, the scale, every call refused with a token that names nothing, and a replay handing a script the recorded values and changes whatever the live pointer did, and `PlayMode::Stop` giving back the navigation and scale settings a script wrote during Play. S16 adds a `camera` column to the table of slots (the 14.14 row, after S18's 14.12 and X6's 14.13), the four calls wired, and their behaviour: the token 0 is the PRIMARY camera and not the first one, every call answers 1 only when it reached a rig and wrote, a destroyed entity's token is no clear for `setTarget`, a number a call cannot use writes nothing, a null opaque answers 0, and a script's calls are in the camera of the same tick, two shakes folding in the order the scripts ran in (each step held to 1) with trauma bit patterns pinned for that order, since float addition is not associative. S18 adds an `animationEx` column to the table of slots per minor (the 14.12 offsets, the 12-pointer block (an opaque and eleven slots, with no skeletal read), the 32-byte `SupersonicAnimationEvent` and the context's size), every slot wired through the real glue (a tween of each target, the easing numbers equal to the engine's tables, the refusals of `tweenStart`, the flipbook calls including `spritePlay` rewinding a finished run, event reads by index with the clip and frame and an out-of-range index answering 0, an opaque of null tolerated), and a script that starts a tween and hears a sprite event through the real pass. X6 adds an `emitter` column (the 14.13 offsets, between S18's 14.12 row and S16's 14.14 one, and the context at 192 bytes at 14.14, 200 bytes with S27's 14.15 `effects` block) and the emitter block's cases: play, pause, stop and clear on a real emitter through a frame's particle update, a burst that adds up, saturates and is refused when it is not positive, a token that names nothing or an entity with no emitter refused, a null opaque survived, a script run through the engine's pass handed the block, and none of it in the state hash. From 14.15 (S27) the `effects` block (an opaque, `playEffect` and `stopEffect`; deliberately no `playCue`) is pinned by size and slot, and the context is 56 plus eighteen pointers, 200 bytes on a 64-bit build. From 14.16 (S19) the `globals` block (an opaque and seven calls) is pinned by size and slot, the load-mode constants are pinned and checked against the engine's `LoadMode`, the context is 56 plus nineteen pointers, 208 bytes, and the block is driven: a script handed it writes and reads in one call (the store acts at once), `getGlobalString` copies the way `snprintf` does, every refusal of the store is a refusal of the call that says so once per reason (four reasons, however often the call repeats), a null opaque answers the fallback, `loadSceneMode` asks for a Replace or a Switch and the later request of a frame wins, a mode that is neither is refused with one line, and `lastLoadFailed` reads the answer. From 14.18 (HP13, after HU4's two text-key slots on the ui block in 14.17) the `animGraph` block (an opaque and four calls) is pinned by size and slot, the context is 56 plus twenty pointers, 216 bytes, and a script drives a real graph through it: writes on either clock, reads only of a simulated animator, and every bad name, value and type refused. |
| `test_blending` | Cross-fade between clips, blend weights, clip switching |
| `test_spotlight` | Cone angles, the straight-down lookAt collapse, shadow frustum fit |
| `test_pointshadow` | Cube-face view matrices, slot assignment, per-light indices |
| `test_uicanvas` | Canvas layout, anchoring, rect resolution, and a stack landing where one element of its size would at scales other than 1, on its own and through the layout pass with a nested stack. S14 adds the pure widget rules: the skin state order, the slider's parts, the clamp and the snap, the keyboard step, a press on the track and on the handle, the snap while dragging, the vertical slider, the radio group, and the same under a scale. A held drag reads the pointer only when it moved, so a layout that moves under a still pointer, and a value written meanwhile, stand. |
| `test_uiinput` | UI hit testing, press and release routing. Also the key a click is recorded under: a button's stable id, or 2^62 plus its index when it has none. Also a text field's Enter handed to one tick like a click (`submitPending`, `submittedThisTick`), dropped when nothing ticks, and never heard by a replayed tick. S14 adds the pre-tick pointer-ownership pass in the order the app really runs a frame (a tap on a button is not the game's on the tick of the press, a touch that jumps is judged where it landed, a drag that began on UI stays the UI's, a decorative panel does not block, a disabled, hidden or clipped element, the early out), a toggle's click and its one-tick change, a radio group telling both members, a slider's drag that leaves it, the owner pass, the three registry-side writers, `uiv`'s values handed to a tick and a replayed tick's edges, and a script's UI scale moving where a button is drawn and where a click lands together. The review pass adds the order a full event queue keeps (the lowest keys, whatever order the pools hold the widgets in), the press fold lasting the rest of its frame's ticks and not the next frame, and the fixture's scale slider held under a still pointer with a script that sets the scale from it. |
| `test_uinav` | Focus navigation with pad and keyboard, opt-in (S14): the nearest element in a direction over a column, a row, a grid and a stagger (the sideways offset counted double, ties, wrap), the first focus, the press that only shows the ring, accept and step by kind, the highest layer owning navigation, a focus that hides or is destroyed or survives a scene change, the pointer hiding the ring, a text field suspending it, an accept that is a click a tick reads and a recording keeps, and what the six named actions publish |
| `test_screenoverlay` | The screen overlay drawn after the tone map: where a quad lands in clip space and texture space, that order is draw order, the blend it is drawn with, and that the shader carries the same vertex table. And the composite under it: the four numbers each scene encoding sends, and that the shader's branches are numbered as the enum is. And where it is drawn (`ScreenOverlay::Placement`): which placement leaves the picture for which picture and image sizes, the viewport and scissor that put it on the window where the picture is shown (in framebuffer pixels, the scissor clamped and the viewport not), and that its pipeline blends exactly as ImGui's, read from the backend's source. And that the scene-set choice (full or compact) rides in the overlay's pipeline options, with no default, and changes nothing else about them. And the CPU twin of the post chain (`renderer/CompositeMath.hpp`: the bright pass, the blur's five weights and the composite), held to bytes worked out by hand (LinearHdr 1.0 is 186, a `DisplayEncoded` k/255 is k, a 5/6/5 level of 20 of 31 is 165, and in both linear encodings an exposure of 2 scales the scene plus the bloom) and to the constants still in `bloom_bright`, `bloom_blur` and `bloom_composite.frag`. And which passes the chain records (`renderer/PostPlan.hpp`): the composite alone for a `DisplayEncoded` scene and for a bloom of exactly zero, with the composite sent no bloom to add, else the bright pass, the two blurs and the composite |
| `test_audiowake` | When an Android app's sound stops and starts (`src/platform/AudioWake.hpp`): the order an API 33 emulator logged for a minimise and return (no wake at RESUME or INIT_WINDOW, exactly one at GAINED_FOCUS), a phone that never sends the focus woken a second after the resume, a pause cancelling that, one suspend per pause, a focus that arrives before its window, and focus arriving after the fallback asking for one fresh stream. Policy only: whether the sound is HEARD needs a device |
| `test_audiostreamkeeper` | What to do with the output stream (`core/AudioStreamKeeper.hpp`), against a fake that records calls and scripts failures: suspend closes, resume opens a new stream and never reuses one, a repeated resume and a resume over a running stream open nothing, a failed open retried at 1, 2, 4, 8, 16, 30, 30 seconds, a disconnected stream reopened, nothing opening while suspended, and a stream that dies at once not reopened every frame |
| `test_mixer` | Voice mixing: volume, summing, clamping rather than wrapping (and counting what it cuts), looping, pitch and sample-rate conversion, panning, mono and 8-bit clips; the duck rule and the master limiter against closed-form gains (card HK17): a delayed speech line, the hold, two rules on one target, the ceiling against NaN and overflow, the release ending at exactly 1.0, the same bits in any block split, and nothing set being bit for bit the mixer without them; and the voice core (S10): 128-frame ramps that do not depend on how a backend chunks its blocks, volume groups with Master, the id-ordered sum, the finish flag set in the block that renders a one-shot's last frame, virtual voices whose cursor matches an audible twin's to the bit, a single voice bit-identical to the pre-S10 mixer against a frozen copy of its loop, a thread that mixes while another changes everything, and the voice cap: the order voices are taken from (lowest priority, then quietest by volume times group times Master, then oldest), a newcomer refused rather than cutting a louder one, a silent voice made audible later not taken from, a loop silenced and brought back with the cursor of an uncapped twin and the sound of a mixer that never had it, the best-ranked held voice coming back first, the 256-voice ceiling, and a taken one-shot fading out over 128 frames |
| `test_gameruntime` | Manifest parsing, packaged-game detection, executable-relative paths, and where a game's files resolve from: its own folder, the working directory, or the engine root the build named. And the window: the `Fullscreen` key and which of it and the two flags wins, how a `--hidden` run starts (windowed, fitted to nothing, whatever the manifest says), a windowed game's manifest unchanged byte for byte, and `WindowControl`'s latch against a stand-in window — nothing applies until taken, the last request wins, a refused size latches nothing, hiding the cursor leaves a lock alone, a fullscreen mode rides on the fullscreen request and one the monitor does not offer is refused — with the modes a menu lists, the rate a fullscreen mode runs at, and the monitor a window goes fullscreen on. And the opt-ins of a slow start: `pumpEventsDuringStartup` off by default and never in the manifest's text, and the file log's elapsed times (`INFO +1.234s [Category] message`: written only when asked, rising, the console and the buffer unstamped). And the minimum Vulkan version a game may ask for (`minimumVulkanMinor`: 2 by default, 0 for Vulkan 1.0, at most 2, never in the manifest's text), the version the instance asks of a system's loader, the version the allocator is told (the lower of the device's and the instance's, capped at 2) the words for a GPU short of the scene layout's storage buffers, which of several GPUs is taken (hardware first, then 1.2 or newer, then discrete), and which scene layout a GPU gets: the full one, the compact one without the clustered lights and the sky, or a refusal. And the performance-measurement opt-ins (`perfOverlay`, `perfLogSeconds`, `assetWatching`, and since S31 `assetWatchOverlays`: off or as before by default, never in the manifest's text), the frame statistics (median, 95th percentile, counts of long frames, the verdict from the split), the overlay's report of each fixed size it measured, and the profiler's idle-wait zone and count. And the scene-performance opt-ins (`spritesOnlyScenePipelines`, `dynamicResolution`: off by default and never in the manifest's text) and the dynamic-resolution controller on stand-in GPUs, now also: a frame with a fixed share keeps a step that bought a real gain and does not hunt, and a live `Reconfigure`: a slow one settles in a few steps and holds, a fast one is never touched, one that cannot meet the target stops at the floor, one with room rises to where it still has 20% to spare, a hitch, a pause or a nonsense frame decides nothing, and a self-contradicting config is mended. And `screenOverlayPlacement`: the picture by default, never in the manifest's text, and the perf log's size line naming the window path only where it ran. And the controller's tiers and scene memory (E50, opt-in): with none asked and no scene noted, `ObserveFrame` is `Observe` return for return and getter for getter over 1,000 random traces, and none of the new fields is in the manifest's text; the quality floor for windows of 720 to 1600 lines and scenes of 0 to 768 lines of art, and the mending of the new fields; `RenderScaleControl::NoteScene` latched like a request; and on stand-in devices (a GPU part that follows the pixel count, a CPU part, the CPU's wait for the GPU, a paced variant, heat): a slow tablet's menu keeping 30 at or above the emergency floor and its levels sharper, a phone's level back at 58 above its quality floor within seconds of its menu's 30, a fast tablet never leaving the upper tier through its slow launch, a CPU-bound phone keeping its picture and never probing, a paced loop changing tier only when it must (and a light level after a heavy menu there not left under its quality floor), a failed probe held off a minute and two ending the probing of a scene for the session (through its reloads), each scene's own tier and size restored with nothing to fall through, a burst of hitches moving nothing (a window's median, not its mean), a load frame and a resume settling the controller for 30 frames and a second; and a picture row's ceilings (`RenderScaleControl::RequestCapped` latched and clamped as `RequestFixed` is, `DynamicResolution::RequestIsApplied` for every pick in every state, `ForRequest`'s configuration for each pick on four windows with Fixed E47's pin bit for bit, a ceiling falling to the emergency floor where a pin is held, a ceiling at its floor remembering each scene's size and settling on each entry as the game's own controller does), with a grid of 96 stand-in devices checking that no ceiling is exceeded, that Balanced and Fast each keep at least 0.94 of Automatic's frame rate and that Sharp never resizes. The stand-in bounds are estimates, printed as `E50 rest:` lines (the grid's failing cells as `E50 grid:` lines). And the perf line a tester sends: byte for byte what it was when no GPU time was read, with `, gpu 8.0 (scene 6.0, shadow 1.0, post 0.5)` after the ticks and before the caller's suffix when frames had one (a mean over the frames that had a read), the readout a fourth line only then, and `GameManifest::gpuTimers` and `debugLabels` off by default and absent from the manifest's text. And S9: the present mode's pure choice (Auto is the old rule for every subset of what a surface can offer, and says when it fell back), the state that makes a request equal to what is in force cost nothing, the frame pacer's arithmetic (never ahead of its limit, no drift, no burst after a hitch, the guard rule with the stock-Windows case), the limiter against a made-up clock (never early, spinning where sleeping cannot be trusted, its sleep and its calibration kept off what the resolution controller is fed, across a change of limit too) and the real sleep and clock (a lower bound only, from after the calibration), a limited loop not read as a slow one by the resolution controller (with the control that proves the test can see the fault), the rules the limit starts by (a command line's `--max-fps` beats the manifest, an out-of-range manifest value is none, and under `--fixed-step` a game's own limit is ignored so a capture never slows to real time), the second latch beside the window's own, and hiding a Confined pointer. |
| `test_launchoptions` | Argument parsing, missing values, malformed counts, `--fullscreen` refused beside `--windowed`, and `--hidden` composing with a capture run, refused beside `--fullscreen` and warning without `--frames`. And `--screenshot-ui`: which frames are read back from the swapchain, decided before each is drawn, and their stamped names. And how many PNGs a `--frames` run owes, counted as the loop picks them, with fewer written than owed a failure. And `--vulkan-1-0` and `--compact-scene`, off unless asked, and `--gpu-timers` and `--debug-labels` beside them. And `--debug-draw`: a comma list of `colliders`, `joints`, `contacts` and `hitboxes` or `all`, repeated lists adding up, and an empty word, a trailing comma or an unknown word refused with the flag's name. And the verdict `main()` and the stalled-replay host share on a finished `--replay` run (`LaunchOptions::ReplayFailure`): a divergence fails, a replay a pause stopped fails with its own sentence, and neither passes. And S9's flags: `--present <p>[,<q>]` (one word, or a start and one switch that needs `--frames` of at least 6 and a frame that owes no capture, so not `--screenshot-every 1`; the frame the switch is made in is found by the same rule the app uses, held against the full scan for every length and cadence), `--max-fps` (0 or 15 to 1000) and `--cursor-mode` (normal, hidden, locked, confined), each refusing what it should and named in the usage. And `--headless` (HU17, C6): off unless asked, implying `--fixed-step` 1/60 unless a step is given in either order, needing `--frames` or `--replay` (and `--record` needing `--frames`), accepting `--window` and `--import-assets`, refused beside each of the fourteen flags that ask for a window, a device, a capture or the present path with one message naming BOTH flags whichever was typed first; `Usage()` listing it; `UsageErrorExit` (2 when `--headless` is among the arguments of a refused line, else 1) and `AppRefusal` (the sentence a `SupersonicApp` throws); and the pure functions of a headless run's end: its verdict (diverged, then stalled, then short, else ok, the quit latch of the stall guard not read as a quit, a `--frames` prefix a pass), its exit status, the note a prefix prints and the grammar of the one result line (a 16-digit lowercase hash, the step with nine digits, and the same line and note under a global locale that groups its thousands and has a comma for a decimal point), and `LaunchOptions::wantsPrefetch` (X4: true for a run a person plays, false under `--hidden`, `--headless` and `--replay`) (S21 A2) Only a run a person watches loads environments in a job: not one with a fixed step, a frame count, a capture, a recording, a replay, `--hidden` or `--headless`. |
| `test_imagepixels` | Pixels in memory: a swapchain readback packed for a PNG — BGRA swizzled channel by channel, RGBA untouched, every alpha 255, padded rows packed tight. And Godot's alpha-border fix, rule by rule: filled below alpha 20 and read from 20, four texels of reach in a square, the nearest by distance, ties to the first in row order, and a texel with nothing in reach left alone |
| `test_json` | Depth limit, trailing content, duplicate keys, malformed input, and an object's keys in the order the document wrote them, through repeats, later additions, copies and moves, with the map underneath unchanged; and `Json::ParseStrict`, which refuses a key written twice in one object, at any depth, naming it (`Json::Parse` still takes the last); and the writer (S20, `core/JsonWriter.hpp`): structure, escapes, the shortest number text that reads back (a point under a comma locale, `-0`, non-finite as `null`), nesting refused at the parser's depth so that what is written reads, misuse recorded, and a parsed tree written back in its own key order; and (review pass) `\u` read as exactly four hex digits and a surrogate pair as one character (a half with no partner is U+FFFD), the writer writing valid UTF-8 whatever it is handed, and a float read back as the float even for the 2 of the 2^32 where the reader's double-then-cast rounds twice, with the printf route for numbers (`PrintfNumberText`) held in the C locale and, where one is installed, under a locale with a comma (NOT CHECKED otherwise, and the suite ends Skipped) |
| `test_scenemanager` | Deferred loads, Save As, failed-save and failed-load behaviour. Also that a new scene and a file load replace the solver settings and never inherit the last scene's; layer names and exceptions do not outlive a New Scene, a load or a snapshot restore (S1). S19 adds the `SceneLoadInfo` a successful load or New scene leaves in the registry's context (the scene left, the scene opened, the mode, whether it was a New scene, the `SceneGeneration` it produced and its message), a failed load that publishes and bumps nothing and leaves the previous info as it was, the manager's `LastLoadFailed` and `LastLoadMessage` (cleared by the next load that works), and a snapshot restore that leaves the info stale and recognisable by its generation. Step 3: a Switch keeps what carries `PersistOnLoadComponent` and everything under it and destroys the rest (the kept entity is the same handle with the same stable id and components, the file's entities are minted past every id ever handed out, and take the slots the destroyed ones held in creation order), a load that does not ask for one (the default, a New scene, a snapshot restore) ignores the tag, a kept entity whose parent goes is a root at its world placement and one log line, a kept joint whose other end goes hangs from the world, a file id a kept entity holds is renumbered with the camera rig's target, a socket's skinned entity and a described component's reference following (and one a kept entity still names is not handed out), a kept interpolated entity is asked to cut, the event queue is cleared and one SCENE_LOADED follows, a Switch that fails (a missing file, a repeated id) destroys nothing and publishes nothing, a scene that authors a kept entity gets two and one warning, and one history Switched twice leaves the same handles, ids and hash. Step 4: the globals store (sorted, a number and a string of one name kept apart, a value replaced and not added, a NaN or an infinity, an empty, long or control-character name and a long string refused, the bound of 256 of each kind with a held name still replaceable, one distinct sentence per refusal) and that a Replace, a Switch, a New scene and a load that fails each leave it as it was |
| `test_sceneload` | A scene opened BESIDE the open one and taken away again (X4, step 1): `SceneManager::RequestAdditive(path, id)` and `RequestUnload(id)`, applied at the frame's end with a load. The additive file's entities are marked `SceneMember{id}` (runtime only, in no file), numbered as a Switch numbers them (the file's own id where nothing alive holds or names it, else the counter's, with their references (camera rig target, socket entity) following; a reload of one file gets its numbers back where nobody holds them, and a number the COUNTER handed out is never handed out again), and the primary scene alone owns the settings, the clock, the event queue, `SceneGeneration` and `SceneLoadInfo`, which an additive load leaves exactly as it was. A refused request (an id already loaded, scene 0, a scene that is not loaded, a file that does not parse, a newer file, an invalid one, a file that is not there) leaves the registry byte for byte what it was and says why; an unload destroys the scene's entities one at a time, re-roots a child that is not a member at its world pose, releases a joint across the boundary; a Replace, a New scene, a snapshot restore and a Switch forget the scenes, and a Switch flattens them into the world it keeps. The state hash sees which scene an entity belongs to and which scenes are loaded, and is the same for a world that never used the calls. The Prepare contract (X4, step 5): `SceneManager::Prepare(path)` parses the file with the real loader into a staging registry and asks the decode cache for every asset it names (a colour picture as `srgb:`, a normal map as `data:`, a glTF model, a clip), says the loader's own sentence and prepares nothing for a file that does not load, leaves `LastLoadFailed` alone and does nothing the second time while every decode it asked for is still held (a batch two loads old, or one whose file changed, has `lost` decodes, is not `IsPrepared` and is asked for again by the next `Prepare`, which decodes only what is gone); a path spelled two ways is one batch; a scene prepared and not finished is waited for by the load that asks for it, which is applied by that same call (a different scene's load does not wait, and a worker that finishes after the swap completes into the cache); `IsPrepared` and `Progress` answer between frames, for display only (a recorded game requests a load from simulation state, never from them: with the cache off both say prepared at once), and say once that they were asked from inside a tick (`TickScope`) instead of answering there; `Unprepare`, the manager's end, a Stop and a snapshot restore each do what the contract says; an additive load of a prepared scene waits the same way; and with the cache off `Prepare` is a dry run of the load |
| `test_assetprefetch` | The decode cache (X4, step 3): `AssetPrefetch`, which reads a level's pictures, glTF models and clips on workers before the level is asked for, keyed by the key the registry that consumes it uses (`srgb:`/`data:` + path, `file:` + path, the clip's path). A decode is made once per key however many threads ask, and taken once; a take waits for the worker that has the asset and never decodes it again; a failed or throwing decode is never installed (the consumer reads for itself and logs as it always did); a cache that is off starts nothing and counts no miss; a request for a file that changed is dropped (`ForgetPath`, which `Invalidate` and `UnloadClip` call); entries are released two loads after they were requested; a cleared Pending entry is finished by its worker into an orphan nobody reads; entries list in request order. The real decoders on a small BMP, WAV and glb, and `AudioEngine::LoadClip` as the consumer that needs no device: the same clip and the same log line with and without a prefetched decode, the fake decode installed in place of the file, a failed prefetch saying nothing, a missing file one error line, and `AssetPrefetch::Keep`, which stamps a prepared scene's entries as wanted by the load that is entered, so a level prepared, then a loading scene, then the level itself keeps its decodes through its own load; every taken decode is reported with the file it was read from, and the app's wiring (`WatchTakenDecodes`) then reports a clip, picture or `.meta` edited after its upload and before anything names its path, and nothing that was not edited |
| `test_assetwatcher` | The asset watcher's cost and change detection, on a fake clock and a fake disk: 1,000 paths cost 61 to 64 stats a frame and 1,000 per interval, a hitch does not put every path on one frame, a path that is not a file backs off 0.5, 1, 2, 4, 4 seconds and a file that returns is found inside that interval, an edit fires after one interval and a settle delay at most, a file still being written, one that changed back, one that keeps its time and changes its size, one of no bytes and one whose stat fails keep their own rules, callbacks run in path order, and the registry sweep is due first, every eighth frame and on request; and on real files with the clock faked, an unchanged file never fires, a changed one fires once with its path, a deleted one does not and a restored one does, a path watched twice is one entry, a write the engine made itself and acknowledged is not read back, and a callback may watch more paths. A new prefab in a watched folder is watched and fires nothing. The table of every asset path (S31): the real headers and the rows agree (a planted path member, a stale row and a stale exemption are each named), every row is reached once with its kind and colour space, the repointer's visit skips the derived row and reaches the probe's HDRI and the gloss and skin paths, the overlay is watched only when asked and the `.meta` only in the editor. The reload seam: each file kind reaches the owner that holds it in a fixed order and an `||` would not stop the rest, a `.meta` reaches the texture and the HUD image of its picture and nobody else, the open scene's rule (clean, edited, playing, another file, two spellings of one path), the Texture Import panel's own `.meta` write is not read back, the editor's scene save is not read back and a refused one tells nobody, and the environment slots remember what they were built from and forget a path on request. S25: the table has a row for a heightfield collider's `Source` (25 rows) and the reload dispatch tells the heightmap cache after the hull cache; `WatchFrom`, which watches a path from the state its data was read from instead of the file as it is now, so an edit already made is a change (a path already watched is left as it is) (S21 A2) A slot's pending load is one ticket: asked again it starts nothing, another file, intensity, an edit, `Clear`, `Cancel` or a recorded result voids it, and tickets are never reused. |
| `test_netwire` | The network's wire basics (S26, step 2), with no wall clock, thread or socket anywhere in them. The bit stream: the bytes of a hand-worked example (`bdca2a00`), every width from 0 to 64 bits at every start offset in a byte, a value that does not fit its width or a cap that is passed is a sticky failure and never a truncation, the variable-length integers in their shortest form only (ten bytes at most, an overlong one, a tenth group above 1 and an eleventh are refused), zigzag at both ends of `int64`, a range as the fewest bits that hold its width (none for one value, a code past the top refused, the whole of `int64` without overflow), a reader handed nothing, a short buffer or a width of 65 never leaves its bytes, whole bytes after padding that must be zero, and a message that ends where it said it did. The per-tick command: the CRC-32 against the values of a second implementation (zlib: `123456789` is `CBF43926`), a packet's bytes written out by hand and sealed by a CRC seeded with the game's protocol id, 1,500 random packets that round trip and re-encode to the same bytes, EVERY strict prefix of a datagram and of a body refused, EVERY flipped bit of a datagram refused as a bad checksum, every byte of a body replaced by every other value either refused or a packet that says itself in the same bytes, another game's id refused whole, a version and a kind this build does not know named before the body is read (a datagram too long, too short or with a wrong seal is named first, and a null buffer that claims bytes is too short, not a crash), what is not the one encoding (an overlong tick, a byte left over, a tick before tick 0) malformed, and the 1,200-byte datagram: 1,200 accepted and 1,201 refused to encode, 1,201 named too long without being read. The loopback network on a virtual clock: endpoints numbered from 1, a datagram arriving at its time and not a microsecond before (4,999 and 5,000), delivery by arrival time and then by send order with the latency changed between sends, an empty or oversized datagram refused and counted, an unknown address counted and not an error, an inbox that is full drops and counts at the receiver, the counters add up, a send copies its bytes, an arrival at the end of time does not wrap into the past, and the endpoint limit. The wire's own source files and the input provider's two name no clock, sleep, thread or socket (a planted one is found, a comment is not code) |
| `test_netlink` | A bad link, and lockstep over it (S26, round 2, steps 3 and 4), on a virtual clock and the suite's own generator, so every number is exact and the same on GCC and Clang. `LinkSimulator`: a `Transport` that wraps a `Transport` and makes its uplink bad on purpose, with a tiny integer generator of its own (SplitMix64, never `std::uniform_*`: the first outputs are pinned) and exactly seven draws for every datagram it accepts whatever becomes of it, so no rate moves another one's sequence: an MTU, loss in parts per million, a two-state burst chain, a bandwidth cap with a bounded queue (rounded up to a microsecond, tail drop), latency and jitter, reordering and duplication, held datagrams released in (time, send order), the counters adding up, and seven named presets (`perfect`, `lan`, `broadband`, `wifi`, `mobile`, `congested`, `hostile`) each with ONE pinned hash of what it delivered over 2,000 datagrams, equal under GCC and Clang and to a Python model written apart (`docs/planning/2026-12-21-s26-mutants/link_model.py`). The sync packet (kind 2): its bytes written out by hand under the protocol id, one encoding, every strict prefix and every flipped bit refused, every malformed body named, and the two kinds told apart by sealed bytes. `NetClock`: the four-time round trip and offset (truncated toward zero), samples that cannot be true refused and counted, the estimate the sample of least round trip over the last sixteen, jitter, remote and local time inverse and clamped, `SuggestInputDelay` and `PlanStart`. `LockstepSession`: an impossible configuration inert and saying why, a tick composed only when EVERY player has it and only with their own bytes (in tick order whatever order they arrive in), the first copy wins and a differing repeat is counted and never applied, a packet bound to the address its slot was given, ticks before the start, behind the run and past the window ignored and counted, an ack that only moves forward and cannot pass what was scheduled, redundancy and the oldest-gap resend until acked, a window cut to fit a datagram, a stall reported with who is missing and for how long, a silent peer reported and never replaced by an input, and an ack that did not arrive asked for again. The proof: a real `TickPacer`, `TimeControl`, `QueuedInputProvider` and `LockstepSession` for each player over a `LinkSimulator`, every executed tick reading its inputs by name against an oracle that is never 0 and hashed against oracle hashes computed apart, over every preset, two machines at 30 and 100 frames a second with clocks a quarter of a day apart, three players, a machine at ten frames a second, the same presets with no outside pump on the links (a datagram then arrives at the first Receive or Send of its link after its time, so every delay rounds up to a frame, with bounds of their own) and a run that begins at tick 5000 past the provider's window (one counted stall frame): no tick ran without every player's input, and the stall counts stay inside bounds measured and stated per preset; the limits the review pass measured are held too (a sync stamp that is not a time cannot pin the echo, a doubled sync keeps its first arrival, a window over the path's MTU is lost whole, a `Send` that drops a datagram does not pump the link); with two controls that fail on purpose (a damaged input is caught by the oracle and by the other player, and a session that never repeats itself stalls past any bound), and the pacer measured and left as it was: a refused tick leaves the time owed, and the frame that finally has the input runs at most five ticks |
| `test_netsock` | The network's real edges (S26, round 3, step 5). The wall clock (monotonic, never 0, against the system's own clock over a sleep) and the address text; the UDP socket on `127.0.0.1` and port 0 only, with a 60-second alarm so a blocking receive is a failure and not a hang (a round trip of every byte value, the sender's address, an empty `Receive` that does not wait, the 1,200-byte limit refused on the way out and dropped and counted on the way in with a raw socket of the test's own, a send to a closed port that is no error, a port in use and an address that is not this machine's refused with a sentence, an open that fails leaving no descriptor behind, a send the system fails counted and its sentence kept); every socket case ends Skipped by its own `NOT CHECKED` line where no socket can be had or the loopback does not carry a datagram (a namespace with it down), and so does the one that binds an address that is not the machine's on a system that binds any, and `SUPERSONIC_NETSOCK_SKIP_SOCKETS=1` says so on purpose (the suite's floor is measured both ways). The reliable packet (kind 3): its bytes by hand with the seal computed by a second implementation, every strict prefix and every flipped bit of every packet refused, one encoding, every malformed body named, the three kinds told apart by sealed bytes. `ReliableChannel`: every message delivered once and in order both ways over every `LinkSimulator` preset, a link whose MTU is under a full packet got through by shrinking the packet, the window of 32 and the kilobyte, an ack that only moves forward, another source or another game refused, the early window, the owner's queue bound (and a held message whose turn came while that queue was full not blocking the ones after it), the resend interval to the microsecond, dead after exactly its timeout and an idle channel's timeout counted from its first send. `TransportDemux`: each kind to its view, the rest dropped and counted, a reader of one view not taking the other's, the bounded queues. The handshake: every message's bytes by hand, one encoding; two players agreeing on slots, the table, the tick and the instant (the joiner's clock six hours from the host's, within its round trip) on every preset; three players slotted in arrival order with the slowest joiner's numbers planning the start; a world that differs rejected by name and taking no slot; a stranger whose first message is not a Hello (junk, a Ping, a Report, a Welcome) taking no place; a host whose window to a joiner that reads nothing is full saying the Start only when it can be queued (held at 31 and at 32); a host bound to every interface; nobody answering, a joiner that goes silent, another protocol, a full game and a late repeat of `Start` whose ack was lost, each ending as it must and at its timeout. |
| `test_netproof` | The end-to-end proof of the network layer (S26, round 3, step 6): two (and three) real `SimulationHost`s of `MainScene`, each behind its own `LinkSimulator`, find one another with the handshake and run N ticks taking turns by frame. The hash after EVERY tick is every other peer's and is the hash of ONE lone host fed the inputs the players sent (the oracle, which shares no code with the session or the link), on every preset, with three players, machines at 30, 60, 100 and 10 frames a second with their clocks six hours apart, and a run that begins at tick 50; a peer whose world is one tick behind is refused by name; the negative control flips one byte of one player's input on its way into one peer and requires the first mismatch to be exactly that tick, the damaged peer to be the damaged oracle and the other the pristine one; every run is shown to have been carried by its `LinkSimulator` and, over a preset that damages datagrams, to have been damaged by it (a run on a perfect network has the same hashes, so the hashes alone cannot say the link was there); a run whose acks are ten seconds apart fills the local stream and goes on (the deadlock the two-process run found, held); the oracle's digest for two players is pinned (`9081c46be205e070`); a world that also holds a heightfield collider read from a heightmap file (one peer from the PNG, the other from the same samples as raw, since the content is hashed and not the path) and a published nav grid that the players' axes write stays in step over a lossy link and equal to the oracle, the boxes held up by the terrain alone, a peer on another heightmap is refused, and one peer's extra grid write or changed terrain file at tick 60 is the first mismatch (and without the grid's contributor the extra write is invisible); and the same peers over real UDP on `127.0.0.1` in one process, plain and behind a `wifi` `LinkSimulator` on the wall clock. It prints `[netproof]` lines for the owner's other machines to compare. |
| `test_contacts` | Enter/stay/exit diffing, pair ordering, normal direction, triggers; and a held tick (a world hold) reports every pair that was touching as a Stay and no edge, keeps the pair set so the first real tick after diffs against it, and does not deliver an Enter or an Exit again; and (S1) an event's point, impulse and approach speed with a pair's substeps merged, the approach memory (held while a pair is quiet for half a second and never fewer than 32 ticks, spent by the Enter), a trigger's Exit that says it was a trigger, and the default Exit order pinned against a reference unordered set. S2: `ContactSurface`, floor, wall and ceiling from a contact list and from the tracker's events (the sign of the normal applied once, not twice), every order of the list, ties, triggers and Exit events skipped |
| `test_sat` | Oriented box collision, face manifolds, the ramp an AABB could not represent |
| `test_lightselection` | Which lights survive the eight-light cap, and that the sun is not one of the casualties |
| `test_light2d` | 2D point lights: what the gather packs (world x and y, the height rather than the transform's z, colour times intensity), that a black light is left out and one past the cap is dropped and counted, and the shader's light loop through its CPU twin: a flat sprite lit by height alone, a normal facing image-right lit from the right and not the left, a rotated sprite lit from the side it turned to, a mirrored one flipped, nothing at or beyond the range. A standing sprite facing down the screen and taking its height from its row, the highlight (Blinn from the frame's eye, times the gloss, summed before the clamp, nothing without a gloss), the header carrying the eye, and both held to Ethanon's vPixelLight and mainSpecular, transliterated, through a port's mapping |
| `test_shadowcache` | The signature that lets a depth pass be skipped, and what must dirty it (and that a pass nothing is visible in ignores the light matrix) |
| `test_resourcesync` | The signature that lets an entity's mesh and texture resolve be skipped, and that the scene's colour space, the overlay path and the gloss path are in it |
| `test_determinism` | That one binary over one scene produces the same frames twice, and that recorded state hashes of two scripted physics worlds (contacts, joints, sleepers, a platform, the ground plane) are unchanged, including the early return and a body with `integrateAfterSolve`. Also that an entity with a stable id is seeded by it, so a world restored from its own snapshot hashes like the live one whichever slots it landed in, that the id counter is part of the hash, and that a registry with no ids hashes exactly as it did before they existed. Also that a group is state and how it is spelled is not (the other order, a repeat and an empty name hash alike; where one name ends is part of the state), and that a name (`TagComponent`) still is not. Also a physics-free random soak: twelve scripted entities (a Transform and a script, no body, no collider, no PhysicsSettings) drawing shared and per-entity numbers through the real plugin ABI for 1200 ticks, the hash at every 60th tick pinned as twenty constants, so a solver change cannot move them and a mismatch on a new platform is the generator, the script path or the hash. Also that the random service is in the hash only once a stream exists (a service with none, or with a seed merely claimed or pinned, leaves every hash as it was, `kCanonical` included), that the root seed and each stream's state are, that the order streams were made in is not, and that it and the world hold fold independently, and the ORDER of the hold, the pending events and the streams (one pinned hash of a world with all three, which any swap of two moves). Also that the solver settings are in the hash only when they are not the defaults (the default is the number it was before the block existed, each of the thirteen fields moves it and no two moves agree, the order they were assigned in is not state, and a value that sanitises to another hashes as that); per-pair collision exceptions are in the hash only while a pair is valid, whatever order, orientation and version history they were added in (S1). S19: `SimulationClock::runTick` is carried across every kind of load (a file, a snapshot restore, an empty scene) where `tick` starts again, is 0 where there was no clock, is not moved by a refused load and is in no hash, and that `PersistOnLoadComponent` is in the hash only while some entity has it (one entity kept moves the hash, the same world's number is pinned, the other entity kept is another world and un-keeping restores the old number). Step 4: the globals are in the hash only while there are any (a store that is empty, or was cleared, is the number it was), the value, the name and the kind of each entry move it and the order set in does not, and one world with a stream, two globals and a contributor is pinned so that two of the terms trading places moves it. S24: a navigation grid in the oracle through `NavSystem::Publish` and `NavSystem::RegisterContributor` (a unit walking a smoothed A* route: two runs that differ by one wall hash alike without the contributor and first differ at the tick the wall is written with it, a cost write, a write a tick late, a wall on the route, and a grid folded by its name and by nothing else), and the paths of 240 seeded searches pinned as two hashes, one over the integers and one over the waypoints' float bits. S25: a procedural terrain (65 x 65, half-integer coordinates) with a sphere, a box, a capsule and a rolling body dropped over the columns where the libm sine disagrees with DetMath's, run for 600 ticks with a pinned trail of ten checkpoints and a second run that must reproduce it, the same bodies over a terrain moved off the origin with a trail of its own, and six rays onto vertices whose height bits are pinned; the trails are the ones that moved by the DetMath change of the terrain's heights (UPGRADING.md has the old and the new values) |
| `test_replay` | Recording a run's input and reading it back: levels carry, edges do not, floats keep their bits, and a truncated file is refused. Also the POINTER — where it is, and the touches on it — which is what makes a session played with a mouse reproducible, and the capture function the engine actually records through, which nothing reached before. Also a recorded UI click keyed by the button's stable id (a click recorded in a churned registry replays on the same button in a fresh one), and replay format 3: the writer emits the lowest version that can say what it holds, and a version 1 or 2 file still reads. Also a recorded tick carrying the tick's OWN mouse movement (`TickMouseDelta`) across frames that ran none, one and three ticks, so a look script replays from the file. Also the run seed: a `seed` line (version 3 only, sixteen hex digits, once) that comes back to the bit, a recording that claimed none written byte for byte as before, versions 1 to 3 read and 4 refused, and a replay that pins the recorded seed so a game's own claim from entropy yields to it (a different seed, or none, diverges at the first checkpoint after a draw), and that the seed kept is the CLAIM and not the root a game derived from it. Also the recording session the app runs (`RecordingSession`, moved out of `SupersonicApp` by HU17 so that a suite can reach it): a recording's checkpoints at tick 0, every 60 and the tick the run stopped on, a replay that accepts every recorded tick and refuses the one after, the in-loop compare of a MID-RUN checkpoint (the last checkpoint is compared only by `Finish`, so no script saw this one), only the first divergence kept, `Finish` comparing the final checkpoint at the clock's tick, the verdict lines `tools/verify-replay.sh` greps with their exact words, the seed line and version 3, an unreadable replay logged with the run going on as a plain one, a replay of no ticks, a recording that cannot be saved, and the stall guard's `NoteStalled`, the clicks and the viewport a tick carries through the session both ways (a stale rectangle and a live click replaced by the file's, a viewport that goes away erased), a clock whose step is 0 recorded as the default tick, the final checkpoint at the clock's tick when a scene load restarted it, and the warning for a replay recorded against another scene And `RecordingSession::ReplayExhausted` (HU17, C6), the one site of the end-of-replay rule: never true for a run that replays nothing, false up to the last recorded tick and true from the tick at the count, an empty recording exhausted at tick 0, and `Step` agreeing with it at every tick on both sides of the end S14 adds the `uiv` segment (a toggle's and a slider's level and change edge on a tick; version 3 only when a recording holds one), its grammar and every refusal, and a session that enables navigation recording and replaying in a process that never did, and a budget of (widget, tick) levels a file may carry (refused before a tick is built, and a tick line keeping only what it wrote).. S19 adds the `load <tick> <replace|switch|new> [<path>]` line (version 3 only, a recording that never loaded stays the version 2 file it was; every refusal with its line, the path as the rest of the line, two loads on one tick, a load AT the declared count and not past it) and a session that crosses a load: its recorded ticks, checkpoints (0, 60 and the final one) and end of replay are the RUN's (`SimulationClock::runTick`), the final checkpoint no longer taken at the new scene's tick, a corrupted checkpoint after the load caught at its tick, and a replay that diverges AT the load when the world loads otherwise than the file says (a load the file does not list, a listed one never made, another tick, another mode, one load too many) in words and with the first divergence kept, a renamed path only a warning, and a recording that never loaded replaying as before. And who hands a tick its input (S26): the kind of provider a session makes (live, recording, replaying), a provider that is handed in only to a plain session and a session that is set up to record or replay AFTER one was handed is refused with its provider kept, a queued tick fed exactly as a replayed one is, a tick that is missing refused with the world not advancing, a queue that is first-wins and bounded by a WINDOW (a tick is taken from the one the run is at up to 1,023 ahead of it, whatever else is queued, and the window follows the run, so a flood of far-future ticks never takes the place of the tick that is waited for and a provider put in mid-run is not stuck behind it), the replaying provider's tick and no other, the recording provider writing down what was handed, and the live provider handing nothing. S24: a navigation grid in a recording: the same wall reproduces, another wall is `Replay diverged at tick 60`, a wall written a tick late reproduces and one not yet written at tick 60 diverges there, and with no contributor registered another wall is invisible |
| `test_timecontrol` | Time control: `TickPacer` held bit for bit against the old loop (tick counts, the bits of the dropped time and of alpha over 10,000 frames of ugly deltas), and the `TimeControl` dial on top of it - half speed runs half the ticks and each is the same tick, a scale above 1 raises the cap and drops nothing, a slow tick at 16x ends the frame on a wall-time budget (the clock injected), a pause runs no ticks and resumes without a burst, a hit-stop freezes the requested real time and loses none, a hit-stop asked for inside a tick ends the frame's ticks and a hold does not, a counted hold holds exactly its ticks, the three rules (nothing a tick or a script asks for can strand a replay), a stalled replay counted, Step is exactly one tick at any display rate, a scene load restores real time, the world hold's clock (a script's elapsed time does not jump when a hold ends, and the hold is in the state hash only while it is non-zero), the scene `TimeStutter` (a floor, crates, a flipbook and a script that paces time) loading and re-saving to its own bytes, and the property that random pacing never changes the state hash (the pacer yields exactly N ticks of an identical body under any pacing; a tick body that reads the dial is told apart from the plain loop, the control that shows the comparison can fail; the end-to-end claim is `TimeStutter`'s replay), the stalled-replay guard's rule one condition at a time (`TickPacer::ReplayIsStalled`), the cap rounding up at a scale of 1.5 and 2.5, a Step paying down a counted hold, the pacer's per-frame pause flag, and the toolbar's time-scale slider driven through headless ImGui (a typed 16 is 16, not the slider's 4) |
| `test_entityids` | Stable entity ids, opt-in per registry: the allocator (never reissued, Find and Of, Reserve, AssignExact, the last id and its one log line), the scene file's per-entity `Id` and header `NextEntityId` (refused when zero, fractional, past 2^53 - 1 or repeated, with the scene left untouched), the loader's minting rule (a registry that was never in use is not turned on by a file with no ids), the counter surviving a save, a snapshot, undo and Play then Stop, a recycled handle not answering to an old id, a queued spawn that reserves its id before the entity exists, and the scene generation counter |
| `test_lookup` | Names, groups and the order lookups answer in. `GroupsComponent` is sorted and unique in every mutator, written only when non-empty and normalised again by the reader (a scene with `"b", "a", "b"` loads as `a`, `b` and hashes like the sorted one), and survives save, snapshot, undo, redo, Play then Stop, a prefab and an editor duplicate. `EntityLookup` answers in one canonical order (the lowest id first, entities with no id after every one that has one): a live world with recycled slots and the same world restored from a snapshot return the same list of ids, and the case where they cannot (an entity with no id) is held as the limit it is. There is no index: a tag assigned straight to the string is found at once. The ABI's lookup block answers through tokens, takes a stale token for nothing, cuts a name on a character boundary and reports the total like `snprintf`; a script's group change is queued to the tick boundary, so the script that runs second sees the old group state in either order, an add and a remove of one name end the same in both orders, and a tick whose only change is a group op is applied (`PendingCommands::Empty` and `Clear` list it). A group is in the state hash and a registry without one hashes as before |
| `test_events` | The event queue. An event emitted in tick T is delivered in T+1 and only then, to a native layer and a script alike; delivery is ascending in a total key over the whole record whichever order the emitters ran in (two scripts and a layer sharing one source, the script pool built both ways round); `Emit` outside a tick (before it, after it, from a layer's `OnUpdate`) is refused, counted and logged once per frame; 4097 emits in one tick keep 4096 and count one dropped; a load, an undo restore or Stop clears what is pending and the first tick after is told once by a derived `SCENE_LOADED`, and a refused load changes nothing; pending events are in the state hash (every field of the record, folded so that emission order is not state) and an empty queue is not; through the ABI a script emits `door_opened` and another polls it next tick against `nameId`, the source token resolving back to the emitter, with a scene-generation bump leaving the queue and the hash alone; an `ENTITY_DESTROYED` names an entity that is gone; a held tick (a world hold, which skips every script) delivers nothing and keeps what is pending, so an event emitted in the tick that asked for the hold, and one a layer emits during it, are delivered together to layers and scripts alike on the first tick after, and are in the hash meanwhile; and `assets/scenes/SignalDemo.scene` loads as the replay check needs it. S14: `SUPERSONIC_EVENT_UI_VALUE_CHANGED` is the engine's kind 3, and a widget's change is emitted in the layers step and delivered the tick after. |
| `test_camera` | That the fly camera can be turned off, in both halves, that a scene written before the switch existed still flies, and that the editor's own eye can go flat and come back. S23's placement rules, as pure functions against numbers worked out by hand: the absolute grid snap (halves away from zero, the axes a drag moved and no others, in the parent's frame, Ctrl inverting the toolbar), the step ImGuizmo is given for rotate and scale and none for translate, a pivot at the world image of the bounds' middle and the delta that turns the entity about it (a gizmo that did not move moves nothing, bit for bit), the 2D view's axis mask, the six axis views, orbit (the pivot keeps its place on screen, no pole), pan, dolly and fly-speed arithmetic, the keys that pan a 2D view (right button and latch, so W stays the gizmo's), the XY grid emitted into `WorldShapes` (lattice, thinning, colours, side, and drawn only while editing in a plane view), the drop point (nearer of a collider and a bounds hit, the ground, the plane in a 2D view, a snapped drop rounding every axis but the surface's), `PlaceAsset` for a prefab, a mesh and a texture, Drop to Ground (down only), the bounds of the scene (switched-off entities left out) and that a placed entity's files are enumerated by `AssetRefs::Collect`. The ImGui glue and a real pointer are the local handoff's |
| `test_camera2d` | The 2D camera rig (S16). The pure functions against numbers worked out on paper: the three follow models (Instant, Lag's half-life, the critically damped spring's closed form, which is the same for one long step and a hundred short ones and never overshoots from rest), the dead zone, the look-ahead, the view's half extent, the bounds clamp on each axis (a rect smaller than the view centres it), the zoom limits, trauma, the shake's noise, the snap grid, the integer and contain fits and the parallax shift, each total over NaN and infinity. The system on a registry: the first tick puts the camera on its goal, a lost target holds it, no target leaves it alone, the mirror into a root camera's transform, a step that is not positive passes no time, the zoom heads for its target within its limits and the bounds are read through the NEW zoom. The state hash folds the rig only when it exists and only its state. Through a `SimulationHost`: the rig runs after the layers in the same tick, a held tick moves no camera, the camera is the same at 1/30, 1/60, 1/90, 1/120 and 1/144 of a second a frame, the bounds follow the shape of the window (16:9 against 4:3) and a replay recorded at one window shape is reproduced in another because the viewport is replay-restored. The render copy: no rig draws the camera as it is, the fit lands in the copy and never in the camera, the shake is along the camera's own right and up, the snap is the last word and lands on the pixel grid, picking goes through the shake only when asked, and parallax shifts a layer and its subtree and puts every matrix back bit for bit (and shifts nothing for a product that overflows). The review pass's cases: a cut, the first tick and a reacquired target are drawn on their goal at every alpha, `SetTarget` to another entity forgets the old target's place, the ticks that run before the first viewport at four frame rates and what they leave, and the two orders of two shakes as bit patterns |
| `test_camerarig` | The 2D camera rig's authoring (S16). `CameraFollow` and `Parallax` in a scene: every authored field survives the text to the bit and write, read, write is a fixed point, the runtime half (position, velocity, look-ahead, trauma) is never written and a load starts it from nothing, the enums are words and an unknown word is the default, a hostile file (a negative time, a zero frequency, a design size of nothing, `1e300`, a target that is not a whole number, a member of the wrong shape) loads field by field as the component's defaults, a value that is not finite is written as its default so the file stays readable, a target id names the same entity after a snapshot save and load, and an entity with no rig writes neither key. The editor's rectangles (dead zone, bounds, view footprint) against hand numbers, the overlay through a headless ImGui frame (drawn only for a selected rig camera, every vertex finite and inside the viewport, nothing written), the two inspector sections (a frame in which nothing is touched is not an edit and writes no bit) and Add Component giving a camera only where there is none. The writer writes a value the reader refuses (a zero frequency, a negative time, an infinity) as the field's default, and the dead zone is drawn about the camera less its look-ahead |
| `test_sprite` | Where a cell of a sprite sheet is, when a flipbook advances, that a one-shot stops on its last frame rather than its first — and that the state hash sees which frame it is on, while ignoring the grid it was authored with. S15 adds the world nine-slice: the nine patches against hand numbers, corners that keep their size at every box size, shared seams bit for bit, the pivot, strips, the too-small and over-wide fallbacks, the plain quad, nothing finite-looking reaching a vertex, a bake that is bitwise stable, the content hash, and `Sync` against a fake mesh registry and a fake texture registry (uploaded once, replaced on a change, a texture that arrives late, one that bakes to nothing, switched-off entities) |; S18: the sprite event step (`SpriteEvents::Advance`) ends where `SpriteAnimationSystem::Advance` ends, bit for bit, over a dense sweep of rates, steps, run lengths and loop modes, and the cells it enters are held against an arithmetic oracle that shares no code; an event fires when its cell is ENTERED (not when a run begins), the list is this tick's and a held tick has none, a one-shot's finish is reported once and also reads as `IsFinished`, a flipbook with no track makes no list, collecting changes no flipbook and no hash, the events follow from the hashed state alone (a replay from a checkpoint makes them), the list is capped and counts what it dropped, it is in the order of the entities' stable ids whatever order they were made in (and one entity's events in the order they fired, twenty of them at a time), and the `SpriteEvents` scene key round-trips and drops a bad key. `test_sprite`'s existing "every rate advances as it always did" is unedited. |
| `test_tween` | Easing and tween (S18, `core/Easing.hpp`, `core/TweenSystem.hpp`): the 31 curves held bit for bit to a table `tools/easing_ref.py` makes by transcribing the curves and the three DetMath functions they call into Python (the ends exact for every kind, out-of-range and NaN inputs clamped, a kind past the table a straight line, the source calling no libm), one tween's arithmetic (a Once tween lands on `to` to the bit on the tick it arrives, a loop wraps, a ping-pong turns back, a long or non-positive step), the six targets and every refusal of `Start`, a finished tween seen for exactly one tick and then gone with its component, a switched-off entity not advancing, and the tween in the state hash exactly while it exists |
| `test_feedback` | Feedback and juice (S27, `core/Effects.hpp`): an effect lives a number of TICKS, never a frame time. `Effects::LifetimeTicks` (the nearest whole tick of the fixed step, a half rounding up, never under one; a NaN, zero, negative or infinite lifetime or step reads as one tick; the longest is 2^24), and the built-in `TimedDestroyScript` (parameter `Lifetime` in seconds): the entity is gone on exactly the Nth tick at every step from 1/120 to 1/20 and its destroy is the queued one (it still exists during the Nth script pass), a missing parameter lives one second, two effects do not shorten each other, a held world and a switched-off entity do not age it, a clock far along changes nothing, `TimedDestroyAt` shortens and never lengthens, and the count is hashed script state (two runs hash alike every tick, an edited count is a different hash and ends one tick earlier, and a world that had an effect hashes after it as one that made and destroyed an ordinary entity: the id counter is all it leaves); and the presentation stream and the sound cue (`core/PresentationRandom.hpp`, `core/SoundCue.hpp`): a stateless draw keyed by (cue, counter, caller, ordinal) held bit for bit to `tools/cue_ref.py`'s transcription (the keys, the weighted pick, `Random`, `NoRepeat` and `Shuffle` sequences and the volume and pitch bits), a weight read in 1/1024 integer units, `Random` depending on its four inputs and on no memory, `NoRepeat` never repeating and `Shuffle` playing every clip once a round with no repeat across rounds (a shuffle reads only the cue's play count), an empty cue leaving its history alone, cooldown held to the second (exactly the cooldown later plays, a NaN time reads as 0), the ranges, no simulation stream or hash touched by a hundred sounds, the `.cue` file field by field with twenty-one refusals and the library (read once, a failure remembered, read again once forgotten); and the `Cue` key of an audio source on a headless engine (it plays the clip its cue chooses and not its own file; a loop is one sound and a changed cue starts another; a one-shot plays once and again when toggled; forty-eight sources of one cue and one source restarted forty times do not all sound alike and two runs sound the same; a cooldown keeps a second source quiet until its seconds pass; the cue's volume and pitch are in the voice from its first frame and after the source's own are edited, sample for sample against a plain source; no hash, ledger or stream is touched; an edited cue file, a reloaded clip and a file that appears are heard after `ReloadClip`; a renamed `.cue` is followed) and the effect verbs (S27, step 3): `Effects::ScaleCount` and `Effects::StopTicks` (half rounds up, a floor of one, nonsense is no scale, the cap; the ceiling of the longest particle lifetime in ticks less a hair, so 1 s at 50 Hz is fifty ticks and not fifty-one), `Effects::Play` (the prefab as authored with no parameters, where it was asked and with the id it was reserved; a missing prefab is nothing, with a reason), the tint (every emitter of the tree, alphas multiplied), the count scale (capacity, rate and every burst) and the lifetime (a script-less root is given `TimedDestroyScript`, an authored one has its `Lifetime` replaced, a root with another script is left alone and the rest applies; the effect ends on exactly the Nth tick), `Effects::Stop` (the emitters stop, the root ends a particle lifetime of ticks later, a second stop never lengthens the first, a sooner `Lifetime` still wins, an effect with no emitters ends in a tick, a root with another script is not ended), and the queued form through the ABI's effects block (a token that names nothing until the end of the tick, the shared cap of 256 spawns, two stops in either order the same hash) and the animation glue (S27, step 4: `core/AnimationFeedback.hpp`): which event names are requests (the exact lower-case prefix `cue:` or `fx:` and a path, and nothing else), a flipbook event `fx:` making its effect in the commands of the tick it fired on at the entity's world position (the same in two worlds, the effect in the hash, a prefab that is not there nothing), one `cue:` queuing a request with the tick, the entity's key and the position and no spawn, no id and no hash move, the queue held to 256 and the rest counted, a skeletal `cue:` marked as a frame request and a skeletal `fx:` refused and counted with one log line and no entity, and the audio system's drain on a headless engine (the clip the cue's draw says for that counter, the frame count for a frame request, two sounds of one cue and key in a frame told apart by their ordinal, a sound from where it fired quieter and panned by the distance and none past the range with the cue counting it, a cooldown keeping the second quiet; no hash or ledger touched) |
| `test_tilemap` | Where a cell sits in the world and in the atlas, that a flip swaps one axis and leaves the other, that a map is uploaded once and then replaced behind the same id rather than re-uploaded per stroke, that an emptied map stops drawing instead of showing the fallback cube, and that the state hash sees the cells and not the atlas; and the Tiled JSON importer (S35): csv, base64 and zlib layers to the same cells, the flip bits, an external `.tsj` tileset and a `.tsx` refused by name, hostile maps (a zlib bomb, a path out of the folder, ten billion cells, more cells in all the layers than a map may have, a map that would make thousands of chunk-sized tilemaps) refused naming the layer, the draw order, the collision table from the tiles' classes (in any case, and what is not known said), a tileset file's image from its own folder, a map solid where it is drawn at any pixels-a-unit, and chunks of at most 256 x 256 |
| `test_tilecollision` | Tile collision, one-way platforms and moving platforms (S35, `core/TileGrid.hpp`, `core/OneWay.hpp`, `core/MovingPlatformSystem.hpp`): the shape table (no table is solid, an index past it is solid, an empty cell never is), a crate on one tile and on ten at the height one static box holds it (and the contact normal straight up), a 1.5-wide crate straddling two and three cells level to 1e-3 rad and asleep inside a second (the control, one static box, settles 4 to 5 mrad off), the seam rule (an internal face reports no contact and an exposed one does; a box that crosses a seam by a millimetre catches no wall, a box and a capsule pushed at 8 m/s across twenty cells never receive a normal along the floor and keep their speed within 1 percent), hulls on tiles collided as the hulls they are and not as a default capsule, on a 45 degree slope and with `stableContactOrder` both ways, walls and a pocket thrown at at 30 m/s, a ball rolling down a slope and a flipped one the other way, a ceiling slope, a map turned, scaled and moved, rays, overlaps, points, grounding and shape casts that see the cells and not their seams, a trigger map, the layer masks both ways, a kinematic body against a trigger map and a solid one, the one-way predicate by hand and a OneWayTop tile and an `OneWayPlatformComponent` landed on, risen through and fallen out of, a stack of three that stays on one, the cells a body asks about bounded by its box, the table out of the state hash and the cells in, and a moving platform that is exact on its path, pauses, loops, is in the hash and carries a crate at 60 and at 20 Hz; and the review pass's: a ball sunk past a seam is pushed out (21 of 110 dropped balls used to fall through), a ball landing past one has one support and no kick, a rising one-way map carries its crate, the rise speed and the embed limit are metres at any map scale, a refused one-way cell leaves its map's solid cells in the cast, a crate is held by cells of 1/64 m, a platform that is no longer driven stands still |
| `test_renderplan` | What a pass costs before any of it is recorded: that a run of identical draws is one call, that a batch closes on every change that has to be bound and on nothing else, that the order is never re-sorted, and that a full instance buffer drops draws and says how many. S15 counts what a sprite scene costs: a 64-cell sheet is one call, 64 separate pictures are 64, two sheets alternating are 64 and grouped are 2, the clamp flag is a set of its own, and 1,064 pictures at the 1,024-set cap are 1,024 calls with 41 on the fallback |
| `test_nav` | That the oracle sees a wall move before anything else is worth having, that a diagonal never cuts the seam between two walls, that a goal on a wall is refused rather than flooded from, that cut off is a different answer from far away, and that an exact tie falls the same way every time. S24 (A*, smoothing, the stamp's options, a route in world positions): `NavGrid::FindPath` costs what the field says on every pair of nine hand-built grids and twelve seeded ones (8,244 and 97,036 pairs, each path re-walked by a walker of the test's own), the leave-cost asymmetry, blocked and outside ends, a start that is the goal, the corner rule written again and compared with the field's, the overflow guard on both sides of its boundary (a 7,000-cell corridor, and a route that costs exactly `kMaxDistance`), a grid at the 1,048,576-cell cap searched, three pinned pictures and exact `expanded` and `generated` counts that hold the tie-break, `PathBuffers` reuse equal to fresh and the field left as it was; `LineOfSight` held to an exact segment-against-square test over every pair and every wall of a 7 by 7 grid, corner crossings, open ends and the price of the digital line; `Smooth` on three pinned scenes, a pond of mud kept round and a puddle crossed, a spiral and a staircase, 1,171 seeded paths (a subsequence with both ends, never dearer, idempotent), input it cannot read, and `NavBounds::CellCenters`; the stamp's options (the defaults stamp what the three-argument call always did, a layer mask with layer 0 under the default, an open height window on both planes with NaN and infinity, capsules, hulls through the caller's cache, triggers and switched-off entities still skipped); triangle meshes (ground is walked on and every other face blocks the cells its footprint crosses, the column a wall on a grid line opens, no diagonal step through a diagonal wall, the slope limit at and past it, a face cut to the height window, a closed crate, the other shapes' rules, both planes); `NavSystem::FindRoute` in world positions on both planes, every way it is not found, and `DrawPath`'s lines and ring |
| `test_spatialgrid` | The uniform grid over units, projectiles and pickups (HS1): every query held by hand-numbered cases on both planes, a touch counting and entries outside the bounds found; the same answers as a brute force written from the definition with no cells, on seeded scenes; fifty shuffled insertion orders byte for byte equal; cells visited and candidates tested exactly; a pinned hash of a seeded workload's answers; and the registry adapter's stable-id order under destroy and create churn, switched-off and parented entities, with the state hash unmoved by a rebuild or a query |
| `test_flowfield` | The flow-field service (HS3): the cost map (refusals, a version that counts changes only, a digest of the costs however they got there), and `NavGrid` unchanged on top of it; a field searched a budget at a time against a relaxation written from the definition (no queue, no order), with a control that cuts corners, one big step equal to many small ones to the bit, and nothing of a half-built field readable; the glided direction against hand numbers and a property over every reachable cell of seeded grids (a unit vector, no component into a wall, the first cell entered strictly closer, and a walk that arrives), with the gradient without its two rules as the control that fails it; the cache: keys, staleness, a started build finishing on its own costs, the order of builds by tick and key, a soft cap, and a hash that sees progress (control: one cell further is another hash); published maps and caches in the state hash |
| `test_navmap` | Nav map features (HS4): the ten-and-fourteen distance to the nearest wall (the outside of the map counting as wall) against every wall cell; the class maps against that definition with their controls (a threshold a diagonal short, an edge that is not wall), the passage rule (a unit of radius r needs 2r+1 open cells), a huge radius, class maps cached per radius and remade only when the base's content changes, and a field cache that sees only the changes of its class; the nearest open cell of a fixed spiral against a sort of every cell (with another tie order as the control) and whether a footprint fits, for a class; dynamic obstacles against a recount of the footprints standing (with restoring under one still standing as the control), their refusals, the order of stamps not showing, their hash and its place in the oracle; terrain stamping (the slope limit at and past it, of the gradient and not the steepest edge; water; whole millimetres; a moved, scaled and turned terrain; a tilted one refused; cells off it or touching its edge left; sampling enough not to step over a trench) against the normals of the terrain's own triangles, and the registry stamping what the solver would collide; pinned |
| `test_layerstack` | The seam a game lives in: attach, detach, fixed and per-frame callbacks. Also being told the scene was replaced (`OnSceneChanged` through `SyncScene`): once per load, snapshot restore or undo however many passed, in push order, never for the scene a layer was pushed into, and a layer pushed from inside the callback survives the walk. Every route that replaces the scene announces it (a file, a string, the scene manager's New and Load) and a refused load, which leaves the scene as it was, announces nothing. S19: a layer told of a replacement reads the `SceneLoadInfo` in `OnSceneChanged` and can tell a load from an undo or a restore by its generation, two loads in one sync interval are told once with the later one's info |
| `test_codecextension` | Serialising a game's own components alongside the engine's, held to the same finite-number guard and snapshot precision as the engine's own |
| `test_componentfields` | A game component described once - `RegisterDescribedComponent` - and saved, loaded and offered to the inspector from that one list of fields: the round trip, a field a file does not mention keeping its default, one bad value degrading one field, and Add/Remove Component. Also an `EntityRef` field, a reference to another entity by its stable id, which round trips, resolves, and reads as nothing once its target is destroyed |
| `test_exportpreset` | The export presets file (X5): read strictly, so an unknown or repeated key, a value of the wrong JSON type, a version from a newer engine and every path, size, name and platform rule is refused with the preset and the key named; that writing what was read gives the same bytes; the relative-path rules that keep an output and a clean-up inside the folders they name; the exclude patterns (`*` and `?` stop at `/`, `**` does not, no backtracking blow-up); and that a file that is not there and one that cannot be read are told apart; what a preset gives the packager (every key, the open scene, the fonts read without being loaded), the model behind *File > Export...*, the dialog drawn in every state with no window, and the `--package` command line (S33: its grammar, the one JSON line, the three exit statuses, each refusal leaving nothing) |
| `test_packaging` | That a packaged folder has a binary, a manifest, and the scene it was asked for; what the one-click action has always shipped, byte for byte; and the packager with options (X5): every refusal leaves the disk as it found it, excludes and links, the listing in `package.manifest.json`, two exports of one project giving identical folders, the removal of what the last export wrote and this one does not (never anything it did not write), a failed copy reported as partial, and the licence texts in `licenses/` (S33: present and byte for byte, never stripped by an exclude, partial when one is missing, left out on request) |
| `test_bitmapfont` | The BMFont reader and the glyph quads a string becomes, on fonts the suite writes itself so it runs on any machine, and the refusals a malformed descriptor gets; the text is read as UTF-8 (S13), a malformed byte is U+FFFD by the maximal-subpart rule, held against a second statement of the rule on every edge string, with `SetByteWise(true)` for a single-byte caller |
| `test_clustergrid` | The froxel grid that lifted the eight-light cap: that a light lands in every cluster it reaches, and where the depth slices fall |
| `test_detmath` | The simulation's transcendental functions against a golden table any conforming platform must reproduce bit for bit |
| `test_draworder` | Explicit draw order for surfaces depth cannot separate: that a scene setting no key records in exactly the order it always did, and one that does is re-ordered by it. S15 adds the sorting layer and the y rank: a layer is the first key and overrules depth in the blended pass, the rank is descending with NaN last, the opaque early-out needs every layer, key and rank to be the default, and every permutation of one gather orders alike |
| `test_uilayer` | When the HUD is drawn rather than where: the order the coloured rectangles appear in ImGui's vertex buffer, with no device. And the screen overlay placed on the window (`renderer/WindowOverlay.hpp`): the renderer's callback, carrying a copy of its call, right after the picture's image and the backend's reset right after it, found after `Render` and only where placed, a later window's list after the game view's, and nothing placed where the backend offers no reset. S14 adds the toggle's box and tick, the radio disc, the slider's track, fill and handle where the value says (and from the bottom when vertical), a skin per state with the label over it, nine-slicing and the fallback, the focus ring's rectangle, thickness, corner radius and layer, and the pre-tick layout being computed only when something can own the pointer. |
| `test_uitext` | The UI's text (S13): the named font faces (`core/UIFonts.hpp`): a table read relative to its own folder and every way it can be wrong refused with its reason, faces built into an ImGui context with no backend from the fixture fonts of `tests/fixtures/ui` (a face of two files serves each script from the file that has it, the default font stays first, a new context is built afresh, a file that is not a font is said once, and the four things a font file starts with - TrueType, OpenType with CFF outlines, an old Mac TrueType and a collection - are let through while a web font and a file that starts like one and holds nothing are not; fifty-three files that are cut short or damaged are refused by name with the reason and never reach ImGui's loader, which counts them at its allocator, a file ImGui itself will not open is a log line and not an assertion, and defining a face again with the same files is no work), and a label, a button caption, a field and a stack row measured and drawn in the face they name |
| `test_userdata` | Where a game writes what belongs to the player (S20): the name sanitiser, a per-user directory that is absolute, exists afterwards and does not collide, the override (`--user-data`, `SUPERSONIC_USER_DATA`: the root is replaced, the name still appended, a relative one is an empty folder and never the real one) and the guard on a file name under it; and the user-file layer (`src/platform/UserFile.hpp`) by fault injection: a unique exclusive temp, a colliding name skipped, eight writers on one target, `fsync` counted, a read-only folder (as root by dropping to `nobody`, else NOT CHECKED), a full disk (`RLIMIT_FSIZE`), a directory where the file should be, a truncated, empty or zero-filled file recovered from `.bak` or moved aside, a file replaced under the read, and a CHILD killed mid-write with `SIGKILL` (the old file reads whole, the temp is never read, the next write succeeds). and (review pass) an open refused for a moment (`EACCES`, `EBUSY`, `EAGAIN`) retried and one that lasts answered `Unreadable`, a file too large left where it is (never moved, cut or replaced), the oldest of sixteen `.bad-N` the one moved aside first, a stale temp swept whichever way its clock was wrong, `AtomicFile` leaving none behind either, and the name guard's device names (`COM0`, `CON .txt`) and suffixes in any case, with a game called `Con` getting no folder. Skipped (exit 77) where a leg cannot be made; the POSIX guarantees only, the Windows ones are in `docs/planning/2026-12-19-s20-local-handoff.md` |
| `test_savegame` | The player's options as a file (S20, `core/PlayerSettings.hpp`): a table of damaged fields (a wrong type, a number that is not finite, a size past the range, half of a pair, a word that is no preset, 60 rows) each shown to drop THAT field with a warning naming its path while every other field of the same document is read; a document that is not an object or is over a mebibyte refused whole and leaving the settings untouched; every field, the extras and a newer build's unknown keys written back, and the second save the first save's bytes; what is written reads back without a warning (a value the reader would refuse is left out and named); `Load` merging over the caller's values, a missing file a first run, a refused primary moved aside and the `.bak` read; `Save` keeping a backup that is never a damaged primary; `Apply` against a stand-in window (an unlisted fullscreen mode falls back to the highest rate, then to `SetFullscreen(true)`), the render scale latch, the UI scale, a fake and a headless `AudioEngine` through `AudioVoiceControl::GroupByName`, and `ApplyToManifest`; the player's controls exported from, saved inside `settings.json` and imported over a real authored map, refused during a replay with the live bindings untouched; and the claim that none of it is state, with its limits: a run of `MainScene` under two user-data folders with different settings hashes the same, a recording made under one replays under the other, a recording that carries presses of an action replays to one hash under two players' bindings and under none, and the doors a setting does have into a run each change the hash or fail the replay (a layer that reads a setting into a transform, one that reads the UI scale as `widgets.uiScale` lets a script, a camera world at two window shapes whose recording carries the view, a parented world at two frame cadences, H1); and (review pass) a document with no member (`{}`) is refused, a document over a mebibyte is written without its layout and then not at all, a game's own keys and a section's unknown keys are capped, the volumes are limited as a merged set, a name is UTF-8 and a warning names it without a raw byte, and the file's point under a locale with a comma (NOT CHECKED, the suite Skipped, where none is installed); and the save slots (S20, `core/SaveGame.hpp`): a slot name that never leaves the folder (separators, `..`, drive letters, device names, control bytes, a name cut at 48 bytes), the envelope read back with everything it said and written twice as the same bytes with no clock in it, a table of 23 texts that are not whole slots (each refused with a reason and none loaded), a 100 MB file and a 5-million-value file refused before they are read or parsed, a Globals block that is skipped, empty or hostile, rotation to exactly N generations, a damaged primary that is not rotated over the good ones, a child process killed with `SIGKILL` at each of six steps of a write and every generation left whole or one place older, recovery of a damaged primary from the newest whole generation (the damaged file kept as `.bad-N`) and a MISSING primary that is not answered from a backup, a slot from a newer build refused and left where it is, a read-only folder and a held file as answers and not throws, migration hop by hop through an injected table (a gap, a refusing hop, a future version), `List` of a folder of hollow, truncated and hostile files and of a folder of 4,146 files (the cap and fifty more), `Delete` order, `Restore` as a Replace at the frame boundary (a persistent entity restored once, where a Switch restores it twice), a failed restore that destroys nothing, a recorded restore (`load 60 replace saves/slot.sav` and its checkpoints, the same slot reproducing, another slot diverging at the load's checkpoint, a restore at tick 30 caught at tick 60, a slot missing at replay) and a run that uses no slot recording the version 2 file it always did; and the measurement of what a slot does not bring back (a world with bodies that sleep, a script's counter and timer and a random stream: the restored run differs from the original from its first hash, no one of the four hidden facts put back by hand closes it, all four give the original's 61 hashes exactly) beside the case that holds what it does bring back bit for bit |
| `test_checkpoint` | Checkpoint saves (S20R, `SaveGame::SnapshotMode::Runtime`): a slot saved mid-run and restored into a fresh run, or into the world that wrote it, gives the same state hash at every tick and the same scene and runtime block at the end, over churned handles and pool order, sleep, a character, a platform, camera shake, a tween, a broken joint, contact memory, events, a world hold, collision exceptions, audio, an additive scene and a game's own state; a Gameplay slot of the same worlds is shown to differ; damaged blocks and saves that could not be restored are refused; the default envelope is pinned; every component type in the headers has a storage rule |
| `test_particles` | What an emitter is allowed to ask for: a scene's maxParticles is clamped to a ceiling rather than becoming a 200 GB allocation, and an ordinary emitter is left exactly as it asked. Also what an emitter THROWS: the same particles the second time it is played (the generator was a process-static that the first run advanced), whatever other emitters the scene has, at any frame rate (the k-th spawn's velocity is a stateless draw keyed by the run seed, the emitter's identity and k), the first eight pinned as float bit patterns computed in another language, that a Stop then Play restarts an emitter through the scene load in one registry, and that engine particles never touch the hash or make a random service. Also (X6, step 1) a default emitter pinned WHOLE through `ParticleSystem::Update`: a fingerprint of the pool's bits after 7, 31 and 60 updates at seven different frame deltas, the spawn count and the accumulator's bits, recorded from the code before X6 touched it, so every later step has to leave a default emitter's particles exactly where they were. And (X6, step 2) an emitter's `seed` (0 is the entity's own fountain, any other number is that fountain on any entity and under any run seed: its key, three velocities and the shape stream's draws pinned from `tools/random_ref.py`, and two emitters with one seed throwing one fountain), and that `PlayMode::Play` starts every emitter over (a previewed pool, spawn counter and play state do not reach Play, a resume from a pause keeps them) |
| `test_emitters` | What X6 added to an emitter (presentation only: the frame's delta, outside the hash, so nothing here may reach `StateHash` or the replay file): a PARENTED emitter's particles are born at the emitter's WORLD position (the chain composed as it is now, through a rotated and scaled grandparent; an unparented one exactly where its transform is, to the bit); the instance buffer's arithmetic for particles (`RenderSystem::ParticlesThatFit`); every shape's samples inside its volume or on its boundary with the shell on, each against a double-precision libm oracle and a uniformity check; the directions (Outward, Axis, Spread) and the emitter's world orientation turning the shape and the direction but never a Legacy velocity; a spawn as a pure function of its inputs; the accumulator surviving a negative, infinite or NaN rate; bursts spent exactly once however the frames fall (a thousand splittings), cycles, intervals and their caps, a loop's wrap, a non-looping run ending inside a frame; every play-control transition, Pause freezing motion, Stop letting live particles finish, Clear, a Burst waiting for a pause; prewarm, playOnAwake, `ResetRuntime`, and the Edit-mode `Preview`; and that none of those reaches the hash |
| `test_emitterui` | The editor's half of the emitter (X6, step 5): the Edit-mode preview the editor layer drives (`EmitterInspector::EmitterPreview`: an emitter nobody started is never stepped, a started one is stepped exactly as `Preview` steps it, a burst on an idle one is thrown without starting it, a change of selection or leaving Edit mode ends it, a stale or destroyed selection is forgotten, the hash does not move) and the inspector section pressed through a headless ImGui context (every shape against every direction against three burst lists draws without changing a field or unbalancing the ID stack; Emit Rate and Lifetime are dragged past the old 1..100 and 0.1..10 and down to 0; Add Burst, a row's trash can, Play, Pause, Stop, Burst and Clear do what they say) |
| `test_random` | The engine's random numbers, which are the same on every machine: SplitMix64 streams, their conversions (a float on the 2^-24 grid, never 1.0) and their ranges (an inclusive unbiased integer range over all of `int`, a closed float range, Fisher-Yates), pinned by golden tables that `tools/random_ref.py` generates in Python (sixteen outputs of four seeds, the stateless hash, the key of a named salted stream, every conversion at its edges, a 600,000-draw die, a thousand shuffles); and the service around them: streams independent and unaffected by creation order, a scene load (and so Stop then Play) restarts every stream from the root seed, a per-entity stream keyed by the entity's stable id (its slot when it has none, never its handle), a claimed seed that yields to a pinned one, is a no-op after the first draw and is kept apart from the root a game derives from it, a pin or a scene with no `Simulation` block that drops every stream, `Range` at its highest draw never past `hi`, the shipped `RandomWalk.scene` re-saving to its own bytes, and the bytes a save-game keeps |
| `test_hotreload` | What the script-plugin reloader does with a plugin that cannot work: tried once and then left alone until the file changes, not copied and re-opened every other frame. Also REAL plugin libraries built from the ABI header alone: a plugin of the last major refused with a message naming both versions, one with no minor export or a newer minor refused, one that fits loaded and its script run across the library boundary against the 64-bit context, and a refused rebuild leaving the running plugin alone. A plugin refused at launch is reported in the log once, because a packaged game has no panel to show a status in And `HotReloadEngine::LoadInPlace` (HU17, C6): a plugin opened from its own path runs its script and WRITES AND DELETES NOTHING (the folder listing, the plugin's size and time are the same after the engine is gone), is not reloaded by `Poll` however the file is replaced, leaves a plugin-origin script registered before it alone, is refused with the copying path's verdicts for a plugin of the old major, one without a minor, one built against a newer minor and a library that is not a plugin, counts a missing file as no attempt, and loads from a folder nobody can write in where the copying path cannot (the contrast is made only by an unprivileged process; as root it says NOT CHECKED and the suite ends SKIPPED, exit 77, which ctest lists as Skipped and never as a pass); and what it SAYS and GIVES BACK: a plugin that is not there said once as information, a file that is not a library at all an attempt with its error line, a refused plugin one error line and its library no longer mapped, a good one said with its count, a second call closing the first (nothing is left mapped when the engine is gone: asked of the process with `RTLD_NOLOAD`, `GetModuleHandleA` written and not run) |
| `test_log` | The engine log: bounded with a count of what it dropped (oldest first), a file sink that is flushed per line, can keep previous logs and cap the file, one console write per line even from four threads at once, the time and thread of an entry, the level spec read or refused and obeyed everywhere, and once or every Nth per call site; and the editor Console's rules (which entries it shows, how repeats collapse, what a row says) |
| `test_assert` | ENSURE, ASSERT and VERIFY (`core/Assert.hpp`) with assertions on and off in every tree: the value, one log line per site and a count per failure, four threads, the handler, a fatal failure aborting a child process, and the harness failing a suite on a failed ensure |
| `test_projectiles` | Fast projectiles (HP1, `core/ProjectileSystem.hpp`): the component written and read back to the bit (authored fields only) and its place in the state hash; a 400 m/s bullet stopped by a 2 cm wall that a rigid body tunnels, a shot fired within one step of a wall or inside it, ricochet with restitution, pierce counts, ties by stable id and not by creation order, owners and triggers, tile maps, pushes on dynamic bodies, lifetime, gravity and drag, and nothing at all without the component |
| `test_hitboxes` | Hit zones that follow a skeleton (HP7, `core/HitboxSystem.hpp`): the set written and read back to the bit, an unbounded list cut; the zones in the world at the joints of a rig and its clip, scaled and moved with their entity, and none for a frame-clocked animator, a switched-off entity or a joint the rig lacks; exact rays against a sphere, a capsule and a box; the order of a tie; the history of the last ticks; a projectile that reports the zone, the group and the multiplier and misses between zones; capsules generated from a skeleton; the debug view and the inspector; a headless run, a replay and a checkpoint mid-flight |
| `test_surfaces` | Surface types (HP14, `core/SurfaceId.hpp`): the id on a collider's physics material, carried by every ray, ray-all, overlap, shape cast and cast hook (tile maps and heightfields included) and by `SurfaceOf`, written to a scene only when it is not the default, hostile values included, and a surface changes no step (the state hash is the same with and without); both sides of a contact and of the speculative list, the events' `surface` (the other's; kept by a held tick, none on an Exit), a projectile hit's, and the Runtime checkpoint that writes it only when there is one; and the surface table (`core/SurfaceTable.hpp`): a file read whole or refused whole, its round trip, `Get` that never fails, the library's missing, broken and reloaded files, and a default path an export copies; and, in headless ImGui frames, the inspector's Surface combo, the table's Add, Save and Remove, a file dragged from the content browser onto each box, and the payload each file carries; a layer-filtered ray's surface, and the table's cue paths read by the cue library |
| `test_statebreakdown` | Desync diagnosis (HS17, `core/StateBreakdown.hpp`): pins of `StateHash::Compute` for a world that reaches every term, read before the fold was rewritten; the breakdown adds up to `Compute`; one change to one field of one entity is named exactly; the dump round trip and `diff`; the ring of recent ticks; the replay's hook and the dump it writes |
| `test_playeraim` | First-person aim (HP10, `core/PlayerAim.hpp`): the aim's forward vector, the spread cone and the recoil spring bit for bit against the tables of `tools/aim_ref.py`, the spring against its closed form, the wrap and pitch limits, and the cone holding every draw; the components' scene round trip, what the state hash sees of them and a Runtime slot bringing the recoil back; the tick's look from a fed tick input, the kick and its return, and the spread from the simulation stream (two draws whatever the angle); the camera feel drawn onto a copy (shake, kick, bob, rest bit for bit, out of the hash) and its scene keys; with controls that must fail |
| `test_platform` | What a desktop window answers about a screen it does not have: zero safe-area insets, every frame. Running a program (`src/platform/Process.hpp`): its lines on both streams, its exit code, a missing program, the folder it runs in, and a cancel ending everything it started; finding the script plugin's build from `CMakeCache.txt` and rebuilding it on a thread (`core/ScriptBuild.hpp`) |
| `test_worldshapes` | The world-space shape buffer's tessellation and accumulation: the primitives (circle, rectangle, box, and the sphere, capsule, oriented box, arc, arrow and cross a physics debug view needs, each held to the geometry it claims), the two lists (depth-tested, and overlay for the pipeline with the depth test off) sharing one ceiling with whole-shape dropping across both, `Append`, and `Clear()` resetting the drop count; the pixels need a device and are `test_gpupass`'s (a line behind an opaque quad, and behind a blended one) |
| `test_debugdraw` | The physics debug view (`core/DebugDraw.hpp`) held to the solver: the depth-tested and the overlay shape pipelines come from one options function and are equal in everything but the depth test, for both scene sets, and the renderer builds both from it (read as text, so a merge cannot put the hand-built block back); a rotated, scaled, parented and offset box (all six faces), a sphere under a non-uniform scale (six points), two capsules (the larger lateral scale either way round; both caps and a side of each), a hull from `monument.gltf` (its six extreme vertices) and a heightfield with ONE uniform scale are each drawn where a probe 0.01 outside touches nothing in a real `PhysicsSystem::Update` and one 0.01 inside touches; a heightfield's four edges (under a uniform scale, and the largest axis under (1, 2, 3)) and the height above its drawn vertex on gentle ground, so that a drawing at the wrong scale is wrong where the solver can say so; an entity with two colliders draws only the one that collides; the class colours; joint anchors coinciding after 120 settled steps, a hinge's arc ending at its limits and its spoke at `Joints::HingeAngle`, and the same for a hinge between two bodies with a connected body rotated and scaled differently from the first (the anchor through each end's own basis, the reference direction turning with its own body), a Distance joint's strain; a contact as an arrow from the centre of the overlap of the two colliders' bounds along its normal on every axis, for a box, a ball, a capsule, a hull and a heightfield, a pair whose bounds do not meet at the point between them, a trigger's in the trigger colour, and a contact whose partner was destroyed or whose handle was recycled drawing nothing while the others still do; the held last-tick list (replaced, not appended, cleared on Stop and on a load, and fed by the app on every tick whatever the switch says, read as text) and the 30 Hz smoke scene reporting a contact on every tick; the view off drawing nothing, 1000 boxes drawing 12,000 lines, a heightfield inside its line budget, the buffer keeping whole shapes, a hull and a heightfield included, at its ceiling; the ground plane (no entity, no contact) not drawn, as the docs say; 120 steps with the emitter running leaving the state hash and every body's bits exactly as without it; and the `[DebugDraw]` block's text |
| `test_collideredit` | The editor's Collider tool (card S22b) without needing a window: the world description of a box, a sphere and a capsule under rotation, non-uniform scale and parenting (`core/ColliderGeometry.hpp`); the handles on it (faces, a 2D view's corners, a radius, a capsule's two ends), dropped when their axis points along the view, when they are behind the camera or when the axis has no length; a face drag moves ONE face by the distance the mouse moved and the opposite face stays within 1e-4, through a perspective and an orthographic camera, a sphere's radius follows the solver's largest-column rule and starts where it was grabbed, a capsule's height is the TOTAL and its other cap stays put, its radius is measured across the view, a drag whose ray is parallel to the axis writes nothing and makes no NaN, a clamp at 0.01 moves the centre by what the size did, a snap rounds the distance, a drag after the collider changed kind writes nothing; the projection (the round trip with `Raycast::ScreenPointToRay`, and a segment clipped at the camera, from either end, where a point behind the eye would mirror) and the rectangle clip; Fit to mesh bounds (a Quad's zero depth, the 2D view leaving the depth alone) and Reset center; the outline's line counts; sixty `ApplyDrag` calls and one `EditHistory` step restoring the size and centre to the bit; THE CLAIM that the outline is the shape the solver collides with (every vertex of the outline of a box, a sphere and a capsule, solid and as a trigger, over random transforms and parents, is on the described surface, and a trigger probe 0.01 outside it touches nothing in a real `PhysicsSystem::Update` and one 0.01 inside touches), and that this tool's outline and the debug view's lie on one surface. The second half drives `editor/ColliderGizmo.cpp` through a headless ImGui context: the colours of what is drawn (Good, Warn, TextDim, a shadowed collider dimmed), nothing off the viewport or mirrored with the camera inside a trigger, a handle lit and owning the pointer on hover and not when a panel has it, a drag through ImGui's events, Ctrl rounding to 0.25, a drag ended by a new selection or Play or a deleted entity, one step on the real undo stack; and `editor/ViewportTool.hpp`'s decisions (the keys, whether a click picks, what a pick may look at) |
| `test_speed` | What the simulation did, counted, never timed. `SimCounts` (`src/core/SimCounts.hpp`), a context object the physics step, the transform pass, animation, particles and scripts fill only when somebody put one there: a hand-counted scene gives the counts a hand count gives (colliders by kind, broad-phase pairs, contact points, a joint, a trigger overlap), a step with nothing to solve and a step of zero delta report what they knew and nothing, gauges assign while flows sum and `Reset` clears, nothing is written when nobody asked and 120 steps leave the same bits in every body either way. And the report text of a `--frames` run, which is pure now (`src/core/RunReport.hpp`): the `[Profiler]` and `[Counts]` wording and the rule that leaves out a row that was zero all run, the new `Dropped draws` row, the `[Sim]` block and the `[Gpu]` block, each held against a literal string; the GPU timestamp ticks masked to the counter's valid bits (a wrapped 36-bit counter gives the small difference), and the ring that says which query slot holds which frame, never twice and never an unwritten one. And the four speed scenes (`tests/SpeedScenes.hpp`: 10,000 cubes, 1,000 physics bodies in settling stacks, 300 animated characters, a 2D level of 2,048 lit sprites with 48 lights and 64 shadow strips), each stepped for its own number of frames with no Vulkan and held to the exact `SimCounts` in `tools/speed/counts.json` (and to what each scene is for: a palette that fits, no light or strip dropped, some stacks asleep and most not), the comparator proved able to fail by moving every number of the cpu section, as a run writes it, by one (each failure naming the scene, the field and the file's number exactly), the scene builders held to a draw order the source names (GCC and Clang evaluate an argument list in opposite orders, so a layout that took two random numbers in one expression differed between them), the ten-material variant of the cubes held to its claim, and in an optimised build without a sanitizer an allocation ceiling per system keyed by toolchain (after the counter itself is shown able to see: it must rise across an allocation made on purpose and have seen the physics step's own); it prints its own wall time and skips the heavy scenes, saying so, in a build without `NDEBUG`. `tools/speed.py` and `tools/check.sh speed` run the same scenes in the engine ([AGENTS.md](AGENTS.md))|
| `test_simdriver` | The characterisation of the OLD tick loop that HU17 moves out of `SupersonicApp::Run` (created before any `src/` change; the driver's own cases joined it in C3, and the later stages' join them). `LegacyFrame`, a frozen verbatim transcription of the old frame (the input discard, `SyncScene`, the pacer and the twenty steps of the tick, both of its `break`s, the stall guard, `InterpolationSystem::Apply`, the layers' `OnUpdate`, both transform passes, the scene-load apply and the click discard, with `stepRecording` and the recording's final checkpoint), acting on its own copies, which reproduces by itself what the REAL app recorded: MainScene's four pinned checkpoints (H6, unit form), the parented world at one tick a frame and at two to three (K9, K10: the same tick hashes differently at the two cadences, finding H1, pinned and not repaired) and the interpolated worlds (K11a, K11b, K12: the final checkpoint of an interpolated world is a hash of the drawn pose, H3); the `RefreshingFrame` control, a variant that refreshes the world matrices before every tick, which must differ from it on the parented world at both frame cadences and agree on MainScene, or the world is blind and the case fails; its replay half (K15's replay run past its end, K18a's and K18b's rewritten checkpoints with only the first divergence kept, the last checkpoint's, K16a's H7), its scene-load half (K22: a load asked on the first of two owed ticks) and its stall guard (a replay of 120 ticks paused at tick 40: "stalled at tick 40"), each against the real app's values, with its header saying which transcribed lines no world of the suite reaches; `LegacyFrameDelta`, the frame-delta arithmetic of `Run` copied verbatim, which `ComputeFrameDelta` (`core/FrameTiming.hpp`, C2) is held to bit for bit in all three fields over 10,000 generated frames (four clocks that have run for 0 s, about two minutes, an hour and a million seconds, free-running and at the two fixed steps 1/60 and 0.04) and in the corners the stream reaches by chance (the clamp's boundary, a NaN or negative step, a clock that went backwards); the two corpus fixtures (`tests/smoke/driver_parented.scene`: a parent away from the origin, rotated and moved every tick by `OscillatorScript`, a static child collider under it, a ball that starts in contact with the child's tilted top so that the matrix the first tick reads decides whether it is touching, a live model matrix that differs between tick 1 and tick 2 of a 0.04 frame; `driver_hull.scene`: a ball onto a static glTF hull loaded inside a tick) each failing by name unless it holds what it claims and the ball touches what it is for; and SOURCE-TEXT cases (spelling and order, never meaning, edited by every commit that moves a statement) on what `Run` hands its phases (`Run`'s one call of `ComputeFrameDelta` and the one `rawDelta` that the perf sample and the limiter's work seconds both read, the input discard's expression, the pacer's `BeginFrame`, the stall guard's `--frames`, the click discard's expression, the three constants the transcription copies, two of them read from `core/SimulationClock.hpp` since C1 and the third from `core/FrameTiming.hpp` since C2) and on the order of the twenty-six markers of `SimulationDriver::Simulate` (the tick's twenty steps with `input-latch` counted as its two statements, and the frame's five around them) and of the eighteen phase calls of `Run` around its one call of it (twenty-one until C4 lifted three into the driver), two transform passes and one `Apply`. THE DRIVER (C3, `core/SimulationDriver.hpp`: the tick, moved out of `Run`): `SimulationDriver::Simulate` is held to the frozen `LegacyFrame` world by world, each run once through the transcription and once through the driver in the frame `Run` has around it, and compared in everything observable (the trace layer's `T` and `F` lines, a clock probe's columns, the owners' state after every frame, the recording written byte for byte, the replay's verdict): MainScene at one, one and a half and two ticks a frame and at 0.04 and 0.10, the parented world and the interpolated ones (H1, H3, H1 x H3), a hit-stop, a counted and an indefinite hold, a paused game, time scales of 2, 0.5 and 0, a 20 Hz, a 30 Hz and a 9 Hz tick (the 30 Hz scene holds a contact on every tick, so it is also run in edit mode and with a load asked for), a layer that edits the tick length, a clock step of 0 and a 240 Hz tick, a scene that opts in to sorted contact exits and one that switches them off, a frame handed what the clamp threw away, the editor's Step on a paused game (at a frame as long as the tick and at 144 Hz) and its edit mode, a hull collider loaded inside a tick, a scene load asked for by a tick, a replay past its end, rewritten checkpoints, H7, a replay at another cadence and the stall guard; the driver alone reproduces the six pins the real app recorded (K1, K9, K10, K11a, K11b, K12); and one case each for what only a driver can show: the tick's steps in the app's order (physics and the sprite flipbooks before the layer, the tracker as of the previous tick for a layer and as of this one for a script, an event reaching the next tick, a script's destroy applied inside the tick, the queue closed after it), the input latches (an edge reaches one tick, a frame with no tick keeps it for the next, recorded in the tick that read it and handed back to the same one, nothing standing for `OnUpdate` after a replayed tick), a scene replaced before the first tick, the tracker seeing one tick's contacts however many a frame ran, a held tick telling the tracker nothing started and nothing stopped (an Enter, a Stay and an Exit each delivered once whatever holds there are), the scene's choice of exit order reaching the tracker on every tick, a replay that runs out abandoning the tick, a load asked for by a tick ending the frame's ticks, the tick length read once a frame, the tick length deciding the solver's steps (a 240 Hz tick runs one, a 20 Hz tick three, a step that is not above zero falls back to the default), the parent matrix the physics reads (H1), the paused flag of a frame whose block did not run, the stall guard to the frame, the sinks fed on every tick and not by a held one (the flipbooks stand still through a hold too), and nothing read before it is written (the driver and the session built in storage filled with 0xA5 and with 0x00). THE FRAME'S OTHER PHASES (C4): `PreSimulate`, `Interpolate`, `UpdateLayers`, `ResolveWorldTransforms`, `ApplyPendingSceneLoad` and `CloseFrameInput` are the driver's, each lifted out of `Run` at the statement where it stood, and the suite's `appFrame` is `Run`'s wiring around them (one call per phase, with the editor's gates and edit-mode clears) for the worlds that need an editor operand; the equal-run worlds gain four click worlds (a click made after the ticks is kept, dropped while the game is paused, dropped when a menu resumed the game in the frame it paused it, and dropped when a Stop was requested between the tick and the click discard) and the frame state gains the pending clicks; and one case each for what a phase does: the discard (an edge made while nothing was going to consume it is not handed to the first tick, and is when nothing discarded it), a scene replaced last frame announced before the first tick (and `Simulate` alone announcing nothing), a scene load (nothing pending does nothing; a load that worked clears the tracker and the held list, calls the hook once with the result and only then resets the pacer; a failed one keeps both, still calls the hook and still resets the pacer; the load's message logged at its level in the app's category; a new scene; a hook that is read when it is CALLED, so an editor layer made after the driver is still told), the click discard and the tracker's republish (each operand, the state the frame began with, an Enter), the layers' `OnUpdate` handed the frame's delta, two transform passes a frame and a loaded scene's cache by the end of its frame, H3 (the hash taken in a tick is the plain world's, the hash after the frame is of the drawn pose) and H1 x H3 (a child under an interpolated parent reads the drawn pose of the last frame, and its ball ends up elsewhere). RUNFRAME (C4, the headless composite, `SimulationDriver::RunFrame`): 53 of the 62 equal-run worlds are run through it as well, against the same frozen transcription (a replay world against the transcription run with nobody watching, which is what RunFrame says); the 9 that vary an editor operand it fixes (a frame handed clamped time, the editor's Step, a Stop between the tick and the click discard, edit mode, live input staged between frames) go through `appFrame` only; the cases about the frame's order (the announcement before the first tick, two transform passes and a loaded scene's cache, H3, H1 x H3) run through both frames; the virtual view is published after the first transform pass and before the load (tick 1 of frame 1 sees none, the camera of a scene loaded in a frame has its authored aspect until the next frame) and nothing is published for a driver whose view was never set; `PublishVirtualViewport` makes the editor's two writes; RunFrame feeds the devices the rest snapshot, drops what a paused game will not consume and keeps what a running one will, republishes the tracker's pointer only after the load, and feeds a delta that is NaN, infinite or negative as a frame of 0 seconds (logged once; a long finite one is fed whole, for the pacer to cap), each beside a control handed 0, to the bit; and a SOURCE-TEXT case requires the phase calls of `Run` and of `RunFrame` equal, modulo the omissions the contract lists (the ten that are statements of `Run`, the sprite uv apply among them, each checked to be in `Run` and not in `RunFrame`, and `UIInput::Update`, which the editor's `BuildUI` calls, checked absent from `RunFrame` and present in the UI pass), printing both lists when they differ, and reads the brace depth of every phase call (in `Run`, `Simulate`, `Interpolate` and `UpdateLayers` stand inside the editor's two gates and the other five outside them, so edit mode, an editor Pause and a scrub still make the load, the click discard and both transform passes; in `RunFrame` every call stands at the top of its body), with a second case on the operands RunFrame hands each phase. THE SHARED STARTUP (C5: `SimulationDriver::PublishContext`, `LoadStartupWorld` in `core/StartupWorld.hpp` and `ScriptPluginPath` in `core/ScriptPluginPath.hpp`, moved word for word out of the app's constructor): every one of the 62 equal-run worlds now STARTS through `PublishContext` and `LoadStartupWorld`, the app's own text, and is held to the oracle's hand-written start (`Scenario::start`, untouched); and one case each for what only these functions can show: `PublishContext` publishes the tracker and the scene manager and nothing else, the frame's close republishes the tracker alone and never the manager, `LoadStartupWorld` returns what the load and `Play` returned (a game with no scene, MainScene and the parented world at checkpoint 0 of the pin the unmodified app recorded with Stop restoring that world, the control that ids attached after the load give another hash, a scene that is not there with the start carrying on to Play, Play's own answer, both pointers still published after the load), `ScriptPluginPath` (beside the executable, then Release before Debug under the working directory, then the bare name: two checks in every tree, its working-directory legs run only where no plugin is beside the test binary and print NOT CHECKED where one is), and a SOURCE-TEXT case on the constructor (its calls in the app's order, `LoadStartupWorld` a statement whose answer nothing reads, none of the moved statements left in `SupersonicApp.cpp`, and the moved texts in their new files, statement by statement). It needs no device, no window and no Vulkan loader (`readelf` shows none) And the headless host (HU17, C6), in process with no window and no device: the four pinned recordings reproduced by `RunHeadless` (MainScene always, the three that run the sample plugin where one sits beside the test), both corrupted-checkpoint controls (the last checkpoint, and tick 60 with 120 behind it), the top of the loop (a replay with no `--frames` ends at frame 180 and not 181), the interpolated worlds recorded headless holding the checkpoints the windowed app recorded for K11a and K11b and H7 pinned (the same recording run to `--frames 240` diverges at its final checkpoint), a `--frames` prefix, every refusal (exit 2, one `[Headless]` line, no result line), the input away and the window unfocused, the context contract (the two pointers present, every renderer pointer absent), the virtual view, the same world twice in a process, a second host with the same bindings sharing them and one with others refused before it touches `Input` (and `RunHeadless` beside a live host the same), two peers fed by queues taking turns by frame under three schedules with each trail the solo run's and a swap control that must differ (MainScene, and SignalDemo's events and group), a pressed key shown to reach no host's tick, a host refused or failed beside a live one taking nothing of its plugin world, the quit latch and the plugin's scripts as measured limits (the host that loaded the plugin takes them when it goes), what a refused tick has already latched as a measured limit, and `FeedTick` as the one place a tick is fed (source text), exceptions from `OnAttach` and from a tick, `short`, `stalled`, `RunFrames` and `RunUntil` against the quit latch, the script ABI's animation block absent (with the animation system's sync as the control), a hull collider loaded with no job pool and with four workers (one dispatch group: it holds that the load works, and `test_meshgen` holds that a pool changes no tangent byte), the plugin written beside nothing (the two plugin cases need `GameScripts` beside the test binary, which the build copies there: without it they say NOT CHECKED and the suite ends SKIPPED, exit 77, never a pass), the layers detaching while the world is still whole, a layer whose `OnDetach` throws (exit 2, `fatal`, no result line, and no `std::terminate`), a disabled script nobody registered (not refused: the app is silent about it), a step the parser would refuse (refused by the host), a quit latched before the run (it ends it `short`: `RunHeadless` resets nothing), a game manifest starting its own scene (the asset root anchored once and said once), a recording that cannot be written when the run ends (exit 2, no result line), and the default input bindings present after the constructor; and source-text cases for the host's constructor order and absences, its destructor, `PushLayer`, its member order, `RunHeadless`'s loop and handler order, the app's refusal as its constructor's first statement, and the end-of-replay rule's one site. Also that the scene's solver rate (`StepHz`) splits the tick into the solver steps the settings say, in the driver and in the headless host, bit for bit against a registry stepped by the solver alone; since S1 a layer reads this tick's contact events (the tracker stands above the layers), held by one named exception to the frozen oracle that compares the tracker column of the trace one tick earlier, by a load asked for on a tick with a pair touching (the layer that asks reads that tick's events and the new scene's first tick reads none of the old scene's), and by a world whose state hash reads every field of every contact event, run at four frame steps through both frames and pinned (recorded with GCC and Clang); the approach memory's window is a time, so the driver tells the tracker the tick's length. S14 adds the `UI_VALUE_CHANGED` event delivered the tick after the change (and to a replay on the same ticks), the emit statement's place in the driver's source, and the app's six hot-reload watches of a skin, a toggle and a slider's pictures S18: the tween step runs once a tick after the flipbooks and before the layers and stands still in a held tick, the tick's sprite events are this tick's and a held tick has none, and the tween step sits inside the sprites block (held in the driver's text).. S19 step 2: the tick's `clock` step counts the run's tick beside the scene's and the input phase, the stall guard and the host's tick count read the run's (source-text markers, and the 8f table with them), `ApplyPendingSceneLoad` tells the recording session of a load that succeeded, and a two-scene run (MainScene, then a layer's request opens another at run tick 40) is recorded and replayed headless through the real driver: version 3 with its `load` line, checkpoints at 0, 60 and 100, a corrupted one after the load caught at its tick, a world that never loads or loads ten ticks early diverging at the load in words, and a `--frames` prefix that ends before or after the load reproducing, and a prepared level (X4, step 5): the same load recorded with the decode cache off, inline, on two workers with decoders that sleep and with decoders that fail is the same recording byte for byte, a replay in each mode and a replay of the control across the modes reproduce, and a layer that asks `Progress` and `IsPrepared` from inside a tick is never told a number. S26 round 2's review pass: a real host fed by a `QueuedInputProvider` through six stall histories (refused ticks, frames of other lengths, bursts) hashes every tick of `MainScene` exactly as the unstalled run does, while the two limits lockstep has are measured and held as such: H1 (`driver_parented` gives another trail in 6 of 6 histories) and H3 (an interpolated world's hash after the last frame differs) |
| `test_fixturescenes` | The fixture catalogue (`tests/fixtures/fixtures.json`) on the CPU, no device: each of the twelve fixture scenes loads and holds what its `covers` tags claim (a spot that casts, a lone sun that does not, a flat environment file that exists, a probe with an object inside and one outside, a cut-out whose texture has texels on both sides of the cutoff, a skinned Animator naming a real clip, a 2D light that reaches a lit sprite, a DisplayEncoded scene, a crowd of more joint matrices than the palette once held, units the camera's distance puts at three levels of detail, a blended ring with the ground bias on a layer below zero under another blended pane) and LOSES the claim when the feature is taken out of the scene, so a predicate that cannot fail is caught; no fixture has a body, a script or an emitter; AllPasses and MainScene satisfy none of the tags that mark the gap the fixtures close; at least one baseline is committed (a checkout that lost them fails, it does not pass having compared nothing) and the committed baselines name exactly the catalogue's entries at its frames and window. The pictures themselves are `tools/fixtures.py`'s and need a device |
| `test_gpupass` | What the engine's own passes put in an image, read back through `tests/GpuHarness.hpp` and `tests/FrameHarness.hpp` and held against a CPU oracle within a stated tolerance, never against a recorded picture (Skipped, exit 77, without a device): the image-diff helper telling equal images, a one-byte change and a larger step apart, and seeing a NaN or an infinity in a float image as an infinite difference (it once reported an image of nothing but NaN as identical to zeros); half floats decoded exactly; an R8 image reading back what it was cleared to; a depth-only pass through the shadow shaders into D32 against the analytic perspective depth within 1e-5, in both draw orders; the HDR scene image reading 3.0 where 3.0 was drawn, at one sample and at four, and having no transfer-src usage until `VulkanOffscreen::SetSceneReadable` asks (at both places the image is made); the picture the right way up; the screen overlay at alpha 0.47 over mid grey and near black landing at the display-space blend within 1/255; a world-shape line in the overlay list showing through an opaque quad in front of it, the same line in the depth-tested list hidden by it, both drawn where nothing is in front, and the depth-tested line behind a BLENDED quad not hidden (a blended draw writes no depth); a reset of the harness's scene putting back every context entry the renderer reads (the scene's look and environment, the runtime-only 2D light state), and the harness leaving no pipeline-cache file in the temp directory once it is destroyed; the 2D light shader against `Light2D::Contribution` and `SpecularContribution` at nine points, over a flat and a tilted normal map, a highlight, a range that leaves some points beyond it and a layer the lamp does not share, with a 30% dimmer oracle shown to be seen; a code-built `Light2DShadowsComponent` and `Light2DShadowMask` against `Light2D::ShadowKeep` for a sprite that takes shadows and one that does not; `ScreenCapture::ReadRgba` against `WritePng` (the alpha forced to 255 there and left alone here); the renderer's GPU pass timers through the real `DrawFrame` (off until asked and then no query pool, the first two frames reading nothing, every later read finite, not negative, with the total the sum of the five zones and the frame numbers consecutive and two behind; the values are software time and mean nothing about a GPU); the capture labels (a labelled frame draws the same pixels as an unlabelled one, and every region is closed when it should be, counted through the label functions because the validation layers do not call an unclosed region an error); and the validation layers' error count, which says when it is vacuous. And S9: a present preference rebuilds the swapchain once and a request equal to what is in force costs nothing (each preference builds what the pure rule chooses from this surface's modes), both world-shape pipelines still draw on the rebuilt swapchain; a cursor mode written behind the engine's back is found, counted and put back; and the real ImGui backend on the fixture's window writes Normal over a Hidden pointer within one frame unless the engine owns the shape. And the post chain (S21): `BloomPass` driven on a known RGBA16F image, what it writes held to the CPU twin for a ramp in the two linear encodings at exposure 1.0 and 1.1, `DisplayEncoded` levels exact at exposure 1.0 and in 5/6/5, a flat 4.0 that blooms, and a flat 1.0 at the threshold, where only the knee keeps anything, held to one level (each with a control that must differ); which passes a frame records, held to the plan (the composite alone for a `DisplayEncoded` scene and for a bloom of exactly zero, where the picture would not show a pass too many); and at four samples an edge through a pixel's middle resolved before the tone map (155, not the 93 of tone mapping each sample). |
| `test_device` | The renderer's device-facing code on a real Vulkan device (a GPU, or lavapipe under Xvfb; Skipped, exit 77, without one): texture uploads read back from the GPU, the mip chain, a replace that must keep its size and slot, a mesh replace that keeps its id, a host-visible mesh (`MeshResidency::HostVisible`) uploaded and replaced without one queue drain, into fresh buffers whose mapping holds the bytes, with the old ones queued for the deferred destroy (and the default path's four drains as the negative control), the pipeline cache saved and reloaded, the deferred-destroy queue freeing in order, and the screen overlay's pipeline built with the full scene set and with the compact one on this device, each answering the choice it was asked, and the capture labels' request (`VK_EXT_debug_utils` asked for only when asked, or wanted by the validation layers, and offered by the loader; its four functions found on an instance that has it and none on one that has not; a scope over no functions opening nothing). Run four ways by `tools/check.sh validation` (the default, an instance made for Vulkan 1.0, the compact scene set, and synchronization validation), the first three asserted to have taken effect, with the check that the settings' own test can tell one that did not; `VulkanBuffer::UploadData` with an offset writing exactly where it was asked and refusing a range past the end (including a size that would wrap) without writing any of it; and, only when `SUPERSONIC_TEST_SYNC_HAZARD=1`, instead of the rest, the control for the synchronization-validation leg: one deliberate write-after-write hazard, which the layer must report with `VK_LAYER_VALIDATE_SYNC=1` and which the same run without it must fail for not reporting. S31: a file edited on disk read again after the watcher's invalidation, on real files: a PNG by its size, an OBJ by its index count (each answering the cached entry until `Invalidate` is called with the key the watcher's callback uses, and the edited file after), and a Radiance file through the real renderer (the sky is the environment: an edit alone leaves the picture red, `VulkanRenderer::InvalidateEnvironment` makes the next frame blue and logs how long the convolution took, and a further edit with no invalidation is not read; on the compact scene set, which draws no sky, the three colour checks are not made and the renderer's answers and the timing line still are); and (X4, step 3) a picture and a model prefetched on workers are installed as the ones read on the main thread are (the same size, the same sections, the same log line, the entry the one the registry took), a decode that failed on the worker is the registry's own failure, a decode of bytes edited since is dropped by the invalidate, and `PrewarmStep` uploads in the fixed order and stops at its budget; and (review pass) a prefetched picture the device refuses (16385 pixels wide) is left to the consumer's own `Acquire` through the app's installer, `TextureRegistry::Prewarm`, so a normal map gets its flat normal, with the one log line, as with the cache off; on lavapipe an upload is a CPU copy, so what is checked is counts and equality, never a hitch; and (S25, step 4) a heightmap terrain through the real `MeshRegistry` and `RenderSystem::SyncResources`: a mesh of its own under the key the system names (not the cube a primitive the registry has never heard of would draw), its bounds, a settled frame costing nothing, a new scale replacing the mesh behind its id, and an entity handed back to what it draws without a terrain when its primitive changes, its `MeshComponent` is removed (the last terrain in the world included) or its collider is (S21 A2) The environment loaded in a job: the first load leaves the scene lit as without it, then draws byte for byte what the synchronous load draws; a superseded, edited, cancelled or unclaimed load is never adopted; a probe is placed only with cubes of its own file; a destroyed renderer cancels its job; a job that throws is recorded once; the disk cache is written for an adopted result only (a bake that finished and was superseded before a frame applied it writes nothing) and read back to the same picture. |
| `test_spline` | Curves and paths (HU8). The four curve types measured with 32 chords a segment against analytic lengths (a line, a parabola written as a Bezier) with a one-chord control, distance against parameter on a bunched curve, tangents, the closest point and its tie rule, degenerate input (no segment, equal points, zero-length stretches, overflow, the point cap), the point layouts, the same bits from four threads, and golden samples made by `tools/spline_ref.py` (a moved bit fails). The components: the scene round trip to the bit, hostile files, undo, a load that renumbers the rail. The follower: once, loop (with the jump across an open seam) and ping-pong, its golden steps, path priority, the rail in the world, facing, kinematic bodies and dynamic ones, order independence, the demo scene (`tests/smoke/splines.scene`) with a crate carried by a lift, a replay (and a changed scene that diverges at the second checkpoint), a Runtime save mid-walk, and what the hash folds. A navigation route (`NavSystem::FindRoute`) walked to its end by `FollowRoute`. The editor's arithmetic: the handles of each curve type, picking and dragging them through a camera (a tangent by three times the drag, a click writing nothing, a snapped drag, a rail in a turned parent), adding and removing points, the outline, and the tool keys |
| `test_camerarig3d` | 3D camera rigs (HU18). The DetMath camera basis against `CameraComponent::updateCameraVectors` and `PlayerAim`, the look-at angles, pose blending (yaw the short way, with the straight way as the control), the edge pan and the bounds; the scene round trip of every field, the modes' words, a hostile file, the entity references a level switch keeps, and what the state hash folds. The tick: follow and its takeovers, priority, ties, blends tick by tick against hand weights, cuts, trauma and what ends it, an unrigged camera's bits (at an angle where libm and DetMath differ), a world hold, orbit and strategy input fed as a replay feeds it, edge pan and bounds, pointer confinement, first person beside HP10's aim, the rail, the push-in (a wall, easing back, triggers and layers, leaving the floor), the drawn shake and the pointer ray. The inspector (a headless frame changes nothing untouched), Add Component and undo, the demo scene, a replay (and two changed scenes that diverge at tick 60) and a Runtime save in the middle of a blend |
| `test_navagent` | Agents that move (HS5, `core/Steering.hpp`, `core/NavAgentSystem.hpp`): the pure steering functions; the component in scene, hash and runtime checkpoint; acceleration, turning, walls, corners, size classes, terrain, paths, flow fields, a crowd of 200 settling round one point and units that give up; three pinned traces, a 20,000-tick run twice, 20 against 60 Hz, a replay, and the inspector |
| `test_crowd` | Local avoidance and the crowd store (HS6, `core/CrowdAvoidance.hpp`): the half-plane of a pair against a reference made from angles, the no-collision theorem, the linear program against an enumeration of every candidate, the half-planes of a grid's walls; the store against a brute force of the neighbours and a solve done by hand, the same bits with no pool, one worker and three, 100,000 ticks twice, and `NavAgentSystem` with a crowd (passing, a crowd to one point, an idle unit making way, a gap in a wall), a pinned 500-unit run at three pool sizes and a replay recorded with no pool and played on one |
| `test_localisation` | Text in the player's language (HU4): the language tag rules and the system query, the CLDR plural categories of the eleven languages at their boundary numbers, the string tables (fallback chain, placeholders, plural strings, a missing key logged once per language, wrong tables refused whole), pseudo-localisation, the scene keys and arguments, what the canvas draws and lays out from them in a headless ImGui, the missing-key checker on planted tables, and a recorded run that replays identically while a layer switches language and pseudo mid-run (with a control that must diverge) |
| `test_textlayout` | What the canvas does with a label's characters (HU5): a label that needs no layout (no right-to-left or Arabic letter, no CJK to wrap, no overflow or line limit, start alignment) is drawn by the same ImGui calls as before, vertex for vertex, held against those calls written out in the test (with a control that a one-pixel shift and a changed digit are seen); wrapping with kinsoku, the line limit, ellipsis, shrink, alignment and which labels take the layout; what the canvas draws, measures and saves for Arabic, Japanese and cut text; and the right-to-left settings and the mirrored canvas (drawing, clicks, sliders, navigation, Stop), in a headless ImGui over the two fixture faces |
| `test_textshaping` | What happens to a label's characters before they are drawn (HU5, `core/TextShaping.hpp`): UTF-8 in and out with every malformed case, the joining types, the Arabic presentation forms and lam-alef (harakat, ZWJ, ZWNJ, a face that lacks a form), the simplified bidirectional order (hand cases, brackets, marks and the hyphen option), and, where `libfribidi.so.0` is installed (loaded at run time, never linked), the character tables compared over every code point and the shaping and the order over seeded random text, with a control each that a difference is seen (without the library those cases are NOT CHECKED and the suite is Skipped) |
| `test_animgraph` | Animation graphs (HP13, `core/AnimationGraph.hpp`): the `.animgraph` asset and its faults by line (syntax, unknown and repeated keys, unknown names, masks on the base layer, unordered blend points), the digest of what a graph says, and a reload that fails keeping the graph that loaded; the blend weights against closed forms, masked layers bit-equal to the base on unmasked joints, additive layers, the state machine (conditions, exit time, triggers, order, no interruption, events), the component saved with its scene and posed on the frame clock, and on the tick stepped, drawn between ticks, asked for joints, hashed (only there), replayed and resumed mid-fade from a Runtime slot; the Inspector's lists and the smoke scene |
| `test_rootmotion` | Root motion (HP6, `core/RootMotion.hpp`): the baked clip's metres per lap and degrees per lap (a turn of more than half a turn unwrapped), the loop wrap and a clip played backwards, a quarter turn a lap walking a square, the body and the pose in place putting the root where the clip did (also a Z-up armature), height left in the pose unless asked; the component moving a body on the tick (a character stopped by a wall and falling off a ledge), the picture and the joint queries posing the same root, the hash, a checkpoint mid-fall and a headless replay |
| `test_ik` | Inverse kinematics on a pose (HP6, `core/InverseKinematics.hpp`): the two-bone limb against analytic targets (also under a Z-up armature at a hundredth and a mirrored one), targets out of reach and at the shoulder, a straight arm, the pole, weight, look-at and aim with their clamps; the `IK` and `FootIK` components on a drawn pose (targets, steps, pits, slopes), and a run whose state hash is the same with and without them |
| `test_compound` | Compound colliders (HP12, `core/CompoundCollider.hpp`): the mass, centre and inertia of several boxes, spheres and capsules against the hand formulas and against the one box two halves make, the parallel-axis term, a part placed by its own rotation, the codec and the 32-part cap, a single collider beside a compound winning; the solver's one body of several parts, the part index of contacts and queries |
| `test_ragdoll` | Ragdolls (HP8, `core/Ragdoll.hpp`) and their cone-twist joint: swing and twist angles of known rotations and ranges past half a turn, a hung arm that stops at its cone's edge (and one without limits that does not), a spun bone at its twist stop, a soft limit against a hard one, the codec; a definition generated from a built humanoid (15 bones, a lower threshold adds the hands), a centimetre rig giving the same one, its JSON round trip and every refusal; spawned ragdolls: one body per bone where the rest pose is, the spawn pose's source, the pushed fall coming to rest inside its limits and above the floor, the body cap, freezing and waking; the drawn pose and bounds and the tick's joint readers following the bodies; a Runtime slot resuming bit for bit, the hash, the codec and a scene switch; the inspector's section and the written definition |
| `test_cameraviews` | A second camera view (HP2, `core/CameraViews.hpp`): which camera is the main one (priority, disabled cameras, the old view order among equals), which are drawn over it and in what order, the view an overlay makes from the main camera's pose and its own lens, the layer test, the codec keys (written only when not the default) and undo, the editor's camera list |
| `test_rendertexture` | Render-to-texture (HP3, `core/RenderTextures.hpp`): what a render texture's name is, that a camera with a target is neither the main one nor an overlay, which cameras get a picture and at what size (the budget, names shared by several cameras), when one is drawn (the interval), the view it draws and whether anything would show it, the codec keys (written only when not the default) and the asset table, which takes no picture for a file |

Every suite is a regression test for a bug that actually happened. The header
comment on each one says which.

### Code standards

- MSVC `/W4` and GCC/Clang `-Wall -Wextra -Wpedantic`, **zero warnings** - held by
  `-DSUPERSONIC_WERROR=ON`, which `tools/check.sh build` sets (GCC 13 and Clang 18
  measured clean on 1 October 2026; MSVC is the platform it is developed on)
- Vendored sources are excluded from the warning level, never the project's own
- Validation layers and synchronization validation clean before any commit that
  touches the renderer

---

## Concave collision, and why the method was chosen for its oracle

A hull is convex by definition, so a doughnut collided as a disc and a chair as
the block it sits in. A collider is now a **decomposition** — one shape as the
several convex pieces that make it up.

The hard part of a decomposition is not writing one. It is knowing whether the
one you wrote is right, and the usual answer is to look at it. So the method was
picked for what it makes checkable: splitting a closed mesh by an axis-aligned
plane and clipping the triangles leaves the two halves separated by that plane,
so the pieces are interior-disjoint and **their volumes add**. Two exact bounds
follow, and they are the entire justification for a BSP over the voxel method
that would give prettier pieces:

| | |
|---|---|
| sum of the pieces ≥ the mesh | nothing was dropped — no hole to fall through |
| sum of the pieces ≤ the convex hull | nothing invented that one hull did not already have |

On the L fixture both are met *exactly*, against figures derived by hand from
the shape rather than read off the code: the L has volume 3, its convex hull 3.5
by the shoelace formula over the pentagon that drops the reflex corner, and the
split at x = 1 gives a 1×2 slab and a 1×1 cube summing to 3 with nothing
invented. And the feature stated as a single point in space: **(1.3, 1.3) in the
L's plan is inside the single hull and outside every piece.** That is the hole.

Two things had to be corrected while writing it, and both were found by the
tests rather than reasoned around afterwards.

**The split criterion cannot use the halves' own mesh volume.** Clipping leaves
each half open where the cut passed through — the walls are there, the cap over
the cut is not — and the divergence theorem hands an open surface a number that
looks like a volume and is not one. The criterion is hull volume alone, which
needs no cap.

**The L fixture was not watertight on the first try.** Cutting its face into two
rectangles shares only *part* of an edge, which is a T-junction: geometrically
closed, topologically not. That is what `IsClosed` is for — a concavity measured
on an open mesh is a number with no meaning, and it still looks like a number.

The narrowphase keeps every piece's contacts rather than the deepest piece's,
each with its own normal, which needs nothing new from the solver: terrain has
had per-point normals since heightfield collision landed. Keeping all of them is
the difference between a chair that rests on its seat *and* its legs and one that
rocks between them a step at a time.

A shape that was already convex comes back as exactly one piece equal to its own
hull — asserted differentially against `ConvexHull::Build` — so every existing
collider behaves as it did.

**A hull on terrain** used to collide as the oriented box containing it, so a
wedge on a hill rested on a corner of something nobody could see.
`Heightfield::CollideHull` is not a fourth contact model: `CollideObb` *is* that
function specialised to a cube, since its eight corners are the cube hull's
eight vertices and its least-exit-axis is what `ClosestPointOnHull` computes for
a point inside any convex shape. So a cube hull placed where a box is must
produce the same manifold contact for contact, across five arrangements — and
does.

## Hot reload, and the asset that cannot be dropped

Textures and meshes have re-read themselves since the watcher landed.
Materials, rigs and sounds did not: all three cache by path, all three answer
from the cache without stat-ing anything, and none had any way to be told the
file underneath had moved on. Editing a `.material` in a text editor did nothing
until a restart, and an animator re-exporting a character saw whatever skeleton
happened to be on disk when the editor started.

Three of the four re-read **in place, keeping their id**. An id is an index into
the library's vector and every component in the scene is holding one, so minting
a fresh entry leaves them all rendering the values from before the edit — the
same bug, quieter.

Five things were not obvious:

| | |
|---|---|
| **A cached miss has to be repairable** | Both libraries deliberately remember a file that failed to load, so a broken reference is not retried every frame. That means fixing the file on disk — the way anyone would expect to clear it — otherwise achieves nothing for the rest of the session. |
| **A rig needs a generation, not just an id** | A reload replaces contents without changing the index, so the joint palette and the captured bind-pose bounds go on describing the previous export. The joint-count resize hides it whenever the count matches, which for a re-export is almost always. |
| **The engine reads its own writes** | The inspector edits a material in place and saves it. The mtime moves, the next poll fires, and the reload puts the file back over the values still being dragged — which looks harmless, because it reads back what was just written, until the frame where the slider has moved on. |
| **Audio cannot be dropped at all** | A voice reads the clip's sample buffer directly: the mixer, which hosts every voice on every platform since S10, keeps a `const AudioClip*` and reads it from the audio thread, and its contract is written down as "the clip must outlive the voice". |
| **The collision shape counts as an asset** | Re-uploading an edited mesh moves what you *see*. The hull built from it is a separate cache, so leaving it alone means the object looks edited and behaves as though it is not — and nothing on screen says which of the two is lying. |

So audio stops the voices, **then** drops the clip, **then** clears the handles
the components hold. Each other order is wrong in its own way: dropping first is
the use-after-free, and clearing the handles first loses the ids needed to stop
those voices, which then play the old sound until the scene closes.

The part that is easy to get wrong is *which* voices. Asking the components
which of them name this file is the obvious answer and it is incorrect —
`Update` starts a voice and then never looks at `soundFile` again, so pointing a
looping source at a different file leaves the old voice running on the old clip.
That voice, whose component no longer names this path at all, is exactly the one
reading the memory about to be freed. `AudioEngine` records what each voice is
actually playing and answers the question itself.

**A rename now reaches the scene that is open.** Identity has survived a rename
since asset identity landed, but only through the file: a loaded component holds
a path and nothing else, because the guid that would resolve it was spent when
the scene was read. Import now reports where each adopted identity came *from* —
recorded during adoption, since Import clears its path index before adopting and
no diff of the result can reconstruct the old path afterwards — and the editor
rewrites the open scene to match. The old path comes from the sidecar's own
**name**: a `.meta` stores a guid and a hash and never a path, because the path
is the one thing about an asset that is allowed to change. Reading `entry.path`
gives an empty string, which matches nothing, which re-points nothing — the
whole feature doing nothing at all while every part of it appears to run. That
is what the test caught, on the first version of this.

Matching is on the whole path, never the file name. A project is full of a
`floor.png` per folder, and a rewrite that matches too eagerly is worse than one
that does nothing: it points an object at somebody else's texture and the scene
still renders, so nothing says which object went wrong. Cached materials are
re-pointed too — `MaterialSystem::Sync` copies a shared asset's texture paths
onto every component using it every frame, so rewriting only the components puts
the stale paths straight back within one frame.

That last point turned out to be a defect of its own and is now fixed: `Update`
started a voice and never looked at `soundFile` again, so changing the file on a
*looping* source did nothing at all until somebody toggled Playing. The question
is asked of the engine, which records what each voice is reading, rather than of
the component, which records only what it asks for.

### What watching costs, and what it reaches (S31)

The watcher used to stat every watched path every frame, report a file the frame
it looked different (a texture half written by a tool was decoded half written,
and the failed decode was cached until the next change), and sweep the registry
for new paths every frame with a list of its own that had no gloss map, no
reflection probe and no HDRI. It now has a cost model and a coverage table.

| | |
|---|---|
| **A path is looked at once a quarter second** | Each path has a place in the interval of its own (the golden-ratio sequence), so 1,000 watched paths are 61 to 64 stats a frame at 64 frames a second, not 1,000 and not a burst once an interval; `AssetWatcher::LastPollStats` and `TotalStats` count what it did (a "stat" is one look, which the default makes with two file system calls, `last_write_time` and `file_size`; the looks `Watch` and `Acknowledge` make when they are called are in `TotalStats` and not in a poll's number, so a scene load that names a thousand new paths is a burst of a thousand looks in that frame), and `test_assetwatcher` asserts the number on a fake clock and a fake disk. A poll still SCANS the whole table, one clock comparison a path: 5 microseconds at 1,000 paths, 95 at 10,000 and 3.5 milliseconds at 100,000 (g++ -O2, cloud box, nothing due), which is why a game that watches the overlay of a very large level pays for the scan and not for the stats. |
| **A path that is not a file backs off** | A texture KEY that names no file (a phone game's virtual keys) fails its stat, and its next look is twice as far off, up to four seconds. A file that comes back is found within that interval. |
| **A file is reported when it holds still** | A changed file fires when two looks a tenth of a second apart saw the same write time and size. Still growing: nothing; changed back: nothing; a size of zero never settles (the rule the script plugin's reload already had), and a change still undecided after eight looks is looked at once an interval (still moving) or with the back-off of a path that cannot be stat'ed (held, empty), logged once; a file that gets its bytes after that is noticed within four seconds and an interval. The callbacks run after the scan, in path order. |
| **The sweep is every eighth frame, and on a scene load or a finished drag-drop** | Not every frame: the registry walk was the other half of the per-frame cost. |
| **One table of every path a scene's components and settings hold** | `core/AssetRefs.hpp`: the frame's sweep and the rename repointer read the same rows, each with its kind and its colour space (`AssetRefs::Collect` is the entry point X4's prefetch is meant to read them through, and nothing reads it yet), and `AssetRefs::FindDrift` fails `test_assetwatcher` when a path-looking string member (several names in one declaration, optionals, arrays, views, aliases) is added to a header that defines a scene's data and is neither a row nor on the exemption list with a reason. It is a text scan, with the blind spots its header lists. The table does NOT hold what a file holds that is itself an asset: **the textures and buffers a glTF refers to** are in the loaded model, not in a component, so an edited texture of a `.glb` is not watched (the scene's own picture of the same texture, if it names one, is), and so are the paths a game's manifest names (`startupScene`, `inputMap`, `fontTable`); X4's prefetch has to read those from the model and the manifest itself. |

What it reaches now that it did not: **the gloss map** (a row of the table), **an
HDRI** (the scene's and a probe's: `VulkanRenderer::InvalidateEnvironment` marks the
slot built from the file so the next frame that draws asks for it again; the old
cubes light the scene until the new ones are ready, a run a person watches builds
them in a job and a reproducible one inside that frame, and the renderer logs how
many milliseconds it took), **a texture's
`.meta`** (editor only: a packaged game ships none it reads), **a prefab made while
the editor runs** (`assets/prefabs` is watched as a folder), and **the open scene's
own file** (editor only: reloaded when it has no unsaved edits and is not playing;
kept, with a status line saying so, when it has edits, which includes an edit the editor's dirty flag has not heard of yet (the flag is set by a look made every eighth frame and not mid-drag, so the editor is asked before the file is read over the scene); when it is playing the answer is in the log only: a status line would move the viewport under a running simulation, and a scene that follows the view would hash differently by when somebody saved a file; the editor's
own saves are acknowledged and not read back). The screen overlay stays unwatched
unless a game sets `GameManifest::assetWatchOverlays` (a 2D game names hundreds of
them).

What a reload does when the new file will not read depends on the owner, and is the
owners' own rule, not the watcher's: a **texture or a mesh** that fails to decode
is cached as its fallback (the checkerboard, the unit cube) against its key until the
next good save, which is a file that is half written or broken showing as the
fallback; a **material** keeps the values it had; an **HDRI** keeps the cubes the slot
had and is tried once per save (`the slot keeps the cubes it had` in the log); a
**prefab** is read again on the next spawn. `AssetDatabase::Import`, which the
editor's menu calls, rewrites a picture's `.meta` when it refreshes a changed hash,
adopts a file or mints one, and each of those can make one more reload of the
picture through the watched `.meta`.

Which owner hears about a changed path, and in what order, is `core/AssetReload`:
`Dispatch(path, targets)` over a `Targets` interface the app implements with the
real registries and a test implements with fakes (`testAFileKindReachesTheRegistryThatOwnsIt`),
and a `.meta` path reaches only the texture and the HUD image store of the picture
beside it. None of it is in the tick: the watcher, the sweep and the reloads run
outside `SimulationDriver::Simulate` and no state hash reads them.

## Image-based lighting

The environment used to be two colours mixed by height, so a metal surface
reflected a gradient and a sky brighter than white could not exist. A Radiance
`.hdr` is now convolved into two cubemaps — the diffuse irradiance a surface
facing each direction receives, and a specular chain indexed by roughness — and
the shader samples both.

**Loading it** takes seconds of CPU. An interactive editor or game run does it in a
job (S21 A2): the scene is lit as without the HDRI (or by the one before) until it
is done, then it is swapped in, a short hitch. What was computed is kept in
`cache/ibl/` under the user data folder, keyed by the file's bytes, the intensity and
the sizes, so the next start reads it back; at most sixteen files are kept, and a
damaged one is computed again. A run that must reproduce (`--frames`, `--fixed-step`,
`--screenshot`, `--record`, `--replay`) or that nobody sees (`--hidden`) does the
work on the frame that asks, as before, and neither reads nor writes that folder.

**This was deferred three times**, on the grounds that its natural check is
"does it look plausible", which this project rejects as evidence. That turned
out to be the wrong question. IBL is four pieces and three of them have exact
oracles:

| piece | how it fails | the oracle |
|---|---|---|
| the cube face mapping | a reflection that comes from the wrong direction, invisibly | a direction turned into a face and back is the direction it was |
| the irradiance integral | a botched solid angle, or a normalisation off by π | the cosine integral over a hemisphere, over π, is **one** — so a constant sky irradiates to that constant |
| the prefiltered chain | energy spread where it should not be | roughness 0 is the environment itself; every roughness of a constant sky is that constant |
| the shader combining them | no CPU oracle exists | see below |

The fourth is checked **differentially**, against code already trusted rather
than against a number somebody wrote down: with the scene's sky and ground
ambient set to one colour, and an environment map of that same colour, the two
paths must produce the same image. They produce the *same bytes* — 0 of 293,695
pixels differ. That single result exercises the `.hdr` decode, the
equirectangular projection, both convolutions, the half-float conversion, the
cube upload, the descriptor bindings and the shader, end to end.

And the other direction: a real HDRI with a sun sixty times white changes
184,884 of 248,395 scene pixels while leaving the procedural sky — which IBL
does not touch — identical in all 45,300 of its own. The zero there is the
control that says the two runs are otherwise the same run.

Three things are load-bearing:

- **A scene that names no environment renders byte-for-byte as it did before
  any of this existed.** The shader branches to the original expression, and
  the check is the same one: a render of MainScene after this landed is
  identical to one from before it. That is what made the change safe to land
  without re-checking every scene in the project.
- **Both cube samplers are always bound.** Reading a descriptor nobody wrote is
  undefined even inside a branch the shader never takes, so a scene with no
  environment binds a one-texel black cube and a flag in the scene block says to
  ignore it.
- **Loading rewrites the two bindings rather than reallocating the sets.** The
  descriptor pool holds exactly one set per frame in flight, so allocating a
  second round exhausts it — the first scene that named an HDRI died on
  `ErrorOutOfPoolMemory` before it drew anything.

The format is Radiance `.hdr`, both encodings. Six PNG faces would have avoided
the parser and cannot hold a value above one, which is most of the point: a sun
is thousands, and clamping it throws away exactly the range that makes a
reflection look like light. Storage is `R16G16B16A16_SFLOAT`, the only HDR
format whose linear filtering every Vulkan implementation must support — and an
over-range value is clamped to the largest finite half rather than to infinity,
because an infinity in a colour becomes a NaN the first time the ambient
occlusion term multiplies it by zero.

**The sky is the environment too.** Reflections came from the cubemap while the
background stayed the analytic ramp, so a chrome sphere showed a room and the
space behind it showed a gradient. The sky pass already computed a world-space
view ray and already binds the cubes, so it samples level 0 of the prefiltered
chain — which is roughness zero, which is the environment itself. The whole
procedural sky goes when one is loaded, sun included: a photographed sky has its
own sun in it, and drawing another over the top would light the scene from one
and show the other.

That level stopped being expensive at the same time. The prefilter spent 128 GGX
samples per texel on it, where the lobe is a delta and every sample lands on the
same direction — it was paying to arrive back where it started. Making it a
straight resample is not an approximation, it is the integral's closed form, and
it is what paid for doubling the resolution now that a background rather than a
small bright smear is reading it.

**And more than one of them.** A `ReflectionProbeComponent` is a box; an object
whose bounds centre falls inside it lights from the environment that probe
names rather than from the scene's. Two are bound at once, which is what "a room
and the outdoors" needs.

Two device features decided the shape of it, and neither is enabled here. A
cubemap ARRAY needs `imageCubeArray`, so the probes are an array of separate
sampler descriptors instead — the idiom binding 3 already uses for the
point-shadow cubes. And indexing a sampler array by a push constant needs
`shaderSampledImageArrayDynamicIndexing`, so the shader picks between the slots
at LITERAL indices and lets the comparison choose between the results, which is
the shape `pointShadowFactor` already had to take after this engine got caught
by exactly that. A `static_assert` guards the count, because a comment would not
have stopped anyone raising it.

The fixture is built so it cannot pass by accident: the scene names no
environment of its own and only the probe names one, so outside the box is the
analytic hemisphere and inside is the probe's HDRI. Two mirror spheres, one in
and one out, and the runs differ only in whether the probe names a file —
**10,490 pixels differ inside it and 0 outside**. The zero is the claim.

The first version of that fixture removed the probe *entity* rather than
blanking its path, and the control came back 474 instead of 0: changing the
entity count changes which two entities the headless self-check mutates at frame
N/2. The fixture was wrong, not the feature — and a control that was merely
small would have hidden it.

## Terrain from a heightmap

A heightfield collider can take its heights from a picture (S25). The collider is the one place the terrain is described; the mesh you see and the surface bodies rest on are the same array of floats.

- **Make one.** In the editor, *Create Heightmap Terrain* in the hierarchy's create menu makes an entity with the `Heightmap` mesh and a heightfield collider with no source yet (the same procedural hills as *Create 3D Terrain*). Drop a `.png`, `.r16` or `.raw` file from the content browser on the collider's **Source** row, or type its path. In a scene file it is one key: `"HeightfieldCollider": { "Source": "assets/heightmaps/ridge.png", "HeightScale": 40.0 }`, with a `MeshComponent` whose primitive is `Heightmap`.
- **Formats.** A grayscale PNG, 16-bit or 8-bit (a colour picture is refused with a sentence that says so; a gray picture with an alpha channel is read as gray), or a raw little-endian unsigned 16-bit file with no header. A PNG says its own size; a raw file is read at the collider's `Width` and `Depth` and its length must be exactly 2 x Width x Depth (the editor works the size out from the length when you drop one, because a person can; the runtime never guesses). Black is 0 and white is exactly `HeightScale`, in either depth. Image row `r` is grid row `z = r`: the picture reads as seen from above with `-z` at the top. `tools/make_heightmap.py` writes hills of any size and the three committed fixtures (`tests/fixtures/heightmap/`); EXR and float raw files are not read.
- **What it costs.** The file is decoded once, lazily, at the first step or frame that needs it (`HeightfieldCache`, shared by the solver, the queries and the mesh), and again when you save it over a running editor (the asset watcher). A file that cannot be read gives a collider with no surface and a mesh that draws nothing, with one line in the log that names the file and why; it is not read again every step. One mesh holds at most 1,050,625 vertices (1025 x 1025), and a larger grid is refused with a sentence; a game that wants it raises `HeightmapMeshSettings::maxVertices` in the registry's context on purpose. There is no chunking, no level of detail, no splat layers and no sculpting.
- **Determinism.** The heights are integer samples through one pinned conversion, so they are the same bits on every platform; the state hash folds the file's decoded content (never its path, never whether it happens to be loaded) for a collider that names one, so a recording made over one file and replayed over another diverges at tick 0. A scene with no `Source` anywhere hashes as it always did. The procedural field's sine and cosine are `DetMath`'s since this item (the table of heights is pinned from `tools/terrain_ref.py`).
- **Scale.** Scale a terrain the same on every axis. The solver collides with the largest axis of the entity's scale on all three while the mesh draws each, so a non-uniform scale shows one terrain and stands on another; the inspector warns and the log says it once.

## Asset identity

Every asset reference used to be a raw relative path, so renaming a file in
Explorer broke every scene, prefab and material pointing at it. **Silently** is
the whole problem: the texture is gone, the fallback checkerboard appears, and
nothing says which of forty references used to work.

Each asset gets a `.meta` sidecar beside it — `floor_tiles.png.meta` — holding a
32-character identity and a content hash. That is the one place it can live and
still be copied by a packager that copies directory trees, moved by a person who
moves the asset, and diffed by git.

A saved reference carries **both** the identity and the path:

```json
"AlbedoTexture": "assets/textures/floor_tiles.png",
"AlbedoTextureGuid": "320e51673e6f8a91c3d06bca0efebea9",
```

Both, not either. The identity is what survives a rename; the path is what makes
the file readable and mergeable, and it is the migration story — every scene
written before identities existed has a path and no identity, and goes on
working unchanged.

**Renaming is recovered by content.** Explorer has never heard of a `.meta`, so
a rename leaves the sidecar behind under the old name and the asset arrives with
no identity at all. `--import-assets` matches orphaned sidecars against
un-identified files by their contents and carries the identity across. The
ordering is the feature: mint first and every renamed file gets a brand new
identity, adoption finds nothing left to adopt, and the headline case silently
does nothing while every counter still reads like success.

**A texture's import settings live there too**, beside the identity, because
they belong to the image and not to a material: `TextureRegistry` keeps one
image per path, so two materials cannot disagree about them. Each key is
written only when it is not the default, and one this build cannot read is the
default, so the identity in the same file always survives:

```json
{
  "Guid": "320e51673e6f8a91c3d06bca0efebea9",
  "Hash": "c3d06bca0efebea9",
  "Filter": "nearest",
  "Wrap": "clamp",
  "Mipmaps": false,
  "FixAlphaBorder": true
}
```

`Filter` is `linear` or `nearest` (nearest between mip levels too); `Wrap` is
`repeat` or `clamp`, and a material's `ClampToEdge` can still clamp one that
repeats; `Mipmaps: false` uploads one level; `FixAlphaBorder` is Godot's
`process/fix_alpha_border`, applied to the decoded pixels before upload. A hot
reload reads them again.

**Scanning creates nothing.** A scan runs from load paths and from tests, and
one that minted as a side effect would have the test suite writing sidecars into
your assets folder the first time you ran it. `Scan` reads; `--import-assets`
writes.

**A fallback is counted, not hidden.** When a reference carries an identity
nothing answers to, the saved path is used *and* the database counts it and logs
a warning — because a fallback that looks like success is worse than no feature:
it is the old broken behaviour wearing the new one's clothes. Every test asserts
which route a reference resolved by, since one that only checks the answer also
passes when the fallback happened to be right.

```
SupersonicEngine --import-assets
```

mints identities, then re-writes the `.material` and `.scene` files that
reference them so they carry the identities too. A scene is written to a string,
read back, and written again; it is only committed when the two strings are
identical — a fixed point, which is a far stronger statement than "the same
number of entities came back".

**Not done, and separable:** a rename made while the editor is running is only
picked up at the next import — nothing re-points a live scene. Prefabs
deliberately keep only the shape of a reference and not its target, because a
prefab cannot name an entity in a scene it is not part of.


## Roadmap

Split into what is done and what is next, because a list on which every box is
ticked has stopped being a roadmap. The README is already comfortable calling
Android "not functional"; extending that register forward costs nothing.

Wolf Brigade, HUSK and Magic Portals, which much of what follows was measured
against, have moved to their own repositories —
[where each one lives](#repository-layout).

## Shipped

- [x] PBR, normal mapping, cascaded shadow maps, point and spot shadows
- [x] HDR pipeline with bloom, 4× MSAA, a procedural sky and distance fog
- [x] A sorted transparent pass, and emissive materials that drive the bloom
- [x] Shadows that know what a material is: a cut-out surface casts its own
      silhouette rather than its bounding rectangle, and a blended one casts
      nothing at all — per SURFACE, so a model whose holes are on its fourth
      material casts them rather than the silhouette of its first
- [x] Reflection probes: more than one environment in a scene, so a room and
      the outdoors it opens onto no longer light identically
- [x] Concave collision: a collider is the convex pieces a shape decomposes
      into, so a doughnut has a hole in it, and a hull on terrain lands on the
      hill rather than on a box around it
- [x] Joints with limits, motors, breaking, welds, springs authored as a
      frequency and a damping ratio, and an author-controlled solve order
- [x] Hot reload for every asset a scene names — textures, meshes, materials,
      rigs, sounds, HDRIs and the collision hulls built from them — at a cost
      measured per frame, and a rename followed into the scene already open
- [x] Transform hierarchy, prefabs, scene and material serialization
- [x] Play/Stop, undo/redo, time-travel rewind
- [x] Frustum culling, persistent pipeline cache
- [x] Oriented-box collision by SAT, speculative contacts, a batched solver and
      sleeping — with world queries against colliders rather than render bounds
- [x] Job system, applied where the work is provably independent
- [x] Skeletal animation with cross-fade blending
- [x] In-game UI canvas, audio mixer, one-click packaging
- [x] Headless `--frames` runs, a validation gate that fails the build, a CPU
      profiler and a levelled log with an editor console
- [x] A layer seam a game lives in, a simulation clock that reproduces, and a
      serializer a game can extend with its own components
- [x] Assign a mesh, a texture or an audio clip by dragging it from the content
      browser; meshes, textures and prefabs reload when the file changes
- [x] glTF materials — base colour, metallic, roughness, the base-colour AND
      normal maps, emissive with `KHR_materials_emissive_strength`, and
      `alphaMode` — imported onto the entity when a model is assigned
- [x] `.glb` support: a single-file export used to fail to load outright, over
      a texture. Embedded images are extracted to `cache/` verbatim, so every
      texture in the engine stays a path
- [x] More than one scene, switchable at runtime by a layer or a script
- [x] Mouse capture: a script can lock the pointer, the camera looks without a
      button held, and losing the window always gives it back
- [x] Text input: a HUD text field a game can author, type into and read back,
      with the keyboard taken from the game while it has focus
- [x] Image-based lighting: a Radiance `.hdr` convolved into diffuse
      irradiance and a roughness-indexed specular chain, so metal reflects the
      room rather than a two-colour gradient
- [x] Convex hull colliders, built from the mesh you can see, with a
      non-uniform scale that is exact rather than approximated
- [x] Hinge limits, motors, breaking forces and welds — a door that stops at
      ninety degrees, a powered wheel, a rope that snaps under load, and two
      dynamic bodies rigidly fixed together
- [x] Asset identity: a `.meta` beside each asset, an identity written next to
      every saved reference, and a rename recovered by matching contents, so
      renaming a texture in Explorer no longer breaks the scenes that name it
- [x] Roughness, metallic and ambient occlusion as a packed map, in the channels
      glTF packs them into, multiplying the per-material constants rather than
      replacing them
- [x] Clustered forward lighting: the eight-light cap is gone. The frustum is cut
      into 16x9x24 froxels and a fragment loops only the lights that reach it
- [x] A place for a game to save: `UserDataDirectory` resolves `%APPDATA%`,
      `~/Library/Application Support` or `$XDG_DATA_HOME`, so a save survives an
      install into a folder the player cannot write to and a shortcut that
      starts the game from somewhere else
- [x] What a frame costs in QUANTITIES, not only in milliseconds — drawables,
      blended drawables, draw calls, particles, shadow casters and skinned
      matrices, reported by `--frames` under `[Counts]` as a median and a worst.
      Draw calls were never counted before, and are not the same number as
      drawables: the demo scene draws eight in nine, and drew eight in ten
      until instancing collapsed a consecutive pair
- [x] A game declares the window it opens at, in its manifest, with `--window
      1920x1080` to override it for one run. It is the render resolution too:
      in game mode the offscreen target follows the window
- [x] A game can change its window while it runs: fullscreen and back, a
      windowed size, the modes its monitor offers and the pointer shown or
      hidden, through `WindowControl*` in the registry context. The requests
      are applied at the top of the next frame and reach the swapchain and the
      offscreen target by the path a dragged edge already took. Fullscreen is
      at the monitor's current mode, so nothing resynchronises; a manifest can
      start there with `"Fullscreen": true`, and `--fullscreen` / `--windowed`
      override it for one run
- [x] Several frames of one run: `--screenshot-every 30` beside `--screenshot
      shot.png` writes `shot_f30.png` … `shot_f420.png` over `--frames 420`,
      and `shot.png` as before. Under `--fixed-step` the stamped frames
      measured so far (Magic Portals 1-01, frames 270 to 420) matched
      separate runs stopped at each frame byte for byte, so a check of
      something that moves costs one launch instead of one per frame
      ([AGENTS.md](AGENTS.md#running-without-a-person-watching))
- [x] A run with no window on screen: `--hidden` creates it invisible and
      nothing ever shows or focuses it, so a capture can be taken on a desk
      somebody is using. The manifest's fullscreen, a fitted window and a
      game's window requests are all skipped under it, and it reads no live
      pointer or pad, so the capture does not follow the desk's mouse. The
      console is the launcher's to give: start it from a terminal, with
      `Start-Process -NoNewWindow`, or with `CREATE_NO_WINDOW`
      ([AGENTS.md](AGENTS.md#running-without-a-person-watching))
- [x] A capture with the UI in it: `--screenshot-ui` reads the swapchain back
      after the ImGui pass, so HUD text, panels and buttons are in the PNG, and
      `--screenshot-every` stamps it as it stamps `--screenshot`
- [x] Nearest-neighbour texture filtering, asked for by the asset's `.meta` and
      not by the material that uses it — so pixel art stays sharp, and two
      materials naming one file cannot disagree about it
- [x] The rest of a texture's import, in the same `.meta` and mirroring
      Godot's import flags, each written only when it is not the default:
      `"Mipmaps": false` uploads one level, `"Wrap": "clamp"` holds the edge,
      and `"FixAlphaBorder": true` gives nearly transparent texels their
      nearest opaque neighbour's colour before upload, Godot's
      `fix_alpha_border`, so linear filtering leaves no dark rim. The pass is
      texel-exact against what Godot 4.7 imported for all 38 of Wolf
      Brigade's sprites. A nearest filter now also steps between mip levels
      rather than blending them
- [x] A sound is freed once it has finished. `Play` minted a voice per call and
      only an explicit `Stop` ever released one, so a game playing
      fire-and-forget one-shots accumulated a live voice per sound for the
      whole session
- [x] Instancing: the per-draw record moved out of the push constant and into a
      storage buffer a draw indexes by `gl_InstanceIndex`, so consecutive
      compatible draws go down the wire as one. Twenty thousand and one draw
      calls become four, and Scene Record goes 5.72 → 3.41 ms at twenty
      thousand drawables and 2.77 → 1.59 at ten thousand. Consecutive only,
      never a re-sort: the opaque pass's `sortKey` order is load-bearing, so a
      batch closes the moment the mesh, the index range or the material set
      changes. The blended pass and the particles get records and are
      deliberately not batched — they are drawn back to front, and an order
      between them is not something a batch may choose
- [x] …and then they were, because that reason was wrong. Vulkan orders the
      instances of one draw by instance index, and primitive order is what
      rasterization order is derived from — so a back-to-front pass can be
      batched as long as the records are written in that order. Twenty thousand
      particles cost one draw call rather than twenty thousand. Worth knowing
      what that bought: 0.29 ms of 3.29, because a bare draw call with no state
      change between them is about 15 ns. The expensive part of a draw was never
      the call, it was the 128 bytes pushed with it
- [x] A 2D scene can be authored in the editor. The projection, the
      orthographic matrix, the picking branch and the serialisation had all been
      there for months, and nothing in the editor could write any of it — so the
      only way to make a camera orthographic was to type it into the scene file
      by hand. There is a Projection control on the camera now, and a **2D View**
      that pans on a right-drag and zooms on the wheel. It does not fly forward,
      because under a parallel projection that changes nothing you can see
- [x] Point and spot lights land in the right place under an orthographic
      camera. The froxel grid cut the view into a widening pyramid built from
      `fov` — a field an orthographic camera never reads — while the shader
      assigned fragments to froxels by screen tile, so the two halves disagreed
      about where a froxel was and a lamp lit the wrong column of the image
- [x] Sprite sheets play as flipbooks, on the simulation tick and therefore
      inside the replay. Every piece of this was already here — the texture
      coordinate transform, its per-frame slot buffer, the nearest filtering
      that keeps the cells crisp, and the arithmetic for a sixteen-frame strip
      with a test already on it — and nothing on the tick had ever written a UV.
      A game could always animate one from its own layer, so this is an
      authoring story rather than a new capability: a grid, a rate, and it
      plays. The frame index is in the state hash, because a tick writes it and
      the next one reads it; the grid it was cut from is not, because retuning
      an animation is an edit and not a divergence
- [x] A tilemap is one mesh. The shape was decided before the code was: one
      entity per tile is what the sprite path already draws, and instancing
      folds identical quads into one call — but every cell showing a different
      tile needs its own texture-coordinate slot, there are 4,095 of those, and
      a map of a few thousand tiles would have run the buffer out on its first
      frame, for geometry that never moves. So a map bakes to one quad per
      occupied cell with the atlas cell written into its vertices, uploaded
      once and replaced in place when a cell changes. The atlas is cut by the
      same arithmetic a flipbook uses, so an index means one picture
      everywhere. Painted in the viewport with a brush, saved one map row per
      line so the file reads the way the screen does, and in the state hash —
      the cells, not the atlas — because a wall knocked down on a tick is state
      the next tick reads. Building it was the first call
      `MeshRegistry::Replace` ever had, and it was wrong twice: a dead slot per
      call, and a section still naming the index count it had just replaced
- [x] What a render pass costs can be answered before it is recorded. Three
      passes batched consecutive draws and each wrote the rule out for itself —
      the opaque one keyed on mesh id, index range and material set, the
      blended one on a mesh pointer and a material set, the particles on
      nothing at all — and none of the three was reachable by a test, because
      the numbers came out of a five-hundred-line function needing a command
      buffer, a device and two registries. This engine's own plan says **assert
      counts, never milliseconds**, and until now not one suite asserted on any
      cost quantity: "one draw call per drawable" was false for a year and
      nothing could have said so. `RenderSystem::PlanPass` is that decision as
      a pure function over numbers, and the recorder does what it says rather
      than deciding again, so a counter and a submission cannot drift apart.
      Ten thousand cubes cull to 6,200 drawables and cost **two draw calls and
      one mesh bind**, which is now asserted rather than asserted about
- [x] The renderer says how many binds a frame made, in three numbers rather
      than one — pipeline, mesh and material. The draw-call counter records
      that batching happened; these record what it was for, and a fused
      `stateChanges` would hide which of the three moved when they cost
      different things and are fixed by different work. Shipped as two commits
      on purpose: the first ran the new decision beside the three old loops and
      logged any disagreement, and only once it had agreed on every scene did
      the second delete them. The control that makes the null diff evidence is
      one word — forcing every batch to close moves the draw calls from 12 to
      15 on the fixture below while not one pixel changes, which is exactly
      what batching is supposed to be
- [x] Navigation, as a grid of integer costs and the flow field that solves it.
      A flow field rather than a path per unit, because the game shape in front
      of this engine is an RTS: A\* answers "how does *this* unit get there"
      and costs a search per unit, while a field answers "from anywhere, which
      way" and costs one search for the whole army. **Integers everywhere**, and
      that is the determinism claim rather than a micro-optimisation — floating
      point addition is not associative, so a frontier expanded in a different
      order gives a different total, and two machines that disagree about a
      distance disagree about where a unit walks. It is also why no navmesh is
      vendored. The queue is an ordered map rather than a heap because
      `std::priority_queue` says nothing about equal elements and equal
      distances are the *ordinary* case on a uniform grid — the same defect
      already fixed twice here, in the blended draw sort and the particle sort.
      A diagonal never cuts the seam between two walls, a goal on a wall is
      refused rather than flooded from, and unreachable is a different answer
      from far away, because a unit can act on it. It is **not a component**:
      a game owns one the way it owns its match state and puts it in the oracle
      through the state hash's contributor seam, because neither game in front
      of this engine would read an authored one — and the commit that adds the
      component should be the one that has a caller to shape it.
      **S24 adds the one-unit questions and what makes them reproducible.**
      `NavGrid::FindPath` is an A\* over the same integers and the same
      ordered buckets (never a heap), and its cost on every pair of cells of
      the test grids is exactly what the field says; `LineOfSight` is an exact
      integer supercover walk, and `Smooth` pulls a path taut with it and
      refuses a shortcut dearer than the way it replaces BY THE DIGITAL LINE'S
      PRICE, so a route round a pond of mud stays round it (the segment a
      unit walks can still clip a dearer cell than that line visits: the
      limit is held by a case, and ARCHITECTURE.md section 12 says how far). `NavSystem::FindRoute` is the whole pipeline
      from a world position to a world position (the cells, the smoothed cells
      and the waypoints), `DrawPath` shows a route, `StampColliders` takes
      options (a layer mask, a height window so a floor slab and a bridge deck
      do not wall the road between them, capsules, hulls), and
      `NavSystem::Publish` with `RegisterContributor` puts a game's grid into
      the replay oracle so that a wall written on another tick is a
      `Replay diverged` at the next checkpoint and not a surprise minutes
      later. The step cost is what it always was, the price of the cell
      LEFT (the header said the opposite, and only the wording moved);
      nothing here is in a script block, a component or a default hash
- [x] A scene can say what is behind everything. It could not: the sky pass ran
      whenever a sky pipeline existed, which is always, and the colour behind it
      was a literal in the renderer — so every scene in every genre got a
      procedural horizon, and the only way not to have one was to cover the
      screen in geometry. For a 2D game that is most of the frame, and it is the
      first thing an art director picks. There is a **Background** control on
      the scene now: the sky, or a flat authored colour. Choosing the colour
      does not paint over the sky, it stops recording it. What that saves is a
      call and a pipeline bind, and it is worth being exact that the saving is
      *constant* rather than proportional: on a scene holding nothing else the
      sky costs one draw call and two pipeline binds against the colour's zero
      and one, and on the twelve-drawable AllPasses fixture the same choice
      takes twelve calls and four binds down to eleven and three. The sky is
      recorded between the opaque and blended passes precisely so depth
      rejection makes its *shading* nearly free, so what is being removed is
      the submission, not the pixels. It lives in the scene's render
      settings, so it is saved, undoable, and restored by Stop, none of which
      it had to be told about. The picker converts to linear, because the
      composite at the end of the chain encodes once and would otherwise encode
      it twice
- [x] In-game text wraps. It never did — not clipped, not truncated, but a
      briefing, a debrief or a tooltip rendered as a single line running off
      both edges of the display, with the only workaround being the game
      splitting the string itself against font metrics the engine has and did
      not expose, at a size the engine scales and the game does not know. A
      label carries a wrap width now, in authored units like every other size,
      and zero is one line however long, which is what every saved scene
      already has. **Three places have to agree about where the lines break**
      and only one of them is the draw: the measurement that places a
      right-anchored label needs the wrapped width, the drop shadow has to
      break where its own glyphs do, and the stack measurement has to report
      the wrapped *height* — a stack that measured a paragraph unwrapped
      reserves one line and lets the rest print over what comes next. A
      mutation run is what found the last two: the first tests all hung off the
      top-left, where a width decides nothing, and all ran at exactly the
      reference height, where the scale factor is one
- [x] A world-space label can hang from its point by an edge as well as be
      centred on it: `UITextComponent::align`, Left, Center (the default and
      what every label did) or Right, so a name reads along a building's left
      side whatever its length. Vertical placement is unchanged, screen text
      ignores it, and a scene saves it as a word only when it is not Center
- [x] A UI image can be cut into nine, so a frame keeps its corners at any box
      size. A panel, a button, a well and a tooltip are one PNG each with a
      bevel drawn into them; stretched whole, a 16-pixel corner on a 400-pixel
      box becomes a 100-pixel one, and the way out was one asset per distinct
      box size. The border is four numbers in texture pixels, because a frame
      is rarely square and because re-exporting the art at another resolution
      should change the texture size rather than the number the author typed.
      The arithmetic is a pure function outside the draw loop, since nine
      rectangles and eighteen texture coordinates is exactly the sort of thing
      that is off by one edge and looks almost right. **A box too small for its
      own frame is refused rather than folded**: the naive arithmetic gives a
      middle of negative width whose patches overlap and read as a doubled,
      mirrored frame, and shrinking the borders to fit would silently redesign
      the art — so it falls back to the plain stretch, and the author sees the
      frame they drew, smeared, which is a symptom you can read
- [x] A panel can confine its children, **at draw and at hit test together**.
      There was no way to say "and no further" about anything: an element whose
      contents outgrew their box painted over the neighbouring panel, and a
      scroll view was inexpressible — moving the rows up is arithmetic a game
      can already do, but without a clip they are drawn above the panel rather
      than disappearing into it. Both passes in one commit is the point rather
      than a nicety: a clip that hides the picture and not the hit leaves a row
      out of sight that still takes the press, which is this engine's own
      hidden-container defect wearing different clothes. Nested clips
      intersect, and a clip closed to nothing is treated exactly as hidden.
      Mutation testing found the measurement was wrong before it found the
      code was — reading ImGui's vertex buffer cannot see a clip at all, since
      the rectangle lives on the draw command and the scissor does the work, so
      the tests walk the command buffer and count only what survives. That is
      what then exposed the real bug: a scroll view inside an ordinary frame
      was skipped as a root and reached by no recursion, because the rule asked
      whether it had a parent rather than whether an ancestor clips
- [x] **The game can be played.** The Wolf Brigade port was complete and
      untouchable: four thousand lines of simulation verified against
      twenty-two of the original's own harnesses, a HUD, menus, audio and
      saves — and a search for `Input::` across the whole game found nothing.
      Selection, orders and build placement were ported, mutation-tested, and
      called only by their own suites, so the engine's flagship demonstration
      rendered a simulation it took no part in. Two things were missing and
      only one was the game's. A layer gets a registry and a delta, and the
      rectangle the frame was drawn into was known to the editor alone — so a
      layer holding its own camera could not turn a pointer into a point in its
      own world, which is the one conversion every click in every game needs.
      A scene's viewport is published now, with whether the pointer is the
      game's at all, since a point inside the rectangle can still be under a
      tool window. The rest is one function that reads the contacts, steps the
      already-ported gesture machine and hands the answer to the simulation.
      The bug that made it look correct while doing nothing: the placement-mode
      setter *abandons* the gesture in progress by design, so calling it every
      tick as though it were a state assignment cleared the tracked finger
      every tick and no gesture could ever complete

- [x] **Terrain from a picture.** A heightfield collider reads its heights from
      a 16-bit or 8-bit grayscale PNG or a raw 16-bit file, and a `Heightmap`
      mesh draws the very grid the solver collides with, vertex for vertex:
      the collider is the one description, so the surface seen and the surface
      stood on cannot drift apart. The state hash folds the file's content, and
      the procedural field's own heights moved to `DetMath` first (one commit
      of their own: a last bit on some platforms, none on the default grid).
      The real renderer's test found a defect the fake one could not: the sync
      forgot the LAST terrain in a world without handing its renderable back, so
      removing the component left the terrain drawn

### Next

Ordered by what it costs against what it unblocks, not by how interesting it is.

**It is not empty any more, and measuring it against two real games is what
filled it.** An engine judged in isolation has no gaps; an engine asked to host
something has as many as the thing needs. Ten were closed on 27 August and
are in the log — most recently the UI image element, the texture coordinate
transform, and glTF animation without a skin, which between them are a minimap,
a fog overlay, a portrait, scrolling rain, a flipbook flame, and every one of
HUSK's nineteen animated models. What is left is here.

**For a game that generates its world**

- **Animated bounds are looser than they need to be.** `AnimationSystem` widens
  an animated entity's render bounds by carrying the whole bind box on every
  joint, which is safe and about 1.5–2.5× larger than the posed mesh. The cost
  is draw calls, and an editor AABB pick that claims empty space beside a
  character.
  A per-joint bind-space box would tighten it; no game here has needed it yet.
  (This replaces a claim that a dead `Skeleton::skinRadius` field meant animated
  meshes were culled against their bind pose. They are not — the widening has
  always been there, by a different and stricter mechanism, and the field has
  been removed.)
- **A surface override replaces numbers, not maps.** `SurfaceOverridesComponent`
  re-materialises a named surface's colour, roughness, metallic and emission.
  It deliberately does not swap the surface's textures, because that needs a
  per-override texture resolve and nothing has asked for one — HUSK's models
  carry no textures at all.

**For a game seen through a flat camera**

- **A tilemap stops at 65,536 cells, and it is decoration until it is given a collider.** The cap is
  there because a tile is four of the renderer's 80-byte vertices — the 3D
  vertex, carrying a tangent basis and four joint weights a tile never reads —
  so a filled map at the cap is 21 MB on the GPU. It is enforced where the
  cells are allocated, not where they are drawn: a resize, a write or a fill
  past it is refused and the map left as it was, because the first version
  checked only at the bake and by then the inspector had asked for sixteen
  gigabytes. A bigger world is several tilemap entities side by side, each
  culled by its own box (the Tiled importer makes them, in chunks of at most
  256 x 256 cells); a lean 2D vertex is the response if the memory matters.
  A map is SOLID when its entity has a `TilemapColliderComponent` (S35): one
  static collider whose narrowphase asks only the cells under a body, each cell
  a unit cube, a quarter-cell one-way slab or a 45 degree slope by the table the
  collider keeps for the atlas indices. The same 3D solver serves it, locked to
  a plane for a 2D game, and what it does not do is written in ARCHITECTURE.md
  7q: a slope meeting a flat cell can leave a small bump, half slopes do not
  exist, a map is one largest-axis scale, a body buried more than a cell deep in
  a map is pushed out by the nearest exposed face of its cells' extension (or, in an
  unlucky tie, by none), and the contact names the map, not the cell. A map with no collider component is exactly what it was. And a
  map's mesh is
  keyed by its entity's index, so a mesh is left behind when the entity is
  destroyed — it sits in its slot until the next map to land on that index
  replaces it, which EnTT's recycling makes soon, so the leak is bounded by
  the most maps a scene ever held at once.

**Known and written down elsewhere, repeated because they bite a game**

- A replay is scoped to ONE scene. The header names one, and a run that changes
  level part way through is not something `--replay` reproduces.
- A replay carries the pointer, its touches, and the RECTANGLE the picture was
  drawn into — so a session recorded in the editor with the panels at one width
  replays correctly with them at another. What it does not carry is anything a
  game derives from the pointer itself: a recording is a recording of INPUT, so
  a game that reads a wall clock, a random number it did not seed, or a file on
  disk still diverges, and no amount of pointer fidelity changes that.
- The state hash covers what a tick writes — transforms, bodies, script state,
  and the world's gravity and ground plane. It does not cover the rest of
  `registry.ctx()`, which is caches and pointers to subsystems, so a tick-zero
  checkpoint is necessary and not sufficient: a scene edited in a way the hash
  cannot see still replays wrongly and says nothing until the difference reaches
  a transform.
- **Which contact points a hull keeps is the C++ library's choice when the
  depths tie.** A hull resting flat on another gives every clipped candidate the
  same depth, the solver keeps the deepest four, and `std::sort` orders equal
  elements however the implementation likes: libstdc++ reorders them above
  sixteen candidates and MSVC above thirty-two. A 17-sided cap on a 17-sided cap
  therefore keeps different points, and applies them in a different order, in a
  Windows build and in a Linux one of the same game, and `kCanonical` does not
  cover a manifold that large. A stable sort would make the two agree and would
  change which points are kept - on every platform, for some manifolds - so every
  baseline holding one would have to be re-recorded. So it is a switch and not
  a default: `"StableContactOrder": true` in a scene's `Physics` block (written
  only when on, so no existing scene changes) keeps ties in the clip's own order
  on every platform, and a game turns it on when it re-records. The same goes for
  contact Exit events, which arrive in the order of a hash set that differs
  between C++ libraries: `"SortedContactExits": true` sorts them. Both are folded
  into the state hash only when on, and so are the solver's tuning numbers
  (`VelocityIterations`, `JointIterations`, `Slop`, `Correction`, `RestVelocity`,
  `BounceBurial`, `SleepLinearVelocity`, `SleepAngularVelocity`, `SleepTime`,
  `SleepWakeDistance`, `DefaultFriction`, `DefaultRestitution` and `StepHz`: each key
  is written only when it is not its default, and ARCHITECTURE.md 7b has what each is).
- **A script plugin in a folder outside the Windows ANSI code page is written for,
  and not yet built on Windows.** The plugin's path is a `std::filesystem::path`
  from `ScriptPluginPath()` (`core/ScriptPluginPath.cpp`) to the loader, which is
  `LoadLibraryW` there, so nothing converts it through the ANSI code page. The
  Linux suite loads from a folder with letters outside ASCII; the Windows branch
  has been checked for syntax only.
- **Determinism crosses compilers and C runtimes, measured on x64.**
  `test_determinism` pins the hash of four seconds of the fixture scene as one
  constant: `9336017844395371136`. At its previous value, `6794834318059694172`,
  it held on MSVC 14.50 against the UCRT and on GCC 13.3 against glibc 2.39
  (before that `881310125714727098`, until the narrowphase's face-bias fix
  changed how the scene's boxes come in to land). The friction rewrite moved
  it three more times, and the value above has been measured on GCC 13.3 and
  on Clang 18.1.3 (libstdc++), both against glibc 2.39 (28 November); MSVC has
  not yet run it. The test's comment says how each move was checked to be only
  that. The random numbers have legs of their own: `test_random` and
  `test_particles` pin tables that `tools/random_ref.py` generates in Python,
  and a physics-free soak in `test_determinism` pins twenty hashes of scripted
  entities drawing through the plugin ABI, so no solver change can move them
  (generated on GCC, agreeing on Clang, not yet run on MSVC).

  Until 10 September the two runtimes gave different numbers. The whole
  difference was libm: an `atan2f` one ulp apart on tick 29, found by logging
  every libm call on Linux and replaying each through the UCRT. So the
  simulation no longer calls libm. `DetMath.hpp` builds sin, cos, asin, atan2
  and pow from operations IEEE 754 fixes everywhere, and contraction is off
  ([the record](docs/planning/2026-09-10-cross-platform-determinism.md)).

  Two limits remain:
  - ARM64 was measured at the previous value only (CI run 43101171042, which
    cannot be dispatched again), and macOS, libc++ and Android have not been
    run. [The legs, each with who measured it and against which value, are
    a table](docs/planning/2026-11-28-measured-determinism-legs.md).
  - A game's own code that calls `std::sin` inside its tick gets its C
    runtime's last bit. The engine's own path does not.

**Deliberate, and not gaps**

Two honest limits inside features that work are written down where the code is:

a hinge spring's "critically damped never overshoots" holds where the effective
mass is the true one, and a door anchored at its edge is a little under-damped
for the number it was given; and convex decomposition splits on axis-aligned
planes only, so a shape whose natural cut is diagonal gets a worse
decomposition than it could — which is measurable, because the collider reports
how much solid it invents that the mesh does not.

Deliberately not on this list, with the reasons written down in
[ARCHITECTURE.md](ARCHITECTURE.md): swept CCD, a persistent broadphase, warm
starting and a multi-threaded solver — each with the mechanism that stands in
for it and what that mechanism gets wrong.

Instancing used to be the fifth name in that sentence, rejected at 0.44 ms of a
1.7 ms frame. It shipped once the measurement was retaken somewhere the cost
could be seen: at twenty thousand drawables the same term is 5.7 ms of an 8.2 ms
frame. The number that changed was the scene, not the technique — which is the
argument for retaking a rejection's measurement rather than re-reading it.

---

## Acknowledgements

Built on the work of others, all vendored in `third_party/`:
[GLFW](https://www.glfw.org/) ·
[GLM](https://github.com/g-truc/glm) ·
[EnTT](https://github.com/skypjack/entt) ·
[Dear ImGui](https://github.com/ocornut/imgui) ·
[ImGuizmo](https://github.com/CedricGuillemet/ImGuizmo) ·
[stb](https://github.com/nothings/stb) ·
[tinygltf](https://github.com/syoyo/tinygltf) ·
[Vulkan Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator) ·
[Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers)

## License

**The engine is free to use.** It is under the [MIT](LICENSE) licence, and
Ivan Cvetanović holds its copyright. Use it, change it, ship it, sell it —
commercially or otherwise. The one condition: the copyright notice and the
licence text travel with every copy of the engine's source, or of a substantial
part of it.

It comes with **no warranty of any kind, and no liability**: Ivan Cvetanović
takes no responsibility for anything that happens through its use, whether that
is a crash, lost work, a broken build, damaged hardware or anything else. If you
build something with it and that something breaks, that is yours to own, not the
author's.

**Made with Claude Code.** The engine was written using
[Claude Code](https://claude.com/claude-code), Anthropic's AI coding assistant.
That is stated here so nobody has to guess. It does not change the licence or
the lack of a warranty above.

The licence covers the engine's own source, shaders, branding and
documentation.

Every vendored dependency under `third_party/` is permissive too — MIT, zlib,
Apache-2.0, public domain, or for the typefaces the SIL Open Font License — and
none of them puts a condition on what you may build. Like
the engine's own licence, theirs ask for their notices to travel with copies of
them.
Attributions and full licence texts are in
[THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).

Contributions are welcome under the same licence; see
[CONTRIBUTING.md](CONTRIBUTING.md).

<div align="center">
<br>
<img src="assets/branding/supersonic-mark.svg" alt="" width="44">
</div>
