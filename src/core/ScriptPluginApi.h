#ifndef SUPERSONIC_SCRIPT_PLUGIN_API_H
#define SUPERSONIC_SCRIPT_PLUGIN_API_H

/*
 * Stable C ABI between the engine and a hot-reloadable script plugin.
 *
 * Deliberately POD-only and C-linkage. Nothing with a C++ layout, no
 * std::string, no virtuals and no ownership crosses this boundary, because the
 * plugin is unloaded and reloaded while the process keeps running: anything
 * whose layout or vtable lives in the plugin would dangle the moment the DLL is
 * freed. Scripts read and write a flat context and return.
 *
 * THE VERSION IS TWO NUMBERS, MAJOR AND MINOR (from 14), and the rules for each
 * are these.
 *
 * MAJOR, SUPERSONIC_SCRIPT_API_VERSION. Bump it on any change to a struct below
 * that is not an append (a reorder, a removed member, a changed type or width),
 * AND on any change to what an existing function answers. The second half was
 * learnt rather than designed: versions 11, 12 and 13 all left every struct
 * byte-identical and changed what a call means, which is the one kind of change
 * a plugin cannot detect for itself - and all three were the same underlying
 * move, of one more input channel from the frame onto the tick. The engine
 * refuses to load a plugin whose major differs from its own, which turns a stale
 * build into a clear log line instead of undefined behaviour. A major bump
 * invalidates every plugin built outside the tree, so it is rare and it is
 * recorded in UPGRADING.md.
 *
 * MINOR, SUPERSONIC_SCRIPT_API_MINOR. Everything that is only an addition. Inside
 * a major:
 *   - a member is only ever appended to the END of a block, and a new block only
 *     after the last pointer of the context;
 *   - no slot ever changes signature or meaning (a meaning change is a new
 *     major) - with FIVE deliberate exceptions so far, each taken as a minor and
 *     not a major, and each the owner's decision to confirm, and open:
 *       14.4 (card S9): a new number (SUPERSONIC_CURSOR_CONFINED, 3) that an
 *       existing call may answer; the alternative is that the engine answers
 *       NORMAL for it to a plugin built against an older minor;
 *       14.5 (card S1): two numbers a script reads changed without a slot changing,
 *       a trigger's Exit event reports isTrigger = 1 where it said 0, and the contacts
 *       a script reads include a kinematic body against a static trigger (the 14.5
 *       entry below; engine behaviour, which a plugin cannot tell from a signature);
 *       14.6 (card S5): destroyEntity destroys the entity AND EVERYTHING UNDER IT
 *       where it used to promote the children to roots (the 14.6 entry below);
 *       14.7 (card S3): raycast and isGrounded answer about the shapes the
 *       solver collides and no longer about the world box of each, so what an
 *       existing call answers moved for a ray near a rotated box, a capsule or a
 *       hull, for a ray that begins inside a solid, for a tie and for a collider
 *       at NaN (the 14.7 entry below lists them). No signature and no layout
 *       moved, and a plugin has no switch for the old answers. The alternative
 *       is a major bump, which refuses every plugin built before it; UPGRADING.md
 *       says what that would take;
 *       14.8 (card S2): shapeCast's resting band follows the scene's solver settings
 *       where it was a constant measured at the defaults: the same number to the bit
 *       at the defaults and wider where the settings rest a body deeper (the 14.8
 *       entry below). No signature and no layout moved;
 *   - every append bumps the minor and extends the pins at the foot of this
 *     file.
 * Every block is therefore a PREFIX of the engine's, which is what lets the
 * engine load a plugin built against an older minor: it reads only the slots it
 * knows, and they are where it left them. The engine refuses a plugin built
 * against a HIGHER minor than its own, which may call a slot that is not there.
 * A plugin may look at host->apiMinor to learn which slots the engine has.
 *
 * A plugin exports THREE symbols from 14 on, and all three are required: a
 * missing one is a refusal that names it, never a guess. SUPERSONIC_SCRIPT_PLUGIN_EXPORTS
 * (below) defines the first two from the header the plugin was compiled against, so
 * a plugin cannot report a number other than the one it was built with.
 *
 * SCOPE. Each function says when it acts, in this vocabulary:
 *   tick      - reads or writes simulation state, on the fixed tick, and answers the
 *               same on every machine: what it reads is in a recorded tick, so a replay
 *               supplies it;
 *   queued    - recorded now and applied at the tick boundary, so nothing a script
 *               does changes what a later script reads in the same pass;
 *   frame     - presentation, or the live machine: output (the log, text, visibility)
 *               and reads of state that is NOT in a recorded tick (a pointer's hover,
 *               typed text, the window's cursor mode). Never use one to decide anything
 *               in the simulation;
 *   immediate - acts at once on state the simulation also writes. These are the
 *               exceptions, are named in the text, and make the outcome depend on the
 *               order scripts and the solver ran in: setVelocity and addForce, and the aim block's look, kick, fire and spread
 *               (14.19).
 *
 * What 14 does and does not promise about the frame. No INPUT CHANNEL is a frame's value
 * read as if it were the tick's any more: the mistake behind versions 11, 12 and 13 (the
 * edges, the release, the click) and the two that 14 closes (mouseDelta, wasSubmitted) are
 * all tick. It does NOT hide the frame from a script that calls a frame function inside
 * its update, and three reads can be called there: ui->isHovered, ui->getText and
 * input->cursorMode. Each is marked frame where it is declared, answers from the last
 * frame or from the live device, and is not reproduced by a replay or a hidden run - so a
 * script that lets one of them decide what the simulation does cannot be replayed.
 */

/* offsetof, for the layout pins at the bottom of this file. */
#include <stddef.h>
#include <stdint.h>

/* Version history. A plugin built against a different MAJOR is refused; a plugin
 * built against a higher MINOR than the engine is refused.
 *  14.19 (HP14, HP7, HP1, HP10, HP8, HP4, S22a, S14, HS12) - surfaces, hit zones, projectiles, aim, ragdolls, decals, debug lines, navigation settings and an effect's fog owner for a script. Seven calls
 *       appended to the physics block after shapeCast, setNavigationOptions appended to the widgets block, setOwner appended to the effects block, and five new BLOCKS after the last pointer of the context, SupersonicScriptProjectiles (`projectiles`), SupersonicScriptAim (`aim`), SupersonicScriptRagdoll (`ragdoll`), SupersonicScriptDecals (`decals`)
 *       and SupersonicScriptDebug (`debug`).
 *       Physics: surfaceOf, surfaceId, contactSurface, raycastSurface and shapeCastSurface say what a collider is made of (HP14); raycastHitboxes and overlapHitboxes find the hit zones of a skinned
 *       character (HP7), which are not colliders, so no raycast or overlap reports them. The new record SupersonicScriptHitboxHit. All read only, on the tick; nothing of them is in the state hash.
 *       projectiles (HP1): spawn (QUEUED, as spawnPrefabEx: the projectile is made at the end of the tick and first moves in the next), and hitCount and hitAt, this tick's hits, each with who fired.
 *       aim (HP10): angles, look, kick, fire, direction and spread on an entity with a PlayerAimComponent, IMMEDIATE, on simulation state.
 *       ragdoll (HP8): activate and deactivate (QUEUED, made at the end of the tick after the spawns, in the order asked, never for a character destroyed at that boundary), isRagdoll and isPartial, and the
 *       record SupersonicRagdollActivation. A ragdoll's bodies are simulation state, so what a script does here is in the state hash as a C++ game's is.
 *       decals (HP4): place (QUEUED, Decals::Place, before the destroys so that a surface going at the same boundary takes its mark) and setMaxDistance (presentation; Stop puts back what Play found), and
 *       the record SupersonicDecal.
 *       debug (S22a step 6): line, circle, box, sphere, capsule, setDepthTested, the lines of the last tick in every windowed run; all void, nothing hashed, nothing in a run with no window.
 *       The widgets block gains setNavigationOptions (wrap, the capture, the left stick, text fields and the repeat of a held direction) with the record SupersonicNavigationOptions.
 *       The effects block gains setOwner (HS12): a unit's one-shot effect is hidden with the unit by the game's FogHider. QUEUED, presentation only.
 *       A plugin built against an earlier minor loads in an engine of 14.19 and has none of them; one built against 14.19 is refused by an older engine.
 *  14.18 (HP13; after HU4's 14.17) - the animation graph block: one new BLOCK, SupersonicScriptAnimationGraph, after the last pointer of the context (`animGraph`), four calls on an entity whose animator an
 *       animation graph drives (an AnimationGraphComponent with a graph asset, core/AnimationGraphSystem.hpp). IMMEDIATE (scope: tick): a parameter set in a tick is what this tick's animation step reads.
 *       setParameter sets a Float, an Int or a Bool (0 is false) by name; setTrigger sets a Trigger, which the next transition that reads it clears. Both answer 1 when stored and 0, changing
 *       nothing, for a token that names nothing, an entity with no graph, a graph that cannot be read, a name the graph does not declare, a value that is not finite, and setTrigger on a parameter
 *       that is not a Trigger. They act on a graph on either clock (on the frame clock it is presentation, as playClip is).
 *       getParameter answers the parameter's value (what was set, else the graph's default) and isInState answers 1 when the layer is in the state (the one a cross-fade is going to counts), but
 *       ONLY for a graph on a SIMULATED animator: on the frame clock the states and the triggers follow the frame rate, which a tick must not read, so getParameter answers `fallback` and isInState
 *       answers 0. isInState's `layer` is the layer's name, null or empty for the first.
 *       A plugin built against an earlier minor loads in an engine of 14.18 and has no animation graph block; one built against 14.18 is refused by an older engine.
 *  14.17 (HU4) - setTextKey and setTextArg, appended to SupersonicScriptUI after wasSubmitted (the block is 10 pointers). A label, a button or a field's
 *       placeholder (and, in an engine that has keys on them, a toggle's and a touch button's caption) shows the string of a key in the game's string tables
 *       (core/StringTable.hpp) instead of its literal, with {name} and {1} placeholders filled from its arguments, and a plural string chosen by the argument
 *       `count` (else the first). setText takes their key back (not a field's). Both are presentation: they
 *       change what is drawn and nothing the simulation reads, so a script may call them from a tick. A plugin built against an earlier minor loads in an
 *       engine of 14.17; one built against 14.17 is refused by an older engine.
 *  14.16 (S19; after S27's 14.15, the first of Wave 4) - the globals block (S19): one new BLOCK, SupersonicScriptGlobals, after the last pointer of the context (`globals`): named numbers and named
 *       strings that OUTLIVE A LEVEL, and the two calls a level change is made of (a scene load that says which kind it is, and whether the last one failed). The store is the engine's (core/GlobalState.hpp):
 *       it is in the registry, no scene load touches it (that is what it is for: the score, the lives left, which door the player came through), it is in the state hash while it holds an entry, so a replay
 *       that reads a global the recording did not set diverges at the next checkpoint, and the editor's Play snapshot and undo steps carry it, so Stop forgets what a play session set.
 *       IMMEDIATE, and in the simulation. The five calls on the store (hasGlobal, getGlobal, setGlobal, getGlobalString, setGlobalString) act at once, not at the end of the tick: a script that sets a global is read
 *       by the next script of the pass, in the pass's order, and by every tick after it. (Scope: tick.) A name is 1 to 64 bytes with no control character; a number is finite (a NaN or an infinity is
 *       refused); a string is at most 1024 bytes; the store holds at most 256 numbers and 256 strings, and a name it already holds is always replaceable. A refused set answers 0, changes nothing and logs
 *       one line (once for each reason, not one per tick); an accepted one answers 1.
 *       hasGlobal answers 1 for a name that holds a number and 0 otherwise. getGlobal answers the number, or `fallback` for a name that holds none. getGlobalString copies the value into `out` as getenv-and-snprintf
 *       would: it writes at most `outSize - 1` bytes and a terminating zero (nothing at all for an outSize of 0 or a null `out`), and answers the value's FULL length in bytes, so a caller that passed a buffer
 *       too small sees a length of `outSize` or more; it answers -1, writing an empty string, for a name that holds no string. A number and a string of one name are two entries. A value that holds a zero byte is
 *       cut at it by a C reader (a script's strings cannot hold one: setGlobalString takes a C string).
 *       loadSceneMode(path, mode) is loadScene (the world block, 8) with a choice: SUPERSONIC_LOAD_REPLACE (0) is the load every scene load always was and what loadScene means; SUPERSONIC_LOAD_SWITCH (1) keeps
 *       every entity that carries the PersistOnLoad tag (and everything that hangs from one) and loads the file beside it (ARCHITECTURE.md 8i). Like loadScene it is QUEUED to the end of the FRAME, after the
 *       last tick the frame ran, and the path is copied; a later request replaces an earlier one, mode included. A mode that is neither number is refused: nothing is queued and one line is logged (a typo
 *       must not pick a load by luck). A null or empty path queues nothing. Where nobody is driving a frame loop (a bare registry) it is a no-op, as loadScene is.
 *       lastLoadFailed answers 1 when the last scene load that was APPLIED failed (a missing file, a file the loader refused), 0 before any was applied and after one that worked: a script that asked for a load
 *       reads the answer to ITS request a frame later, and a failed load keeps the scene that was open. 0 where nobody is driving a frame loop.
 *       Appended as a block of its own, so that the lanes of the wave that add to other blocks do not meet in one struct. A plugin built against an earlier minor loads in an engine of 14.16 and has no
 *       globals block; one built against 14.16 is refused by an older engine.
 *  14.15 (S27; the last of Wave 3's four, after S18's 14.12, X6's 14.13 and S16's 14.14) - the effects block (S27): one new BLOCK, SupersonicScriptEffects, after the last pointer of the context (`effects`), two
 *       calls and a parameter record, for the one-shot pieces of feedback a game is made of (a hit spark, a dust puff, a pickup glint). An EFFECT is an ordinary prefab: a root entity that carries
 *       a particle emitter (X6) and usually a script that ends it, perhaps with children. playEffect(path, position, params) makes one and returns the TOKEN the root will have; stopEffect(token)
 *       ends it gracefully.
 *       QUEUED, and in the simulation. Like spawnPrefabEx (14.6) both calls are queued and applied in the `commands` step, at the END OF THE TICK THAT ASKED: the entity does not exist until
 *       then, the token (a reserved stable id) names nothing until then, and it names the root from the next tick on. The effect's entities are hashed like any entity, so they are made on a tick and
 *       end on a tick: that is why the lifetime is counted in TICKS of the fixed step and not in seconds of the frame (the built-in script `TimedDestroyScript`, parameter `Lifetime`: the root is
 *       destroyed on exactly the N-th tick it ran, a held world or a switched-off entity does not count, and a replay agrees). What the effect LOOKS like is presentation (the particles age by
 *       the dial's `worldDelta`, in no hash and no recording), so a hit-stop, a hold and a pause freeze the effect's particles together with its entities, a time scale slows both, and when it ends its particles are cut.
 *       playEffect: `params` may be null (the prefab as authored). With it, `flags` says which parts apply: SUPERSONIC_EFFECT_COLOUR (1: every emitter of the effect gets colour[0..2] as its start and
 *       end colour and its alphas are multiplied by colour[3]), SUPERSONIC_EFFECT_COUNT_SCALE (2: every emitter's capacity, rate and burst counts are multiplied by countScale, a count rounding to the
 *       nearest whole number and never to 0 from above 0) and SUPERSONIC_EFFECT_LIFETIME (4: `lifetime` seconds, read as ticks, becomes the root's `Lifetime`, and a root with no script is given
 *       the lifetime script; a root that has another script is not given one, the request is refused in the log and the rest applies). A part whose number is unusable (a NaN or infinite colour, a
 *       count scale that is not a positive finite number) is left out; an unusable lifetime is one tick. `reserved` is zero. The prefab path is copied; a path that is empty, a spawn queue that is
 *       full (the same 256 a tick as spawnPrefab and spawnPrefabEx share) and ids that have run out answer 0 and queue nothing; a prefab that cannot be read answers a token that names nothing for
 *       good, as spawnPrefabEx does.
 *       stopEffect: queued the same way, applied after the spawns of the tick (so an effect made and stopped in one tick is stopped) and before the destroys. The emitters of the effect's subtree stop
 *       emitting and the live particles finish, and the root ends on a tick, as many ticks later as its longest particle lifetime takes (rounded up, at least one): a graceful end where a
 *       destroyEntity cuts the particles at once. A second stopEffect never lengthens the first. It answers 1 when it was queued and 0 for a token that names nothing in this scene (0, a token of a
 *       scene that has been replaced); whether the entity is still there when the tick ends is not known to the caller, and a stop of an entity that has gone is nothing.
 *       NO READ: nothing says how many particles are alive or whether an effect has ended (that would be the frame's state), and a script that wants to know an effect ended listens for ENTITY_DESTROYED,
 *       which its own lifetime script emits like any destroy.
 *       Appended as a block of its own, so that the lanes of the wave that add to other blocks do not meet in one struct. A plugin built against an earlier minor loads in an engine of 14.15 and has no
 *       effects block; one built against 14.15 is refused by an older engine.
 *  14.14 (S16; Wave 3's table numbered it 14.14, after S18's 14.12 and X6's 14.13) - the camera block (S16): one new BLOCK, SupersonicScriptCamera, after the last pointer of the context (`camera`), four calls
 *       that reach the 2D camera rig (core/CameraFollow.hpp): shake, setTarget, setZoom and cut. The camera is named by the same SupersonicEntity token as everything else, and the
 *       token 0 means THE PRIMARY CAMERA (a script rarely holds its camera's token, and there is one on the screen); a token that names nothing, and a camera that has no rig, are
 *       refused without a write and answer 0. Every call answers 1 when it reached a rig and wrote, else 0.
 *       WHAT A CALL DOES. The writes are applied at once and are tick state: the rig's own update runs in the `commands` step, after every script of the tick, so a shake asked for in
 *       tick T is in the picture of tick T, and setTarget, setZoom and cut take effect in the same tick's follow. They are in the state hash (the rig's trauma, target and zoom target
 *       are folded while the component exists), so a replay that makes the same calls on the same ticks agrees and one that does not diverges. shake ADDS trauma (held to 1 at each
 *       step: shakes are folded one after the other in the order the scripts ran in, which is deterministic, so a replay folds them alike; float addition is not associative, so
 *       from a trauma that is not zero two orders can differ in the last bit); setTarget, setZoom and cut REPLACE, so two scripts that disagree about one camera in one tick leave
 *       the result to the order the scripts ran in (the pool order, which the header says depends on how components were added): keep one writer per camera.
 *       WHAT IT DOES NOT DO. It moves no camera by itself, writes no transform and no CameraComponent: the rig does, on its tick. The shake offset is presentation (the render copy of
 *       the camera, never a pointer ray unless the rig's shakeAffectsPicking is set), so what a script reads of the camera does not shake.
 *       Appended as a block of its own, so that the lanes of the wave that add to other blocks do not meet in one struct. A plugin built against an earlier minor loads in an engine of
 *       14.14 and has no camera block; one built against 14.14 is refused by an older engine.
 *  14.13 (X6; Wave 3's table gave S18 14.12, X6 14.13, S16 14.14 and S27 14.15, and the merge kept that numbering) - the emitter block (X6): one new BLOCK, SupersonicScriptEmitter, after the last pointer of the context (`emitter`), with the five
 *       calls a script needs to run a particle emitter that a scene placed: play, pause, stop, clear and burst. Every call names the emitter by the SupersonicEntity
 *       token of the entity that carries it, and does nothing for 0, for a token of an entity that is gone and for an entity with no ParticleEmitterComponent.
 *       WRITES ONLY, AND PRESENTATION. Particles are drawn, never simulated: the pool, the run's clock and the play state are updated by the FRAME's delta after the
 *       tick loop, are in no state hash and no recording, and a replay or a headless run (which has no particles) that makes these calls changes nothing it holds. So
 *       there is deliberately NO read (no isPlaying, no liveCount): an answer that depends on the frame rate must not be able to reach simulation state. A script that
 *       needs to know a burst happened knows it because it asked for it. Frame scope, like setText.
 *       What the calls mean (the same ParticleSystem calls the editor's preview row makes): play starts an idle or stopped emitter from the start of its run, and
 *       resumes a paused one; pause freezes emission AND the motion of what is alive; stop ends emission and lets the live particles finish; clear removes every live
 *       particle at once; burst(count) asks for `count` particles on the emitter's next update (a paused emitter keeps them waiting, a stopped or idle one throws them
 *       without starting; the requests add up and saturate; a count of 0 or less is nothing). An emitter whose `playOnAwake` is true starts itself in Play without any
 *       call, as every emitter did before this block; `playOnAwake` false waits for play.
 *       Appended as a block of its own, so that the lanes of the wave that add to other blocks do not meet in one struct.
 *       A plugin built against an earlier minor loads in an engine of 14.13 and never sees the block; one built against 14.13 is refused by an older engine, so its
 *       ctx->emitter is the engine's and is not null (a script that tests it anyway, as the samples do, is only careful).
 *  14.12 (S18) - the animation gameplay block: one new BLOCK, SupersonicScriptAnimationEx, after the last pointer of the context (`animationEx`), and the struct
 *       SupersonicAnimationEvent it reads events into. It holds THREE things, each documented where the block is declared:
 *         - TWEENS (tweenStart, tweenStop, tweenIsActive, tweenIsFinished): a value moved from `from` to `to` over a duration of SIMULATION seconds through one of the 31
 *           easing curves of core/Easing.hpp (kind 0 is linear, then 1 + 3 * family + mode: the numbers are the ABI's and never change), on a position, rotation, scale, material
 *           tint, camera ortho height or one named script state value. The tween runs on the tick, so a replay reproduces it and it is in the state hash while it exists (a
 *           scene that never starts one hashes as before). Scope: tick.
 *         - SPRITE CONTROL (spritePlay, spriteStop, spriteRestart, spriteSetFrame, spriteIsFinished): the flipbook's own hashed state, written on the tick as any script write is.
 *           Sprite animation was not in the ABI at all. Scope: tick.
 *         - SPRITE EVENTS (spriteEventCount, spriteEventAt): the cells the tick's flipbook step ENTERED that the scene authored an event on, and the tick a non-looping run stopped
 *           on its last cell, read BY QUERY as contacts are (not a callback, not through the event queue: see core/AnimationEvents.hpp for why). Derived from hashed state, so a
 *           replay produces the same list from any checkpoint. Scope: tick.
 *       There is NO skeletal read in the block, and that is a decision and not a gap (the block's first form had three, skeletalEventCount, skeletalEventAt and
 *       animatorIsFinished, which S18's review pass took out before 14.12 left the branch). A script runs only inside a tick, and skeletal animation runs on the FRAME clock, outside
 *       the hash and the replay: what a tick read of it was the list of the previous frame, which a frame of no tick never showed it, a frame of two showed twice, and a
 *       headless run did not have. A sound played from it (the use the header advertised) entered the audio ledger, which the hash folds, so the hash became a function of the
 *       frame rate. Skeletal events and a clip's `finished` are for a LAYER's OnUpdate (the frame's callback), through AnimationEvents::skeletal and AnimatorComponent::finished,
 *       and a tick script gets none of it, as it gets no audio device state and no window focus.
 *       Sockets (BoneAttachComponent) need no script call: they are a scene component the engine resolves after the frame's poses.
 *       Appended as a block of its own, as the audio and widgets blocks were, so that the lanes of a wave that add to other blocks do not meet in one struct. NO existing slot
 *       changed signature or meaning. A plugin built against an earlier minor loads in an engine of 14.12 and has no animationEx block; one built against 14.12 is refused by an
 *       older engine.
 *  14.11 (S14; see the 14.10 entry for how the Wave 2 merge numbered the lanes' minors, audio 14.9, input 14.10, ui 14.11) - the widgets block (S14): one
 *       new BLOCK, SupersonicScriptWidgets, after the last pointer of the context (`widgets`), and the event kind SUPERSONIC_EVENT_UI_VALUE_CHANGED (3). The
 *       value widgets are the toggle (a checkbox, or one of a radio group) and the slider; their VALUES are read and written here (isChecked, setChecked,
 *       getValue, setValue), a CHANGE by the player or by a navigation key is heard for exactly one tick (wasChanged, and the event the tick after), setEnabled
 *       and setFocus act on them and on a button, setNavigation turns the pad and keyboard navigation on and off, uiScale and setUiScale are the player's own
 *       factor on the UI's size, and setImage changes the picture of an image element. All of it polled, as the world block's comment argues (a callback would be a
 *       second entry point to re-resolve on every reload).
 *       WHAT IS REPLAY-SAFE. A widget's value and its change are part of what a tick is handed: the recording keeps them (the `uiv` segment) and a replayed tick
 *       installs them, so isChecked, getValue and wasChanged answer the same on a replay whatever the watcher did with the mouse. Hover, a field's text, a submit and
 *       the focus are LIVE UI state that is not recorded: a script must not put them into simulation state, which is why there is no hasFocus.
 *       ONE MEANING FIXED, not changed: ui->setVisible now also covers a text field, an image, a shape, a stack, a toggle and a slider, which it silently
 *       ignored (a call that did nothing for them now does what its name says; no layout moved).
 *       Appended as a block of its own and not to the ui block, so that the lanes of the wave that add to other blocks do not meet in one struct.
 *       A plugin built against an earlier minor loads in an engine of 14.11 and has no widgets block; one built against 14.11 is refused by an older engine.
 *  14.10 (S12; the plan's table gave the input appends 14.11 and the audio block 14.10, and S6's remainder 14.9, none of which had landed: the Wave 2 merge numbered
 *       the lanes' minors in the order of their blocks, audio 14.9, input 14.10, ui 14.11) - three calls appended to the INPUT block after cursorMode (slots 8, 9 and 10; the block goes from 8 pointers to 11):
 *       padConnected(opaque, pad) -> int, rumble(opaque, pad, low, high, seconds) -> void and vibrate(opaque, seconds, strength) -> void.
 *       padConnected is a TICK query: it answers whether the pad in slot `pad` (0 to 3, the slots RawInputState::pads names) was connected in the
 *       tick's recorded input, from the recording on a replay and from the frame's snapshot live; 0 for any number outside 0 to 3. A script that wants
 *       "player 2 is here" calls it, and what a game binds to a slot is named in the input map (a .inputmap file under assets/input), so per-player scripts read named
 *       actions such as P2Jump and need no ABI field. rumble and vibrate are OUTPUTS and RETURN NOTHING, deliberately: a tick that could learn whether a
 *       motor exists or ran would branch on the machine it runs on, and a replay is the same tick on another. A request is dropped, silently, for a
 *       slot with no pad or a pad that cannot rumble, for NaN, for no length or no strength, while a recorded tick is replayed and in a hidden run;
 *       `low` is the heavy motor and `high` the light one, 0 to 1, `seconds` is held to 10 and counted on the frame clock while the window has focus. vibrate is the device's own motor (a phone's), Android only, a
 *       no-op elsewhere. Whether a pad CAN rumble is not on this table: it is a fact about the machine (Input::PadCanRumble, for menus). A plugin built
 *       against 14.9 or earlier loads in an engine of 14.10 and has no pad calls; one built against 14.10 is refused by an older engine. No existing call
 *       changed meaning.
 *  14.9 (S11; see the 14.10 entry for how the Wave 2 merge numbered the lanes' minors): the audio block, one new BLOCK, SupersonicScriptAudio, after the last pointer of the context
 *       (`audio`, slot 13), of ELEVEN pointers: `opaque` and ten calls. A script plays a sound by path (play, or playAt a place in the world), stops it (with a fade), changes
 *       its volume (with a fade) and pitch, pauses it, seeks it, asks whether it is still playing and whether it finished, and sets a group's volume. Every call is made through
 *       the AUDIO LEDGER (core/AudioLedger.hpp), never through the audio engine: THE HANDLE IS A NUMBER THE LEDGER MINTS (a plain counter that starts at 1 and starts again at every
 *       scene load, Play, rewind and recording or replay start), not a device voice id, and `isPlaying` and `wasFinished` are answered from the tick clock and the clip's length and
 *       from nothing a sound card does, so a script may BRANCH on them and a replay still reproduces, on a machine with another device, other buffer sizes or none at all. That is
 *       the whole reason the block exists, and the rule a plugin author must keep: read audio through this block and never time a branch on what you hear. 0 is "no sound": a
 *       call that cannot start one (a null or empty path, a path over 4096 bytes, a ledger holding 256 live sounds, a position that is not finite) returns 0, and every call that takes a
 *       handle is inert for 0, for a handle that was never minted, and for one that has ended. Strings are copied before the call returns. `wasFinished` is a one-tick EDGE, as
 *       `wasPressed` is: true in exactly the tick after the one the sound finished in, then the handle is retired. Calls are queued for the engine and heard at the next frame
 *       (presentation), and are legal anywhere in the pass.
 *       The block takes the registry as its `opaque`, like the other blocks that carry no binding. A plugin built against 14.8 or earlier loads in an engine of 14.9 and has no
 *       audio block; one built against 14.9 is refused by an older engine, naming both numbers. No existing slot changed signature or meaning.
 *  14.8 - the character block (S2): one new BLOCK, SupersonicScriptCharacter, after the last pointer of the context (`character`, slot 12), and the
 *       record it fills, SupersonicCharacterState (72 bytes, the 64-bit token at offset 64, no padding on any ABI). move walks a kinematic character
 *       through the world by the controller of core/CharacterController.hpp (collide-and-slide on the shape casts, slopes, floor snap, step offset,
 *       platform carry, push) and answers what it touched; moveKinematic is PhysicsSystem::MoveKinematic (a platform), addImpulse and
 *       addImpulseAtPoint are the engine's impulses (not addForce, which feeds a kinematic body a velocity nothing integrates and stays as it is),
 *       trySetHeight is a crouch. `deltaTime` of move and moveKinematic is THE GAME TICK, the number ctx->deltaTime already is.
 *       THE OWN-ENTITY RULE. ScriptEngine copies a script's transform into the context before the call and writes the context back over the transform
 *       after the LAST script of the pass, so a move the engine made to the script's OWN entity inside the call would be overwritten by the stale
 *       position. The engine therefore keeps the two coherent for the entity the script is running as: before move or moveKinematic acts on it, the
 *       context's position, rotation and scale are pushed into the transform (so a teleport the script just made is where the controller starts), and
 *       after it the transform is pulled back into the context. A script writes ctx->position and calls move in either order and the position it
 *       sees afterwards is the moved one. No plugin-author step. A call on ANOTHER entity writes the registry at once (as setPosition does not: that
 *       one is queued), and an entity that has a script of its own copies its transform in at its own turn, which is pool order: do not rely on it.
 *       Calls are legal inside the pass (they change no structure).
 *       ONE ANSWER MOVED AT NON-DEFAULT SETTINGS, the fifth deliberate exception to "no slot changes meaning" (see the list above): shapeCast's resting band
 *       (a start within it is touching and not overlapping) was a constant, 12 mm, measured at the default solver settings; it follows the scene's settings now
 *       (PhysicsSystem::RestingBand: slop, correction, step rate and gravity), and is that constant, to the bit, for a scene at its defaults and for one with a
 *       smaller slop. A scene whose slop was 2 cm used to answer an OVERLAP at fraction 0 to every shapeCast from a body at rest; it answers touching.
 *       A plugin built against 14.7 or earlier loads in an engine of 14.8 and has no character block; one built against 14.8 is refused by an older engine.
 *  14.7 - the query layer (S3) and the shape cast (X1): three calls appended to the physics block after S1's four (slots 7, 8 and 9),
 *       S3's raycastAll and overlap with the two POD records
 *       they fill (SupersonicScriptRayHit, 40 bytes, and SupersonicScriptShape, 48) and their constants. raycastAll is every
 *       collider a ray meets, ONE hit per entity, nearest first (ties in the engine's gather order), cut to the nearest
 *       `capacity`; overlap is the entities a sphere, a capsule or a box overlaps, in the gather order, cut to `capacity`.
 *       Both take a layer mask, an entity to ignore and SUPERSONIC_QUERY_* flags, and write into arrays the plugin owns. Nothing
 *       that 14.6 declares moved. WHAT TWO EXISTING CALLS ANSWER MOVED, and this entry says so rather than leave it to be
 *       found: raycast and isGrounded answer about the shapes the SOLVER collides (an oriented box, a true capsule, a hull's
 *       faces) where they answered about the world bounding box of each, so a ray that passes the empty corner of a rotated
 *       box or the chamfer of a hull no longer hits it; a ray that begins INSIDE a solid reports distance 0 with the normal
 *       opposite the ray for every shape (a sphere used to answer its far surface and a box a +x normal); two hits at exactly
 *       the same distance go to the collider gathered first; and a collider at NaN is no longer hit by every ray. The card
 *       took that as a minor and not a major (the header's own rule above says a change to what a call answers is a major):
 *       the calls mean what they always said, nearest solid along a ray and solid under a foot, and answer it truthfully now.
 *       WHETHER THAT READING STANDS IS THE OWNER'S, the same open question as 14.4's cursor constant. A plugin built against
 *       14.6 or earlier loads in an engine of 14.7 and sees the exact answers; one built against 14.7 is refused by an older engine.
 *       X1 (shape casts) appends the third, shapeCast, and its record SupersonicScriptShapeHit (48 bytes, the 64-bit token at offset 40):
 *       translate a sphere, a capsule or a box along a motion and get the first thing it touches - the fraction, the point ON the target, the
 *       normal toward the shape, and whether it began inside. It uses the engine's default resting band (a start within it is touching, not overlapping: a FIXED 12 mm at 14.7, which did not follow a scene's slop, and from 14.8 the band of the scene's own solver settings, never less than 12 mm; SUPERSONIC_QUERY_SKIP_INITIAL_OVERLAP skips the targets it began inside) and takes no accept hook.
 *       S3 and X1 were written on one branch as 14.5 with the sixth pointer added after the fifth without a bump, which left a window in which
 *       an engine with five physics slots and one with six both answered "14.5" and the gate could not tell them apart. They landed here together
 *       and behind S1's and S5's numbers, so the window is closed: an engine of 14.7 has all ten physics slots, and one of 14.6 or earlier is the
 *       only other thing a plugin meets, which the gate refuses by name.
 *  14.6 - [S5] spawn that answers, activation, and a destroy that takes the subtree. (Written as 14.5, and renumbered when it was merged
 *       after S1's 14.5: this entry was its own block so that the merge was a renumbering and not a rewrite.)
 *       NEW, appended to the END of the world block (SupersonicScriptWorld, 14 slots to 17, after S1's contactAtEx): spawnPrefabEx, which returns the TOKEN
 *       the spawned root will have (the engine reserves its stable id when the spawn is queued, so a script can name the thing it
 *       spawned before it exists: setActive it, setPosition it, remember it); setActive, QUEUED like spawn, destroy and setPosition,
 *       which switches an entity and everything under it on or off (an inactive entity is absent to the simulation and to the
 *       drawing: ARCHITECTURE.md, Activation); and isActive (activeInHierarchy, as the pass began). spawnPrefab, whose slot is
 *       unchanged, still returns nothing.
 *       ONE MEANING CHANGE INSIDE THE MINOR, and the second deliberate exception after 14.4's cursor value to "no slot ever changes
 *       meaning": destroyEntity now destroys the entity AND EVERYTHING UNDER IT. It used to promote the children to roots where they
 *       stood, which is still the editor's "Delete (keep children)" and is no longer what a script gets; a plugin that wants the
 *       children to survive must not destroy their parent (a queued setParent arrives in a later minor). A plugin cannot detect this
 *       by itself, which is why the major's rule says to bump the major for it; whether it stands is the owner's (the card's open
 *       question 1; default: cascade, as Unity and Godot do, with no switch), and the alternative is a new slot for the cascading
 *       destroy with destroyEntity left as it was. Neither game uses either call. A plugin built against 14.5 or earlier loads in an
 *       engine of 14.6 and reads a prefix of the world block; one built against 14.6 is refused by an older engine, which has
 *       not the three slots.
 *  14.5 - S1's physics and world appends (S3 and X1 took 14.7 and S2 took 14.8; this minor is S1's alone). Physics gains FOUR slots:
 *       raycastEx (raycast with a layer mask and a triggers flag), isGroundedEx (isGrounded with a layer mask), layerMask (a collision layer's mask by the name
 *       the scene gave it) and ignoreCollision (two entities pass through each other). World gains contactAtEx (contactAt with where the pair touched, how hard
 *       and how fast it was closing). The old raycast, isGrounded and contactAt keep their meaning exactly (every layer, triggers off for the two queries, no
 *       point): no slot changes signature inside a major, so the new arguments are NEW slots and a plugin built against 14.4 loads in an engine of 14.5. Two
 *       numbers a plugin can read changed meaning without a slot changing, and each is a behaviour of the ENGINE (UPGRADING.md has both): a trigger's Exit
 *       event reports isTrigger = 1 (it said 0), and the contacts a script reads include a kinematic body against a static trigger. Nothing that 14.4
 *       declares moved: a plugin built against 14.4 loads in an engine of 14.5, and one built against 14.5 is refused by an engine of 14.4.
 *  14.4 - the Confined cursor (S9): SUPERSONIC_CURSOR_CONFINED, 3, a value cursorMode may now answer and setCursorMode
 *       accept, for a visible pointer fenced inside the window (a strategy game's edge scroll that must not lose the
 *       pointer to the title bar or a second monitor). No struct and no slot changed: only the numbers a mode call may
 *       carry. A plugin built before 14.4 never asks for 3, and sees 3 only if something other than itself (a C++ layer,
 *       --cursor-mode) put the pointer there: it is a visible pointer, so treat any answer other than NORMAL as "not
 *       free" and nothing else. A plugin built against 14.4 is refused by an engine of 14.3, which would ignore its 3.
 *       Nothing that 14.3 declares moved: a plugin built against 14.3 loads in an engine of 14.4.
 *  14.3 - the random block (S8), appended to the context after the time block: four draws from a NAMED
 *       stream - unit, range, intRange, chance - each taking the stream's name and a perEntity flag. A
 *       shared stream (perEntity 0) is one sequence for everybody that names it; perEntity != 0 is the
 *       stream of the entity being updated, which the ENGINE keys by that entity's identity (its stable
 *       id), so a script never passes a salt and never sees a handle. The generator and every conversion
 *       are the engine's own integer arithmetic, the same numbers on every machine and library, and every
 *       stream is in the engine's state hash from its first draw. Nothing that 14.2 declares moved or
 *       changed meaning: a plugin built against 14.2 loads in an engine of 14.3.
 *  14.2 - the time block (S7), appended to the context after the events block: three REQUESTS on the
 *       game's pacing dial, each of which expires by itself - set the time scale (held to 1/16 to 16, never
 *       0), request a hit-stop (real seconds, the longer wins), request a counted world hold (ticks the engine
 *       pays down, accepted only inside a tick). Deliberately no pause, no indefinite hold, no getter and no
 *       unscaled time: a script runs inside a tick, where a stop nothing can release, or a read of pacing
 *       state, would let the simulation depend on something a replay does not carry. Nothing that 14.1
 *       declares moved or changed meaning: a plugin built against 14.1 loads in an engine of 14.2.
 *  14.1 - the lookup and events blocks (S6), appended to the context after the log block: find an
 *       entity by name or by group, read its name, put it in a group or take it out (queued); and
 *       one tick's signals between parts of a game - a name's id, emit (queued, legal only from
 *       tick code), the events delivered THIS tick and how to read them. The event kinds USER 0,
 *       ENTITY_DESTROYED 1 and SCENE_LOADED 2, and the 40-byte SupersonicEvent record. Nothing
 *       that 14.0 declares moved or changed meaning: a plugin built against 14.0 loads in an
 *       engine of 14.1 and reads a prefix of the context.
 *  14.0 - the first minor of 14. Every entity parameter and result is a 64-bit
 *       SupersonicEntity token (a stable id plus the scene's generation; 0 means
 *       none; a destroyed entity reads as 0), and the context's entityId is one,
 *       at offset 48 (reserved0 holds 44). Three meanings changed with it:
 *       input->mouseDelta is the movement since the previous TICK, not this
 *       frame; ui->wasSubmitted is the tick's submit; and a script's own
 *       position, rotation and scale are written back after the LAST script of the
 *       pass, so no script can read a transform another script has already
 *       changed this tick. New: world entityValid, getPosition, getWorldPosition
 *       and setPosition (queued), a log block, SupersonicScriptPluginMinor and
 *       host->apiMinor, and the unconditional layout pins below.
 *  13 - ui->wasClicked answers about the tick, as the keyboard edges already
 *       did. No struct changed. A click was computed once per frame and read
 *       inside the tick, so a frame running no tick dropped it and a frame
 *       running three did the button's action three times.
 *  12 - wasReleased answers about the tick, as wasPressed already did. No
 *       struct changed. Version 11 moved scripts onto the tick and rescoped
 *       wasPressed with them, and left wasReleased reading the frame - so the
 *       two halves of one gesture were scoped differently and a charge-and-fire
 *       script dropped its shot or fired it three times.
 *  11 - scripts run on the fixed tick. No struct changed: deltaTime became the
 *       tick length rather than the frame's, and wasPressed became the tick's
 *       edge rather than the frame's.
 *  10 - added getText and wasSubmitted to SupersonicScriptUI.
 *   9 - added mouseDelta and the cursor mode to SupersonicScriptInput.
 *   8 - added loadScene to SupersonicScriptWorld.
 *   7 - added SupersonicScriptWorld: contacts, spawn/destroy, velocity.
 *   6 - added SupersonicScriptData: authored parameters and per-entity state.
 *   5 - added the UI block.
 */

/* THE MINORS THAT FOLLOW 14.0, by owning card: the plan's contract for who appends what, and
 * in what order. 14.1 to 14.4 have landed, and 14.5 (S1's slots), 14.6 (S5's), 14.7 (S3's and X1's), 14.8 (S2's), 14.9 (S11's audio block), 14.10 (S12's pad calls), 14.11 (S14's widgets block), 14.12 (S18's animation block), 14.13 (X6's emitter block), 14.14 (S16's camera block), 14.15 (S27's effects block), 14.16 (S19's globals block), 14.17 (HU4's two ui slots), 14.18 (HP13's animation graph block) and 14.19 (surfaces and hit zones in the physics block, navigation settings in the widgets block, an effect's fog owner in the effects block and the projectiles, aim, ragdoll, decals and debug blocks); they are filed in the history above, and no further minor
 * is assigned. The rules every one obeys are the ones at the top of this file: entity-valued parameters
 * are SupersonicEntity, no existing slot changes signature or meaning, members are only appended. The
 * final number of a minor is assigned when its card merges; the function names, signatures and
 * units belong to the card that appends them, and are filed in the history above when it does. A
 * card appends WITHOUT bumping the major.
 *
 *  14.1 [S6]  LANDED    lookup and events blocks. Event kinds USER 0, ENTITY_DESTROYED 1,
 *                       SCENE_LOADED 2.
 *  14.2 [S7]  LANDED    the time block: setTimeScale, requestHitStop, requestWorldHold. The plan filed
 *                       S7's and S8's blocks as one minor ("14.2 [S7, S8], one block each"); S7 landed
 *                       first and took 14.2, so S8's block took the next number.
 *  14.3 [S8]  LANDED    the random block: unit, range, intRange and chance over a named stream, shared or
 *                       the calling entity's own. Every row below moved down by one when it landed, as each
 *                       does when the one before it lands.
 *  14.4 [S9]  LANDED    the Confined cursor: SUPERSONIC_CURSOR_CONFINED, 3. The table assigned S9 no minor; its constant
 *                       changes what an existing call may answer, so it took the next free one, and every row below
 *                       moved down by one, as each does when the one before it lands.
 *  14.5 [S1]  LANDED    physics and world appends: new slots raycastEx, isGroundedEx, layerMask, ignoreCollision and
 *                       contactAtEx (raycast, isGrounded and contactAt stay as they are). The plan filed S1, S3, X1
 *                       and S2 under one minor; S1 took 14.5, S3 and X1 together took 14.7, and S2 took 14.8.
 *  14.6 [S5]  LANDED    the world block's spawnPrefabEx (the token of the spawned root), setActive (queued) and isActive,
 *                       and destroyEntity taking the subtree (a meaning change taken as a minor, see its entry). The
 *                       table assigned S5 and S6 one minor for these and for setParent, parentOf and childrenOf; S5
 *                       landed first, and S6's remainder is below. S5 wrote its entry as 14.5 and became 14.6 when it
 *                       was merged after S1's: only the number changed.
 *  14.7 [S3, X1] LANDED the query layer and the shape cast: raycastAll, overlap and shapeCast, appended to the physics block
 *                       after S1's four (slots 7, 8 and 9), and what raycast and isGrounded answer (a meaning change taken as a
 *                       minor, see its entry). S3 and X1 landed together, so they share the number; both wrote their entries as
 *                       14.5 on their own branch and became 14.7 when they were merged after S1's and S5's.
 *  14.8 [S2]  LANDED    the character block: move, moveKinematic, addImpulse, addImpulseAtPoint and trySetHeight, a new block after the last pointer of the
 *                       context (`character`), with the own-entity coherence rule (the 14.8 entry above). S2 took the number the table gave it.
 *  14.9 [S11] LANDED    the audio block (handles come from the AudioLedger, never a
 *                       device voice id; wasFinished is a one-tick edge). The table gave it 14.10 together with S10 and an
 *                       AUDIO_FINISHED event kind; S10 added no slot, and S11 did not add the event kind (the one-tick edge of
 *                       wasFinished is the answer a tick can use; an event would be a second, and a replay would have to hold both).
 *  14.10 [S12] LANDED   input appends: padConnected, rumble and vibrate (outputs that return nothing), slots 8 to 10 of the input block. The table gave
 *                       them 14.11 with S13 and S14; no hasFocus or isFocused, because focus is live state that is not recorded.
 *  14.11 [S14] LANDED   the widgets block (value widgets, setImage, the navigation switch and the player's UI scale) and the UI_VALUE_CHANGED event
 *                       kind (3), one block of its own after the audio block. S13 added no ABI.
 *  (S6's remainder, world append setParent (queued) and lookup appends parentOf and childrenOf, held 14.9 in this table until S11's audio block took the number;
 *                       it has not landed, and takes the next free minor when it does.)
 *  14.12 [S18] LANDED   the animation gameplay block (tween start and stop, sprite play, stop, restart and set-frame, sprite events read by query, and
 *                       `finished` for a flipbook; no skeletal read, see the 14.12 entry above), a new block after the widgets block. The plan filed S18's animation events, sockets
 *                       and tween as "later still"; the Wave 3 plan numbered it 14.12, ahead of X6's 14.13 and S16's 14.14 (the merge kept all three) and of S27, which took 14.15 when it landed. The event
 *                       KINDS for animation events are not event-queue kinds: an animation event is read by query, not delivered through events->at.
 *  14.13 [X6]  LANDED   the emitter block (play, pause, stop, clear, burst by the token of the entity that carries the emitter), one block of its own after the animation
 *                       block. Wave 3's table gave 14.12 to S18, 14.13 to X6, 14.14 to S16 and 14.15 to S27 (whose animation-event glue does not use this block: it queues effect spawns and cue requests on the engine's own side).
 *  14.14 [S16] LANDED   the camera block (shake, setTarget, setZoom and cut on a 2D camera rig; token 0 is the primary camera), a new block after the emitter block; see the 14.14 entry above.
 *  14.15 [S27] LANDED   the effects block (playEffect with colour, count and lifetime parameters, and stopEffect), a new block after the camera block; see the 14.15 entry above. Animation
 *                       events drive it without a script: an event named `fx:<prefab>` plays an effect and `cue:<cue>` sounds a cue (core/AnimationFeedback.hpp), which is the engine's, not a slot.
 *  14.16 [S19] LANDED   the globals block (named numbers and strings that outlive a level, a scene load that says Replace or Switch, and whether the last load failed), a new block after the
 *                       effects block; see the 14.16 entry above.
 *  14.17 [HU4] LANDED   the ui block's setTextKey and setTextArg (a label, button or field shows a string of the game's tables), appended after wasSubmitted; see the 14.17 entry above.
 *  14.18 [HP13] LANDED  the animation graph block (setParameter, setTrigger, getParameter and isInState on an animator a graph drives), a new block after the globals block; see the 14.18 entry above.
 *  14.19 [HP14, HP7, HP1, HP10, HP8, HP4, S22a, S14, HS12] LANDED  surface and hit zone queries appended to the physics block (slots 10 to 16), setNavigationOptions to the widgets block, setOwner to
 *                       the effects block, and the projectiles, aim, ragdoll, decals and debug blocks after the animation graph block; see the 14.19 entry above.
 *  [S20] NO MINOR       S20 (save-game and player settings) took none: a slot is written and restored by a game's C++ layer
 *                       (core/SaveGame.hpp). A script-facing save or load waits for a game that needs it, and takes the next free minor then.
 * Later still, as further minors and in no wave of the plan yet: S9 window and fullscreen;
 * S24 path queries. */
#define SUPERSONIC_SCRIPT_API_VERSION 14
#define SUPERSONIC_SCRIPT_API_MINOR 19

/* An entity, as a script holds one: 64 bits, and OPAQUE. Bits 0-52 are the entity's
 * stable id (core/EntityIds.hpp), bits 53-62 are which scene it belongs to, and bit 63
 * is zero. 0 means no entity. A script compares tokens for equality, and only within
 * one scene: a token made in a scene that has since been replaced (a load, an undo, a
 * stop) names nothing, so a script does not keep one across the scene-loaded event.
 *
 * Every function below that takes one answers "no such entity" for a token that
 * names nothing - a destroyed entity, a token of an old scene, a number a script made
 * up - exactly as it answers for 0. A destroyed contact partner reads as 0.
 *
 * The scene field is 1 + generation % 1023, so a token is recognised as old for 1022
 * scene replacements after it was made and then, on exactly the 1023rd, can name the
 * entity of the same id in the scene that has come round (every undo, redo, Stop and
 * load is one replacement, so a long editor session gets there). Accepted, as EnTT's
 * 4096 handle versions are: it takes a token held across a thousand scenes, which is
 * the thing not to do. Hold one for the tick, or at most for the scene.
 *
 * It replaces the unsigned int of versions 5 to 13, which was the EnTT handle and could
 * not tell a destroyed entity from the one that took its slot. The old "none" of
 * 0xFFFFFFFF is gone: it is not a token and names nothing. */
typedef uint64_t SupersonicEntity;
#define SUPERSONIC_ENTITY_NONE ((SupersonicEntity)0)

/* Cursor modes, matching Supersonic::CursorMode. Plain ints because everything
 * across this boundary is POD, and named here so a plugin does not have to
 * remember which number means which.
 *
 * LOCKED is the one a mouse-look game wants: the pointer is hidden and held, so
 * it cannot reach the edge of the screen part-way through a turn. */
#define SUPERSONIC_CURSOR_NORMAL 0
#define SUPERSONIC_CURSOR_HIDDEN 1
#define SUPERSONIC_CURSOR_LOCKED 2
/* 14.4 (S9). The pointer stays VISIBLE and cannot leave the window's client area: the mode of a game that scrolls at the
 * screen edge. It keeps its real window coordinates. The engine's two vetoes (the host, the window's focus) apply to it as
 * to the others, so cursorMode answers 3 only while it is really in force, and 0 while it is held back with the request
 * kept. setCursorMode(3) in an engine older than 14.4 is ignored, like any number it does not know. */
#define SUPERSONIC_CURSOR_CONFINED 3

/* Log levels for SupersonicScriptLog::message. An unknown level is logged as the nearest
 * one rather than dropped: below the first is TRACE and above the last is ERROR. */
#define SUPERSONIC_SCRIPT_LOG_TRACE   0
#define SUPERSONIC_SCRIPT_LOG_INFO    1
#define SUPERSONIC_SCRIPT_LOG_WARNING 2
#define SUPERSONIC_SCRIPT_LOG_ERROR   3

#if defined(_WIN32)
#  define SUPERSONIC_SCRIPT_EXPORT __declspec(dllexport)
#else
#  define SUPERSONIC_SCRIPT_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
#  define SUPERSONIC_SCRIPT_EXTERN_C extern "C"
#else
#  define SUPERSONIC_SCRIPT_EXTERN_C
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Input, exposed to scripts as function pointers rather than as a snapshot
 * struct.
 *
 * The pointers are ENGINE functions, so unloading the plugin cannot dangle
 * them - the direction that matters here, since the plugin is the thing that
 * gets swapped. Names are passed as plain const char*, which keeps the
 * boundary POD and means adding an action needs no ABI change at all.
 *
 * Scope: tick for isDown, wasPressed, wasReleased, axis and mouseDelta: the tick's
 * snapshot of the devices, which is what a recording stores and a replay supplies. The
 * edges (wasPressed, wasReleased) are handed to one tick; so is mouseDelta from 14.
 * Scope: frame for setCursorMode and cursorMode, which act on and ask about the window
 * and the editor's viewport: live, not recorded, and absent from a hidden or replayed run
 * (see their own notes). */
typedef struct SupersonicScriptInput {
    void* opaque;
    int   (*isDown)(void* opaque, const char* action);
    int   (*wasPressed)(void* opaque, const char* action);
    int   (*wasReleased)(void* opaque, const char* action);
    float (*axis)(void* opaque, const char* axis);

    /* How far the mouse moved since the PREVIOUS TICK, in pixels, y growing downward:
     * every pixel since the last tick asked, handed whole to one tick and zero to the
     * ticks after it in the same frame. Before 14 this was the frame's movement, which a
     * frame running three ticks handed to all three and a frame running none handed to
     * nobody, so a look turned by an amount that depended on the refresh rate. A replayed
     * tick reads the recorded value.
     *
     * Not an axis: an axis is bipolar and clamped to -1..1, which is right for
     * a stick and wrong for a mouse, where the magnitude IS the movement and
     * there is no maximum. Without this a script could read every button on the
     * mouse and not one thing about where it went, so nothing a plugin could
     * write was able to look around. */
    void  (*mouseDelta)(void* opaque, float outDelta[2]);

    /* Ask for the pointer to be hidden, held, or given back. One of the
     * SUPERSONIC_CURSOR_* values above; anything else is ignored.
     *
     * A REQUEST. The editor takes the pointer back between plays and whenever
     * its viewport is not focused, and losing the window releases it outright -
     * otherwise a game that locked the pointer and offered no way out would trap
     * whoever ran it. The request is remembered across all of that, so a script
     * sets it once rather than fighting to hold it.
     *
     * cursorMode reports what is actually in force, which is what a script
     * should test before treating mouseDelta as a look.
     *
     * Both are scope FRAME. cursorMode reads the live window and viewport focus, which a
     * recording does not hold: a script that moves the simulation only while it answers
     * LOCKED (the sample's MouseLookScript) does nothing in a hidden or replayed run, and
     * a replay of it is a replay of no motion. Gate on mouseDelta alone, or on a parameter
     * of the script, if what it does must reproduce. */
    void  (*setCursorMode)(void* opaque, int mode);
    int   (*cursorMode)(void* opaque);

    /* --- appended in 14.10 (S12), after cursorMode ---------------------------------------- */

    /* Whether the pad in slot `pad` (0 to 3) is connected, as the TICK saw it: live, the frame's snapshot of the devices; replayed, the recorded
     * mask (so a replay is told what the recording saw, not what is plugged in on the machine that plays it back). 0 for a number outside 0 to 3.
     * Scope: tick, like isDown. Which pad a SLOT is, is the engine's (a pad keeps its slot while it stays connected). */
    int   (*padConnected)(void* opaque, int pad);

    /* Ask the pad in slot `pad` to shake: `low` is its heavy motor, `high` its light one, each 0 to 1, for `seconds` (at most 10). A later request for
     * the slot replaces the earlier; no strength at all is a stop. An OUTPUT: it returns nothing, and nothing a tick can read changes. A request for a
     * slot with no pad, for a pad with no motor the engine can drive, with a NaN in it, during a replay or in a hidden run is dropped without a word. */
    void  (*rumble)(void* opaque, int pad, float low, float high, float seconds);

    /* The device's own motor (a phone's), `strength` 0 to 1 for `seconds` (at most 10). An output, as rumble is; Android only, a no-op elsewhere. */
    void  (*vibrate)(void* opaque, float seconds, float strength);
} SupersonicScriptInput;

/* The query layer's constants and records (14.7, S3 and X1). */

/* Every layer: the layerMask of a query that should see all of them. A mask of 0 sees none. */
#define SUPERSONIC_LAYERS_ALL 0xFFFFFFFFu

/* raycastAll and overlap: `flags`. Unknown bits are ignored. */
#define SUPERSONIC_QUERY_TRIGGERS 1u   /* also see trigger volumes (they are skipped otherwise) */

/* SupersonicScriptRayHit::flags. */
#define SUPERSONIC_HIT_STARTS_INSIDE 1u   /* the ray began inside this solid: distance 0, normal opposite the ray */
#define SUPERSONIC_HIT_TRIGGER 2u         /* the collider hit is a trigger volume */

/* SupersonicScriptShape::kind. */
#define SUPERSONIC_SHAPE_SPHERE 0
#define SUPERSONIC_SHAPE_CAPSULE 1
#define SUPERSONIC_SHAPE_BOX 2

/* shapeCast: `flags`. Unknown bits are ignored. SUPERSONIC_QUERY_TRIGGERS (above) also sees trigger volumes. */
#define SUPERSONIC_QUERY_SKIP_INITIAL_OVERLAP 2u   /* a target the shape begins inside is skipped, not reported at fraction 0 */

/* SupersonicScriptShapeHit::flags. */
#define SUPERSONIC_SHAPE_HIT_STARTS_OVERLAPPING 1u   /* the shape began deeper in this target than the solver's resting band: fraction 0, the push-out normal */
#define SUPERSONIC_SHAPE_HIT_TRIGGER 2u              /* the collider hit is a trigger volume */
#define SUPERSONIC_SHAPE_HIT_NOT_CONVERGED 4u        /* the search stopped at a cap, and fraction is the last pose known to be apart (a conservative stop) */

/* One hit of raycastAll. 40 bytes on every ABI: the 64-bit token sits at offset 32, a multiple of 8, so a 32-bit plugin
 * and a 64-bit engine agree where it is, and there is no padding to read. */
typedef struct SupersonicScriptRayHit {
    float point[3];            /* offset 0:  where the ray met it, in world space */
    float normal[3];           /* offset 12: outward and unit length (opposite the ray when it began inside) */
    float distance;            /* offset 24: along the ray, in world units, as raycast's outDistance */
    unsigned int flags;        /* offset 28: SUPERSONIC_HIT_* */
    SupersonicEntity entity;   /* offset 32: the collider, as a token */
} SupersonicScriptRayHit;

/* The hit of shapeCast. 48 bytes on every ABI, no padding: the flags precede the 64-bit token, which sits at offset 40, a multiple of 8, so a 32-bit
 * plugin and a 64-bit engine agree where it is. (The plan's first sketch put the token before the flags and made the record 56 bytes with padding.) */
typedef struct SupersonicScriptShapeHit {
    float point[3];            /* offset 0:  where the shape touches the TARGET, in world space: on its surface, not the solver's contact centroid */
    float normal[3];           /* offset 12: unit, from the target toward the shape (the direction it would be pushed); the push-out normal when it began inside */
    float distance;            /* offset 24: fraction * |motion|, in world units */
    float fraction;            /* offset 28: 0..1 of the motion travelled at first contact (0: touching and moving into it, or inside it) */
    float penetration;         /* offset 32: how deep the shape began inside the target (SUPERSONIC_SHAPE_HIT_STARTS_OVERLAPPING), else 0 */
    unsigned int flags;        /* offset 36: SUPERSONIC_SHAPE_HIT_* */
    SupersonicEntity entity;   /* offset 40: the collider, as a token */
} SupersonicScriptShapeHit;

/* A shape to overlap with. 48 bytes, every member four-byte aligned, no padding.
 *   sphere : centre, radius.
 *   capsule: centre, rotation, radius, height - TOTAL height, caps included, standing along its local y axis, and a
 *            height under twice the radius is a sphere.
 *   box    : centre, rotation, halfExtent - along the box's own axes.
 * `rotation` is Euler angles in radians, in the order and by the maths of the context's own `rotation` (x then y then z,
 * through the engine's DetMath), so a script can hand its own transform's rotation straight in. Members a kind does not
 * use are ignored. */
typedef struct SupersonicScriptShape {
    int kind;                  /* offset 0:  SUPERSONIC_SHAPE_* */
    float centre[3];           /* offset 4 */
    float rotation[3];         /* offset 16 */
    float radius;              /* offset 28 */
    float height;              /* offset 32 */
    float halfExtent[3];       /* offset 36 */
} SupersonicScriptShape;

/* Surfaces and hit zones (14.19, HP14 and HP7). */

/* SupersonicScriptProjectileHit::hitbox for a hit on a collider and not on a zone. */
#define SUPERSONIC_NO_HITBOX 0xFFFFFFFFu

/* One hit zone met by raycastHitboxes or reached by overlapHitboxes. 56 bytes on every ABI, no padding: the 64-bit token first. */
typedef struct SupersonicScriptHitboxHit {
    SupersonicEntity entity;   /* offset 0:  the character the zone belongs to, as a token */
    unsigned int hitbox;       /* offset 8:  the zone's index in its set */
    unsigned int group;        /* offset 12: the number the set gives the zone (head, limb, ...) */
    float damage;              /* offset 16: the zone's damage multiplier */
    float distance;            /* offset 20: along the ray; from the sphere's centre to `point` for overlapHitboxes */
    float point[3];            /* offset 24: where the ray met the zone; the zone's point nearest the sphere's centre (the centre when inside) */
    float normal[3];           /* offset 36: out of the zone, unit (opposite the ray when it began inside; toward the centre, +Y when inside, for overlapHitboxes) */
    unsigned int flags;        /* offset 48: SUPERSONIC_HIT_STARTS_INSIDE (the ray began inside the zone, or the sphere's centre is in it) */
    unsigned int surface;      /* offset 52: the character's surface (surfaceOf), 0 for none */
} SupersonicScriptHitboxHit;

/* World queries, so a script can ask what is in front of it or whether it is
 * standing on anything.
 *
 * Same shape as the input block and for the same reason: engine-owned function
 * pointers, POD arguments, no ownership crossing. Entities travel as
 * SupersonicEntity, the same token the context carries, so a hit can be compared
 * against context->entityId directly.
 *
 * raycast returns 1 on a hit and fills the out parameters; every out pointer
 * may be null if the caller does not want that field. An entity handed back in
 * outEntity that had no id is given one at that moment (core/EntityIds.hpp): a
 * query can number an entity, in the order the hits come, which is deterministic.
 * An ignore of 0, or of a token that names nothing, ignores nothing.
 *
 * Scope: tick. */
typedef struct SupersonicScriptPhysics {
    void* opaque;
    int (*raycast)(void* opaque,
                   const float origin[3], const float direction[3], float maxDistance,
                   SupersonicEntity ignoreEntity,
                   float outPoint[3], float outNormal[3], float* outDistance,
                   SupersonicEntity* outEntity);
    int (*isGrounded)(void* opaque, const float position[3], float distance,
                      SupersonicEntity ignoreEntity);

    /* --- appended in 14.5 (S1) ------------------------------------------- */

    /* raycast with the two arguments the old one cannot take: which layers the ray may hit and whether it hits triggers. A LAYER MASK is a bit set of the 32
     * collision layers a collider's `layer` is one bit of: 0xFFFFFFFF means every layer, which is what raycast always meant, and 0 matches NOTHING (so a ray with
     * the mask layerMask() answers for a name that does not exist hits nothing, never everything). A collider is hit when (layerMask & its layer) != 0.
     * includeTriggers 0 skips trigger volumes (raycast's behaviour, because a bullet should not stop at a checkpoint), 1 hits them. Everything else, the out
     * pointers (all optional) and the ignore entity included, is raycast's. Scope: tick. */
    int (*raycastEx)(void* opaque,
                     const float origin[3], const float direction[3], float maxDistance,
                     SupersonicEntity ignoreEntity,
                     unsigned int layerMask, int includeTriggers,
                     float outPoint[3], float outNormal[3], float* outDistance,
                     SupersonicEntity* outEntity);

    /* isGrounded that looks only at the COLLIDER layers in the mask (0xFFFFFFFF: every layer, as isGrounded always did; 0: no collider, so a collider is never ground).
     * There is deliberately no triggers argument: a trigger volume is never ground. THE WORLD'S GROUND PLANE (the scene's Physics.HasGroundPlane, which the solver treats as
     * solid though no entity is it) has no layer and is not selected by any mask: with a plane, feet within `distance` of it are grounded under EVERY mask, 0 included.
     * Scope: tick. */
    int (*isGroundedEx)(void* opaque, const float position[3], float distance,
                        SupersonicEntity ignoreEntity, unsigned int layerMask);

    /* The mask of the collision layer the SCENE called `name` (Physics.LayerNames in the scene file): 1 << its bit. 0 for a name no layer has, for an empty or null
     * name and for a layer of the scene that has no name; 0 matches nothing, so it is also what a mask built from a misspelt name does. The comparison is exact (case
     * and spaces count) and the first layer of that name wins. An unknown name is logged ONCE per distinct name (a warning, so a typo is found without a flood from a
     * script that asks every tick); the answer is the same every time. Scope: tick (it reads the scene's settings). */
    unsigned int (*layerMask)(void* opaque, const char* name);

    /* Two entities pass through each other (ignore != 0) or collide again (ignore == 0), in either argument order, and every other pair is as it was. It covers
     * every collider of both entities, trigger pairs included. An ignored pair is in no contact list, so it gets no Enter or Stay; a pair that was TOUCHING when it was
     * ignored reports ONE Exit on the next tick (a door must see its Exit), and lifting the exception while the two still overlap reports a new Enter. A call that CHANGES
     * the pair also wakes the two entities (a sleeper rests on its support until something wakes it, and nothing would); one that changes nothing wakes nobody. Returns 1
     * if it was applied (also when the pair was already in the state asked for) and 0, changing nothing, for a == b, for 0 and for a token that names nothing (a
     * destroyed entity, one of another scene): a number a script made up is never trusted.
     *
     * The exceptions are RUN-TIME state: they are not in the scene file or a replay file, they are reset by every scene load, snapshot restore (Play, Stop, undo) and
     * New Scene, and a script that wants one after a load asks again (from its scene-loaded event). They are in the state hash while they exist, so a replay that
     * asks at another tick fails at the next checkpoint. Scope: IMMEDIATE, with the caveat the word carries: it acts at once on state the next physics step reads,
     * so two calls about the SAME pair with opposite answers in one script pass are decided by the order the scripts ran in, which is pool order. Do not issue
     * conflicting calls; calls about different pairs commute. */
    int (*ignoreCollision)(void* opaque, SupersonicEntity a, SupersonicEntity b, int ignore);

    /* --- appended in 14.7 (S3, X1), after 14.5's four --------------------------------------------- */

    /* 14.7 (S3). EVERY collider a ray meets, one hit per entity, nearest first. The ray is the same as raycast's
     * (a direction of any length but zero, a range that is positive or infinite; NaN anywhere answers 0 hits).
     * `layerMask` is the layers the ray may hit (SUPERSONIC_LAYERS_ALL for every one: a mask of 0 hits nothing);
     * `flags` is SUPERSONIC_QUERY_* (0 for none); `ignoreEntity` as for raycast. Fills outHits[0 .. n) and returns n,
     * which is never more than `capacity` and is the NEAREST n when more were met. A null outHits or a capacity that
     * is not positive writes nothing and returns 0. A trigger volume is skipped unless SUPERSONIC_QUERY_TRIGGERS is set,
     * and is then flagged SUPERSONIC_HIT_TRIGGER; a ray that begins inside a solid reports it first, at distance 0,
     * flagged SUPERSONIC_HIT_STARTS_INSIDE. Entities come back as tokens, numbered in the order the hits come as raycast's
     * outEntity is. Scope: tick. */
    int (*raycastAll)(void* opaque,
                      const float origin[3], const float direction[3], float maxDistance,
                      SupersonicEntity ignoreEntity, unsigned int layerMask, unsigned int flags,
                      SupersonicScriptRayHit* outHits, int capacity);

    /* 14.7 (S3). The colliders a shape overlaps (a touch counts, as it does for the solver), in the engine's gather order
     * and once per entity, the first `capacity` of them. `shape` is read, never kept; an unknown kind, a non-positive
     * radius, a negative extent or a NaN answers 0. The other arguments are raycastAll's. Fills outEntities[0 .. n) and
     * returns n. Scope: tick. */
    int (*overlap)(void* opaque, const SupersonicScriptShape* shape,
                   SupersonicEntity ignoreEntity, unsigned int layerMask, unsigned int flags,
                   SupersonicEntity* outEntities, int capacity);

    /* 14.7 (X1). Translate `shape` along `motion` (world space, any length but zero) and report the FIRST collider it touches: returns 1 and fills
     * *outHit, or returns 0 for no hit. `shape` is overlap's (centre is where it starts) and is read, never kept. The shape is swept as a
     * translation: it does not turn, and targets are taken as they stand at this moment. It is the same cast as PhysicsSystem::ShapeCast with the
     * engine's defaults: a start within the solver's resting band is touching (a cast into the surface hits at distance 0, along it or away from
     * it does not), a start deeper is reported at fraction 0 with the way out (SUPERSONIC_SHAPE_HIT_STARTS_OVERLAPPING) unless
     * SUPERSONIC_QUERY_SKIP_INITIAL_OVERLAP says to skip that collider and go on. `layerMask`, `flags` (SUPERSONIC_QUERY_TRIGGERS also sees trigger volumes)
     * and `ignoreEntity` are overlap's. An unknown kind, a non-positive radius, a negative extent, a NaN or infinite number anywhere, or a motion
     * shorter than 1e-8 answers 0, as does a null shape, motion or outHit. The accept hook of the C++ API is not exposed. The entity comes back as a
     * token, numbered as raycast's is. Scope: tick. */
    int (*shapeCast)(void* opaque, const SupersonicScriptShape* shape, const float motion[3],
                     SupersonicEntity ignoreEntity, unsigned int layerMask, unsigned int flags,
                     SupersonicScriptShapeHit* outHit);

    /* --- appended in 14.19 (HP14, HP7), after 14.7's shapeCast ------------------------------------ */

    /* 14.19. What an entity's collider is MADE OF (HP14): the surface id its PhysicsMaterialComponent names; 0 for none, for an entity with no material and for a token that names nothing. It is the
     * entity's own: a mesh triangle or a compound part with a surface of its own is told by the query that meets it (raycastSurface and shapeCastSurface; a contact tells a part's, not a triangle's).
     * Scope: tick. */
    unsigned int (*surfaceOf)(void* opaque, SupersonicEntity entity);

    /* 14.19. The id of the surface the game's surface table calls `name` (exact, case counts): 0 for a name it does not have, a null or empty name and a game with no table. The table is the engine's
     * SurfaceLibrary file (assets/materials/default.surfaces, or the one the game's C++ set), read on first use, and NOT part of the state hash: like a prefab, it must be the same on every machine that
     * runs one replay. Scope: tick. */
    unsigned int (*surfaceId)(void* opaque, const char* name);

    /* 14.19. What the OTHER side of contact `index` of `entity` is made of (contactAt's index, 0 to contactCount - 1): a compound collider's part's own surface where it has one, else the other
     * collider's (surfaceOf). A MESH collider's triangles are not told: the solver's contacts do not carry them (raycastSurface does). 0 for none, on an Exit, for a bad index and for a token that
     * names nothing. Scope: tick. */
    unsigned int (*contactSurface)(void* opaque, SupersonicEntity entity, int index);

    /* 14.19. The nearest hit of raycastAll's ray with its surface: the same ray, layer mask, flags (SUPERSONIC_QUERY_TRIGGERS) and ignore token, and in *outSurface what the ray met (a mesh triangle's or
     * a compound part's own surface where it has one). Returns 1 for a hit and 0 for none, writing nothing then. outHit and outSurface may each be null. Scope: tick. */
    int (*raycastSurface)(void* opaque, const float origin[3], const float direction[3], float maxDistance,
                          SupersonicEntity ignoreEntity, unsigned int layerMask, unsigned int flags,
                          SupersonicScriptRayHit* outHit, unsigned int* outSurface);

    /* 14.19. shapeCast, and in *outSurface (which may be null) the surface of what it met. Writes nothing and returns 0 where shapeCast does. Scope: tick. */
    int (*shapeCastSurface)(void* opaque, const SupersonicScriptShape* shape, const float motion[3],
                            SupersonicEntity ignoreEntity, unsigned int layerMask, unsigned int flags,
                            SupersonicScriptShapeHit* outHit, unsigned int* outSurface);

    /* 14.19. The nearest HIT ZONE a ray meets (HP7): the shapes a HitboxSetComponent binds to the joints of a character's animation (a simulated animator or a ragdoll; no other has zones). Zones are not
     * colliders, so raycast and overlap never report them, and this reports no collider. The ray and `layerMask` (a zone's layer) are raycast's, but `maxDistance` must be FINITE (+infinity, which
     * raycast takes as no limit, meets nothing here); `ignoreEntity` also ignores what hangs under it, and `flags` has no effect. Returns 1 and fills *outHit, or 0, writing nothing; a null outHit
     * answers 0. A ray that begins inside a zone meets it at distance 0, flagged SUPERSONIC_HIT_STARTS_INSIDE.
     * Scope: tick. */
    int (*raycastHitboxes)(void* opaque, const float origin[3], const float direction[3], float maxDistance,
                           SupersonicEntity ignoreEntity, unsigned int layerMask, unsigned int flags,
                           SupersonicScriptHitboxHit* outHit);

    /* 14.19. Every hit zone within `radius` of `centre` (a touch counts), one entry per zone, nearest first and then in the engine's order, the nearest `capacity` of them: an explosion's question. A game
     * that hurts a character once takes its first entry. The other arguments are raycastHitboxes'. Returns how many it wrote; 0, writing nothing, for a radius that is not above 0, a centre or radius
     * that is not finite, a null outHits and a capacity that is not positive. Scope: tick. */
    int (*overlapHitboxes)(void* opaque, const float centre[3], float radius,
                           SupersonicEntity ignoreEntity, unsigned int layerMask, unsigned int flags,
                           SupersonicScriptHitboxHit* outHits, int capacity);
} SupersonicScriptPhysics;

/* Animation control.
 *
 * Cross-fading exists in the engine, and without this nothing in a running
 * game could trigger it: only the inspector could change an animator's clip,
 * which is no use to a character that should switch to a run when it starts
 * moving.
 *
 * isPlaying takes the name rather than returning one, so no pointer to engine
 * storage crosses the boundary and there is nothing for a plugin to hold on to
 * after the call returns.
 *
 * play does nothing for an entity with no animator, and requesting the clip
 * that is already playing is ignored rather than restarting it - otherwise a
 * script calling play every frame would hold the animation on frame zero.
 *
 * Scope: tick (a presentation request, applied at once). */
typedef struct SupersonicScriptAnimation {
    void* opaque;
    void (*play)(void* opaque, SupersonicEntity entity, const char* clipName);
    int (*isPlaying)(void* opaque, SupersonicEntity entity, const char* clipName);
} SupersonicScriptAnimation;

/* The user interface.
 *
 * A button could be pressed and nothing in the game could find out, and a score
 * could be drawn but never counted: the UI was one-way. Entities are named by
 * the same SupersonicEntity the rest of this header uses, so a script can hold the
 * id of its menu button the way it holds any other.
 *
 * setText copies the string immediately; the pointer is not retained, so a
 * script may pass a stack buffer it is about to overwrite.
 *
 * setVisible reaches EVERY kind of UI element since 14.11: it used to reach a
 * text, a panel and a button and ignore a text field, an image, a shape, a stack, a toggle and
 * a slider without a word. The value widgets, enabling, focus and the player's UI scale are the
 * widgets block below, SupersonicScriptWidgets.
 *
 * Scope: tick for wasClicked and wasSubmitted. Scope: frame for the rest: setText,
 * setVisible and setFill change what is drawn and nothing the simulation reads, and
 * isHovered and getText READ what the last frame saw (the pointer's hover, what was typed),
 * which is not in a recorded tick and is not reproduced by a replay - presentation only. */
typedef struct SupersonicScriptUI {
    void* opaque;
    int (*wasClicked)(void* opaque, SupersonicEntity entity);
    int (*isHovered)(void* opaque, SupersonicEntity entity);
    void (*setText)(void* opaque, SupersonicEntity entity, const char* text);
    void (*setVisible)(void* opaque, SupersonicEntity entity, int visible);
    void (*setFill)(void* opaque, SupersonicEntity entity, float fill);

    /* Reads what somebody typed into a text field, into a buffer the CALLER
     * owns - nothing engine-side may be pointed at across this boundary, and a
     * std::string certainly may not.
     *
     * Copies as much as fits and always NUL-terminates. If the value is longer
     * than the buffer it is cut on a CHARACTER boundary, never through the
     * middle of one: a truncation that split a multi-byte letter would hand the
     * plugin bytes that are not valid UTF-8, and the plugin has no way to know.
     *
     * Returns the number of bytes written, not counting the terminator. */
    int (*getText)(void* opaque, SupersonicEntity entity, char* out, int capacity);

    /* Enter was pressed in that field since the previous TICK, and is true for
     * exactly one tick, like wasClicked. Before 14 it was true for one FRAME, so a
     * frame running no tick lost the Enter and a frame running three answered the
     * name box three times.
     *
     * Not recorded: typed text is not part of a recorded tick, so a REPLAYED tick
     * reports 0 whatever the live keyboard did.
     *
     * Its own entry rather than riding wasClicked, even though both mean "the
     * player is done with this element": a plugin author reading the header has
     * no way to guess that a field reports a submit as a click, and saying what
     * it does is the header's whole job. */
    int (*wasSubmitted)(void* opaque, SupersonicEntity entity);

    /* 14.17 (HU4). Names a key of the game's string tables for a label, a button, a toggle, a touch button (their captions) or a text field (its placeholder), which then
     * shows that string in the player's language instead of its literal. A key that differs from the one it has takes the arguments away; the
     * same key again keeps them, so a script may say both every tick. A null or empty key goes back to the literal. setText does that too for all of them
     * but a field (a field's setText writes what the player typed, and leaves its placeholder's key). */
    void (*setTextKey)(void* opaque, SupersonicEntity entity, const char* key);
    /* 14.17 (HU4). Puts a value into the {name} placeholder of the key's string (a plural string is chosen by the argument "count", else by the
     * first). A name said again replaces its value and keeps its place; a null value takes the argument away; a null or empty name does nothing.
     * Both strings are copied. */
    void (*setTextArg)(void* opaque, SupersonicEntity entity, const char* name, const char* value);
} SupersonicScriptUI;

/* Authored parameters, and scratch that survives a reload.
 *
 * Both are ENGINE-owned storage. That is the whole point: the plugin is
 * unloaded and reloaded while the process keeps running, so a counter the
 * plugin allocated would dangle the moment the DLL is freed. Keeping it on this
 * side means a script keeps its state across a rebuild, which is what makes hot
 * reload feel like editing a running game rather than restarting one.
 *
 * Named, not indexed, matching how input actions are already passed. Adding a
 * parameter therefore needs no ABI change and no engine recompile.
 *
 * param() reads what the inspector authored and is read-only - a script that
 * could write its own configuration would fight the person editing it.
 * getState/setState are the script's own scratch, and are not serialised.
 *
 * Scope: tick (setState acts at once, on the script's own entity's scratch). */
typedef struct SupersonicScriptData {
    void* opaque;
    float (*param)(void* opaque, SupersonicEntity entity, const char* name, float fallback);
    float (*getState)(void* opaque, SupersonicEntity entity, const char* name, float fallback);
    void  (*setState)(void* opaque, SupersonicEntity entity, const char* name, float value);
} SupersonicScriptData;

/* The world: what touched me, what I want to exist, and how I am moving.
 *
 * CONTACTS. PhysicsSystem has always produced these; nothing read them. They
 * went to the editor as a count, so a trigger volume could not fire - the
 * engine knew the player had entered it and threw the fact away.
 *
 * Queried rather than delivered by callback, deliberately. A second entry point
 * into the plugin would have to be resolved, checked and re-resolved on every
 * reload, and would fire at a different point in the frame from update(). A
 * script asks during its own update instead, which needs no new symbol and
 * cannot be half-swapped mid-reload.
 *
 * phase is 0 enter, 1 stay, 2 exit. Exit reports a zero normal, because the
 * bodies are apart and any direction would be invented. The normal always
 * points AWAY from the entity asking. outOther is 0 when the partner no longer
 * exists, which an Exit can be about. Scope: tick (contactCount, contactAt).
 *
 * SPAWN, DESTROY, LOADSCENE AND SETPOSITION are queued, not immediate (scope: queued). All three mutate the
 * registry, and a script runs inside a view over that registry - creating an entity
 * there invalidates the iteration the caller is in the middle of. They take effect at
 * the tick boundary, so spawn() returns no id: the entity does not exist yet (spawnPrefabEx, 14.6, returns the TOKEN the root will have
 * instead, which names nothing until the end of the tick that asked). setActive (14.6) is queued for the same reason, and destroyEntity destroys
 * the entity and everything under it (14.6).
 *
 * VELOCITY is read and written directly (scope: IMMEDIATE), because the solver reads it
 * at the start of the next step and nothing is iterating it. Note this is the one part
 * of this block that a deterministic fixed-tick simulation should NOT use: a script
 * pushing a body the sim also owns makes the outcome depend on the order the two ran in,
 * and a script that uses it voids save-and-restore equivalence for its scene.
 *
 * POSITIONS (14.0). Every script's own position, rotation and scale are written back
 * AFTER THE LAST SCRIPT of the pass, not after each, so everything a script reads during
 * the pass - getPosition and getWorldPosition here, and what raycast and isGrounded see -
 * is the world as it stood when the pass began, whatever order the scripts ran in (which
 * is pool order and depends on how components were added), EXCEPT what the character block (14.8) moves: move and moveKinematic act at once, so a script that runs after
 * a moved entity's script reads it where it moved to (a rider's carry is exact only then; of two scripts the one whose component was added LATER runs first). getPosition and
 * getWorldPosition are scope tick; setPosition is queued.
 *
 * ENTITIES. Every entity parameter is a SupersonicEntity; see its typedef. */
typedef struct SupersonicScriptWorld {
    void* opaque;

    int  (*contactCount)(void* opaque, SupersonicEntity entity);
    int  (*contactAt)(void* opaque, SupersonicEntity entity, int index,
                      SupersonicEntity* outOther, float outNormal[3],
                      int* outPhase, int* outIsTrigger);

    void (*spawnPrefab)(void* opaque, const char* prefabPath, const float position[3]);
    /* Queue the destruction of the entity AND EVERYTHING UNDER IT (scope: queued; 14.6: it used to promote the children). Applied at
     * the tick boundary after the spawns, the setPosition calls and the setActive calls, children first. Asking for an entity twice,
     * or for a child and its parent, destroys each entity once. */
    void (*destroyEntity)(void* opaque, SupersonicEntity entity);

    void (*getVelocity)(void* opaque, SupersonicEntity entity, float outVelocity[3]);
    void (*setVelocity)(void* opaque, SupersonicEntity entity, const float velocity[3]);
    void (*addForce)(void* opaque, SupersonicEntity entity, const float force[3]);

    /* Queue a scene load (scope: queued). Spawn and destroy take effect at the end of the TICK that asked (the `commands` step); a scene load waits for the end of the
     * FRAME, after the last tick the frame ran (SimulationDriver::ApplyPendingSceneLoad), for a stronger version of the same reason: a load clears
     * and refills the registry, and a script runs inside a view over it.
     *
     * The path is copied, not retained. A script may hand over a string that
     * lives on its own stack.
     *
     * Returns nothing and reports nothing, because there is nothing useful to
     * say yet: the file is not opened until the end of the frame. A load that fails
     * leaves the current scene open and says so in the log. */
    void (*loadScene)(void* opaque, const char* scenePath);

    /* --- appended in 14.0 ------------------------------------------------ */

    /* 1 if the token names a live entity of this scene, 0 for 0, a destroyed entity and a
     * token of a scene that has been replaced. Scope: tick. */
    int  (*entityValid)(void* opaque, SupersonicEntity entity);

    /* The entity's LOCAL position (relative to its parent; world space for an entity with
     * none), AS IT STOOD WHEN THE SCRIPT PASS BEGAN: the same answer to every script in the
     * pass, whatever order they run in. For the caller itself ctx->position is the working
     * copy and this is where it started. Returns 1 and fills out; for an entity that does
     * not exist or has no transform, returns 0 and fills zeros.
     *
     * Scope: tick. */
    int  (*getPosition)(void* opaque, SupersonicEntity entity, float out[3]);

    /* The entity's WORLD position, composed from the local transforms of the entity and
     * its ancestors as they stood when the pass began (the same walk and the same matrices
     * the transform pass uses, with its guard against a parent cycle). It is NOT read from
     * the once-per-frame world matrix the renderer uses, which is a step old by the time a
     * tick runs. Cost is the depth of the hierarchy: fine for a script, not for a loop over
     * thousands of entities. Same return and zero-fill as getPosition.
     *
     * Scope: tick. */
    int  (*getWorldPosition)(void* opaque, SupersonicEntity entity, float out[3]);

    /* Set an entity's LOCAL position. QUEUED: applied at the tick boundary, after every
     * script's own write-back (so it overrides a script writing its own ctx->position in the
     * same tick) and after spawns, before destroys. An entity that is gone by then is
     * skipped. Writes to one entity from several scripts are applied in a canonical order -
     * by the target's id, then by the bit patterns of the position - so the result is the
     * same whatever order the scripts ran in: the greatest pattern is applied last and wins.
     * Do not issue conflicting writes; this only makes them reproducible.
     *
     * Scope: queued. */
    void (*setPosition)(void* opaque, SupersonicEntity entity, const float position[3]);

    /* --- appended in 14.5 (S1) ------------------------------------------- */

    /* contactAt with the detail of the touch. Everything contactAt answers, and in the same way (the same index, the same phase, the same normal, the same 0 for a
     * destroyed partner), plus, all optional:
     *   outPoint          where the pair touched, world space (zero on an Exit);
     *   outImpulse        the normal impulse the solver pushed the pair apart with over this tick, summed over the tick's physics steps and the manifold's points:
     *                     mass x speed, not a force (divide by deltaTime for a mean force). 0 for a trigger, for a body asleep (sleeping removes the response, not the
     *                     report) and on an Exit;
     *   outApproachSpeed  how fast the two were closing along the normal, metres per second, never negative: the LARGEST closing speed of the tick, and on an ENTER
     *                     the larger of that and the speed the pair was seen closing at before the solver braked it (a restitution-0 pair is stopped short of the
     *                     surface, so its first overlap alone reads a few tenths of a metre a second; the engine remembers the real approach for half a second, and never fewer than 32 ticks).
     *                     It is a closing speed on the step the engine saw and NOT a physical impact speed: a body resting on a floor reads about g x deltaTime
     *                     (0.16 at 9.81 and 60 Hz), so a threshold is the plugin's to choose. 0 on an Exit. A KINEMATIC body's part of it is its velocity field
     *                     (setVelocity) and nothing else: a mover that is only given a new position each tick (setPosition) and no velocity reads 0 on its Enters, so a
     *                     mover whose plugin wants the speed writes its velocity every tick.
     * Scope: tick. */
    int  (*contactAtEx)(void* opaque, SupersonicEntity entity, int index,
                        SupersonicEntity* outOther, float outNormal[3],
                        int* outPhase, int* outIsTrigger,
                        float outPoint[3], float* outImpulse, float* outApproachSpeed);

    /* --- appended in 14.6 [S5], after 14.5's contactAtEx: spawn that answers, and activation ----------------------- */

    /* Spawn a prefab and RETURN THE TOKEN its root will have (scope: queued). spawnPrefab above queues
     * the same spawn and returns nothing; this is the call a script uses when it wants to do something
     * to the thing it spawned - setActive it, setPosition it, remember it for next tick.
     *
     * The entity does not exist until the end of the tick that asked (a spawn is applied after the script pass,
     * in the `commands` step, with every other queued command), but its IDENTITY can be decided now: the engine reserves the
     * stable id the root will get and hands back the token for it. Until then the token names
     * nothing, so entityValid answers 0 for it and every call that takes an entity answers "no such
     * entity" exactly as for 0; from the next tick on it names the spawned root. The children of a
     * tree prefab get ids of their own when they are created and are found through the lookup
     * calls, not through this token.
     *
     * Returns 0 when the spawn was refused: no path, or the 256 spawns a tick may queue are used. A
     * 0 is a refusal and never a promise, so a script need not wonder whether to wait for it. A spawn
     * that is accepted and then fails (a prefab that is missing or malformed) is applied as nothing
     * at the boundary, says so in the log, and leaves the token naming nothing for good.
     *
     * Putting an entity in the world for a script to name puts the registry in use for stable ids
     * (core/EntityIds.hpp), as handing a script any other token does.
     *
     * The same cap and the same reading of `position` as spawnPrefab: the root's local position is
     * set to it. Scope: queued. */
    SupersonicEntity (*spawnPrefabEx)(void* opaque, const char* prefabPath, const float position[3]);

    /* Switch an entity, and everything under it, on (active != 0) or off (scope: queued). An inactive
     * entity is ABSENT to the simulation and to the drawing: it has no collider in the world, runs no
     * script, advances no animation, emits no particle, takes no UI row, is not drawn, lights nothing,
     * is never the camera or the listener, and its audio source falls silent. It keeps its place in the
     * scene, its components and its stable id, and a later setActive(1) puts it back as it was.
     * An entity that is already in the state asked for is left alone: setActive(1) on one that is on
     * changes nothing at all, so a script may call it every tick without disturbing the entity.
     *
     * QUEUED, like spawn, destroy and setPosition, and for the stronger reason of those: applied the
     * moment it was asked, the first setActive(0) of a pass would be invisible to the systems that
     * have already looked and visible to the scripts that run after it, so a pass would see two worlds.
     * Queued, every script in a pass sees the world as it stood when the pass began, and the request
     * takes effect at the tick boundary, after every script's own write-back and every queued
     * setPosition and before the destroys. A script that moves an entity and activates it in the same
     * pass (setPosition, then setActive(1)) is placed first and then switched on: the engine forgets that
     * the entity was ever drawn, so it appears where it was put and does not slide in from where it was.
     *
     * Two scripts that disagree about one entity in one pass are resolved the same way in every run, in
     * every pool order: every switch-on is applied before every switch-off, so the entity ends up
     * inactive. The same rule holds for ONE script's own calls: setActive(e, 0) then setActive(e, 1) in
     * one pass leaves e OFF, as does the reverse order, so "the last call wins" is NOT the rule. A pool
     * that releases an entity and hands it out again in the same pass must hold it until the next pass.
     * An entity that is gone by the boundary is skipped.
     *
     * Switching a body off ends its contacts, and ContactTracker reports an Exit for each pair it was
     * in. Those Exits come in an unordered container's order unless the game sets
     * PhysicsSettings::sortedContactExits (libstdc++, libc++ and MSVC differ, and a replay cannot see
     * it): a script that reads contactAt(i) while bodies it touches are being deactivated should set it.
     * Scope: queued. */
    void (*setActive)(void* opaque, SupersonicEntity entity, int active);

    /* 1 when the entity exists and neither it nor any of its ancestors is switched off (Unity's
     * activeInHierarchy), 0 for an inactive one, a destroyed one, a token of another scene and 0. It
     * answers about the world AS IT STOOD WHEN THE PASS BEGAN, whatever setActive calls this pass has
     * made: they have not been applied. Scope: tick. */
    int  (*isActive)(void* opaque, SupersonicEntity entity);
} SupersonicScriptWorld;

/* The engine's log, so a plugin stops using printf and a console or a log file sees what
 * it says. The text is copied; the pointer is not retained. A null text is ignored.
 *
 * Scope: frame (output only): log output is not simulation state and nothing reads it
 * back, so a message may be written from any tick, and a replay writes it again.
 * Appended in 14.0. */
typedef struct SupersonicScriptLog {
    void* opaque;
    void (*message)(void* opaque, int level, const char* text);
} SupersonicScriptLog;

/* Finding entities by NAME and by GROUP, and putting them in a group. Appended in 14.1.
 *
 * A name is the entity's TagComponent (the hierarchy panel's label) and is not unique: several
 * entities can be called "door". A group is a short name an entity is put in, in the editor's
 * Inspector or by addToGroup, and any number of entities share one. Both are AUTHORED data: a
 * group is part of the simulation's state (a replay hashes it), but a NAME is not (it is a display
 * string, and the engine's hash leaves it out), so a game that renames entities while it runs and
 * finds them by name afterwards is not replayable unless it registers a state contributor for
 * the names.
 *
 * ORDER. Everything that returns several entities returns them in ONE canonical order: ascending
 * by the entity's stable id, with an entity that has no id after every one that has, by its
 * handle's index. The id does not depend on how the world was built, so a live world and the same
 * world restored from a save answer with the same list. An entity with no id has only its slot to
 * be ordered by, and a slot depends on what the registry did before: only an entity that has an
 * id (every one the editor and a scene load make, and every one a script has been handed) is
 * ordered the same in a restored world. findByName is the first of findAllByName's list.
 *
 * COST. A name lookup scans every entity that has a name, and findInGroup every one that has a
 * group: O(entities) a call. Find an entity once and keep its token for the scene; do not call
 * these for every entity every tick.
 *
 * Handing an entity to a script gives it an id, as everywhere (see SupersonicEntity): the tokens
 * returned here are made in the order of the list.
 *
 * The strings are copied and not retained. A null or empty name or group names nothing: the finds
 * answer none, isInGroup answers 0, and addToGroup and removeFromGroup do nothing.
 *
 * Scope: tick for the five reads. Scope: queued for addToGroup and removeFromGroup, which take
 * effect at the tick boundary, so no script sees another's change in the same pass; the changes of
 * one tick are applied in an order that does not depend on the order the scripts ran in (every add
 * of the tick, by entity id and then name, and then every remove: an add and a remove of one name
 * on one entity in one tick leave it out of the group, whichever script asked first). A token that
 * names nothing is ignored when it is passed, not when it would have been applied. */
typedef struct SupersonicScriptLookup {
    void* opaque;

    /* The first entity with this name in the canonical order, or 0. */
    SupersonicEntity (*findByName)(void* opaque, const char* name);

    /* Every entity with this name, in the canonical order, into `out` (up to `capacity` of them;
     * `out` may be null when capacity is 0). Returns the TOTAL number of entities with the name,
     * which may be more than `capacity`, like snprintf: a caller that wants them all calls once
     * with capacity 0 and then again with room. Only the entries written are given tokens. */
    int (*findAllByName)(void* opaque, const char* name, SupersonicEntity* out, int capacity);

    /* The entity's name into a buffer the CALLER owns, as ui->getText does: as much as fits, always
     * NUL-terminated, cut on a CHARACTER boundary and never through the middle of a multi-byte one.
     * Returns the number of bytes written, not counting the terminator; 0, and an empty string,
     * for an entity with no name and for a token that names nothing. */
    int (*getName)(void* opaque, SupersonicEntity entity, char* out, int capacity);

    /* 1 if the entity is in the group, as it stood when the pass began. */
    int (*isInGroup)(void* opaque, SupersonicEntity entity, const char* group);

    /* findAllByName, for a group. */
    int (*findInGroup)(void* opaque, const char* group, SupersonicEntity* out, int capacity);

    /* Queued (scope: queued). Adding to a group the entity is in, and removing from one it is not
     * in, do nothing. */
    void (*addToGroup)(void* opaque, SupersonicEntity entity, const char* group);
    void (*removeFromGroup)(void* opaque, SupersonicEntity entity, const char* group);
} SupersonicScriptLookup;

/* Event kinds, matching Supersonic::EventQueue::Kind. Later cards append theirs (audio finished, a
 * UI value changed, an animation event) and never renumber these. */
#define SUPERSONIC_EVENT_USER 0              /* a script (or a native layer) emitted it */
#define SUPERSONIC_EVENT_ENTITY_DESTROYED 1  /* source: the entity a SCRIPT destroyed, which no longer exists */
#define SUPERSONIC_EVENT_SCENE_LOADED 2      /* the first tick after a scene was loaded or restored; no entity */
#define SUPERSONIC_EVENT_UI_VALUE_CHANGED 3  /* (14.11) source: the toggle or slider whose value changed, as of the tick before; value[0] is the new
                                                value (a toggle's 1 or 0, a slider's number), value[1] 0 for a toggle and 1 for a slider; no target. The tick AFTER the
                                                change, like every event. The tick that took the change also reports it through widgets->wasChanged. */

/* One delivered event, as a script reads it: 40 bytes on every ABI. `name` is the 32-bit FNV-1a of the
 * UTF-8 name (nameId), so a script compares numbers and not strings; for the engine's own kinds it is
 * 0. `source` and `target` are entity tokens (0 for none); for ENTITY_DESTROYED the source is a
 * token whose entity is gone, so it equals the one a script saved earlier and names nothing now. The
 * value is four floats of the emitter's choosing. */
typedef struct SupersonicEvent {
    unsigned int kind;
    unsigned int name;
    SupersonicEntity source;
    SupersonicEntity target;
    float value[4];
} SupersonicEvent;

/* Signals between parts of a game. Appended in 14.1.
 *
 * ONE TICK LATER. An event emitted during tick T is delivered during tick T+1, and only then, to every
 * script and every native layer alike. (T+1 is the next tick that is not HELD: a world hold, from 14.2's
 * requestWorldHold, skips every script, so a held tick delivers nothing and the event waits for the first
 * tick after the hold, where layers and scripts get it together. A script that emits and asks for a hold
 * in the same tick is heard when the hold ends.) Delivering it to the scripts that run AFTER the emitter in the
 * same tick would make what they see depend on which script ran first, and that is the order their
 * components were added in, which differs between a live world and one restored from a file. The price
 * is a tick of delay; the benefit is that no script can tell what order the others ran in.
 *
 * A TOTAL ORDER. The events of a tick are delivered sorted by (source, target, kind, name, the bit
 * patterns of the four values), ascending, and never in the order they were emitted: emission order
 * across scripts is also the order the scripts ran in. An author who needs a sequence puts a counter in
 * value[0]. Two events that compare equal are byte for byte the same event.
 *
 * ONLY FROM TICK CODE. emit is legal only while a tick is running - from a script, or from a native
 * layer's OnFixedUpdate. Called at any other time (a layer's OnUpdate, which runs once per FRAME) it is
 * refused, counted and logged: a per-frame emitter would make WHICH tick delivers the event depend on
 * the display's frame rate. A source that lives in the frame (the UI, audio) latches per tick first.
 *
 * BOUNDED. At most 4096 events are accepted in one tick; the rest are dropped, newest first, counted and
 * logged once for the tick.
 *
 * `source` and `target` are tokens of THIS scene: a token of a scene that has been replaced is carried
 * as 0. The queue itself holds stable ids and never tokens.
 *
 * Scope: tick for nameId, count and at (count and at read what this tick was delivered; outside a
 * tick they answer 0). Scope: queued for emit. */
typedef struct SupersonicScriptEvents {
    void* opaque;

    /* The id of an event name: the 32-bit FNV-1a of its UTF-8 bytes. A null name is the empty name.
     * Two different names can in principle share an id; a collision is a wrong match and never a
     * crash, and the engine logs one it sees. */
    unsigned int (*nameId)(void* opaque, const char* name);

    /* Emit a USER event, to be delivered next tick. `value` may be null (four zeros). */
    void (*emit)(void* opaque, const char* name, SupersonicEntity source, SupersonicEntity target,
                 const float value[4]);

    /* How many events this tick was delivered, and the index'th of them (0 <= index < count) in the
     * delivered order. at returns 1 and fills `out`, or 0 for an index out of range or a null out. */
    int (*count)(void* opaque);
    int (*at)(void* opaque, int index, SupersonicEvent* out);
} SupersonicScriptEvents;

/* Pacing requests, appended in 14.2: slow motion, a hit-stop, and a short freeze of the engine's own
 * simulation. THREE FUNCTIONS, ALL OF THEM REQUESTS THAT EXPIRE BY THEMSELVES, and nothing else. There is
 * deliberately no setPaused, no indefinite hold, no getter and no unscaled time, and the reason is the
 * determinism property and not a lack of time to write them: a script runs INSIDE a tick, where a stop
 * that nothing can release would end the run (no tick runs while stopped, and a replay has no live device
 * to start it again), and a read of pacing state would let the simulation depend on how fast this machine
 * was drawing frames, which a replay does not carry. A pause belongs to a layer's OnUpdate; a hold that a
 * menu releases belongs to a layer's OnFixedUpdate (core/TimeControl.hpp).
 *
 * None of them changes what a tick does, how long it is or what input it is handed: the dial changes how
 * many ticks run per second of real time. So a recording does not hold them, and a replay reproduces a run
 * that made them. The one exception is the hold, which decides which of the engine's systems a tick runs, so
 * it is state: the engine counts it down and hashes it.
 *
 * Scope: tick (a request, made while a tick runs). A scene load resets the dial.
 *
 * Plugin scripts are NOT RUN while the world is held (a hold skips scripts), so a script cannot count held
 * ticks or release anything: it asks for N and the engine pays them down. A menu that must run under a
 * hold, or under a pause, is a layer. */
typedef struct SupersonicScriptTime {
    void* opaque;

    /* The time scale: how many ticks run per second of real time, relative to the tick rate. 1 is real time,
     * 0.5 is half as many ticks (slow motion: a tick is not made longer), 4 is four times as many. The
     * engine holds it to 1/16 up to 16: a request below 1/16 - 0 included, since a stop nothing could
     * undo is the thing this block exists not to make - lands on 1/16, and a request above 16 on 16. A
     * NaN or a negative number is ignored. Takes effect at the start of the next frame and stays until
     * something sets it again (a scene load resets it to 1). */
    void  (*setTimeScale)(void* opaque, float scale);

    /* Freeze the world for this many seconds of REAL time, then play on: a hit landing, a heavy step. Real
     * seconds, so a freeze is as long to the player at 60 Hz as at 144, and unaffected by the scale. Takes
     * the longer of what is pending and what is asked and never adds, so a request every tick (a hit
     * handler) does not stack. A number that is not positive is ignored; the top is 10 seconds. Input made
     * during it is kept for the first tick after. */
    void  (*requestHitStop)(void* opaque, float seconds);

    /* Hold the engine's own simulation - physics, sprite flipbooks, scripts and contact events - for the next
     * `ticks` ticks, starting with the tick AFTER this one: an effects-only freeze that layers still tick
     * through. The engine counts it down, so it expires on its own. The larger of what remains and what is
     * asked wins; 0 or a negative count is ignored; the top is 3600 ticks. The clock keeps counting through
     * it, and a script's elapsed time does not (so an oscillator is where it was when the hold ends). */
    void  (*requestWorldHold)(void* opaque, int ticks);
} SupersonicScriptTime;

/* Random numbers, appended in 14.3: FOUR DRAWS from a NAMED stream, and nothing else.
 *
 * The streams are the engine's (core/RandomService.hpp), and a script that wants a number that the simulation
 * will depend on takes it from here and from nowhere else: rand(), std::mt19937 behind a standard
 * distribution, a clock and an address are all different on two machines, and a replay cannot supply them.
 * The generator is integer arithmetic and every conversion is exact, so a stream, an entity and a draw number
 * give the same value on every compiler, library and CPU.
 *
 * Named, not indexed, as a parameter and an input action are: the first draw from a name makes the stream, from
 * the run's seed, so a new stream needs no ABI change. The name is copied; a null name is the empty name.
 *
 * SHARED OR THE ENTITY'S OWN. perEntity == 0 draws from the ONE stream of that name. The order scripts run
 * in is the order their components were added in, which differs between a live world and one restored from a
 * file, so what a script gets from a shared stream depends on how many scripts drew before it: use one where
 * every draw is interchangeable (a wind for the whole level, rolled by one script). perEntity != 0 draws from
 * the stream of THE ENTITY BEING UPDATED, the one named by ctx->entityId, and the ENGINE derives its key from
 * that entity's identity (its stable id, never the handle, which carries a version that every scene load
 * changes): each entity's sequence is its own whatever other scripts draw and in whatever order they run. A
 * script never passes a salt and never sees a handle, so it cannot make the mistake that would reintroduce the
 * bug the state hash had to fix. The same name with and without perEntity are two different streams.
 *
 * IN THE HASH. A stream moves with every draw and is in the engine's state hash from its first, so a script that
 * draws in a different order than in the recording changes the hash at the next checkpoint instead of silently
 * diverging, and a replay that draws a number fewer or more is caught the same way. Streams restart from the
 * run's seed at every scene load, and live until the next one: a stream is not dropped when its entity is
 * destroyed, and each costs a little at every checkpoint, so keep the set of names small and fixed (do not build
 * a name from a counter or an id) and give a crowd of short-lived entities a shared stream.
 *
 * Unlike the other blocks the `opaque` is NOT the registry: it points at a small binding the engine builds for
 * the entity being updated, valid for the call only (this block is built per entity beside the others), so a
 * plugin passes it back and keeps nothing.
 *
 *   unit      a float in [0, 1), a multiple of 2^-24: never 1.0.
 *   range     a float between lo and hi, the bounds in either order, CLOSED (the result is within [lo, hi] and
 *             may be either end: use unit for half-open); draws nothing and returns lo when lo == hi; the
 *             span hi - lo must be finite (past FLT_MAX the answer is whatever IEEE gives, the same everywhere
 *             but for the payload bits of a NaN, and not a number to use).
 *   intRange  an integer in [lo, hi] INCLUSIVE, unbiased, over the whole of int, the bounds in either order;
 *             draws nothing and returns lo when lo == hi.
 *   chance    1 with probability p, else 0: ALWAYS exactly one draw whatever p is, so a stream's position
 *             never depends on a probability the script computed. p <= 0 is never 1, p >= 1 always is, a NaN
 *             is 0.
 *
 * Scope: tick. The numbers are a function of the run's seed and of everything drawn before: call them from
 * the update, never from anywhere that is not the fixed tick. Not thread safe, which a script never needs to
 * know: it is called on the tick's own thread. */
typedef struct SupersonicScriptRandom {
    void* opaque;
    float (*unit)(void* opaque, const char* stream, int perEntity);
    float (*range)(void* opaque, const char* stream, int perEntity, float lo, float hi);
    int   (*intRange)(void* opaque, const char* stream, int perEntity, int lo, int hi);
    int   (*chance)(void* opaque, const char* stream, int perEntity, float probability);
} SupersonicScriptRandom;

/* The character block (14.8, S2): the kinematic controller and the impulses, on entities named by token.
 *
 * move walks the character by `velocity` (metres per second, world space) for one game tick of `deltaTime` seconds: collide-and-slide against everything it may collide
 * with (the layers and masks of its collider, the solver's per-pair exceptions and joints honoured, triggers not), slopes up to the controller's limit, floor snap, step
 * offset, the carry of the unparented platform it stands on, and the push of a dynamic body when the controller asks for it. It writes the character's position (the
 * velocity written to the body is the displacement over the tick, so riders feel it) and fills `out`, which may be null, with what it found. Returns 1 when the entity was
 * moved and 0, changing nothing, when it is not a character (no kinematic body, no controller, no capsule, box or sphere collider, parented, switched off, or a token that
 * names nothing) or `velocity` or `deltaTime` is not a finite number. A `deltaTime` of 0 or less moves nothing and zeroes the body's velocity.
 *
 * THE OWN-ENTITY RULE (see the 14.8 entry of the version history): for the entity the script is running as, the context's position, rotation and scale are pushed into
 * the transform before the call and pulled back after it, so `ctx->position` is always where the character is; for any other entity the registry is written at once.
 *
 * `velocity` in `out` is the velocity asked for with every surface it ran into taken out of it, to carry to the next tick (a ceiling kills the upward part, a floor the downward
 * one); it is NOT what was written to the body. floorEntity is a token, 0 when there is none. `grounded`, `onWall` and `onCeiling` are 0 or 1.
 *
 * moveKinematic moves a kinematic body to `target` (world space) and gives it the velocity that did it, (target - position) / deltaTime, for a moving platform: `deltaTime`
 * is the tick, NOT a physics step (the engine runs several steps in a tick, and a body that is given its step's velocity carries a rider that many times too far). Returns 1
 * on success, 0 for a body that is not kinematic, a target that is not finite, or a token that names nothing.
 *
 * addImpulse adds impulse / mass to a dynamic body's velocity (kilogram metres per second); addImpulseAtPoint also spins it by the point's arm about its centre, with the
 * inertia the solver would give the body awake (a sleeper takes the spin the woken body would). Both return 1 on success and 0, changing nothing, for a kinematic body,
 * a mass of 0, an entity with no body, a switched-off entity, a token that names nothing and any argument that is not finite. A locked axis takes none.
 *
 * trySetHeight changes a capsule character's total height (the collider's own units, CapsuleColliderComponent::height) keeping its feet where they are, under whatever scale and tilt the entity has: 1 on success, 0 if it is
 * not a capsule character (or is parented), the height is not finite or would make the WORLD capsule shorter than it is wide (under twice the radius at unit scale), or growing would overlap something by more than a millimetre.
 *
 * Scope: tick (immediate: they act at once on state the next physics step reads; two calls on one entity in one pass are decided by the order the scripts ran in). */
typedef struct SupersonicCharacterState {
    int grounded;
    int onWall;
    int onCeiling;
    unsigned int ticksSinceGrounded;   /* ticks since it last stood on a floor: 0 while grounded, counting up while not */
    float floorNormal[3];              /* the floor it stands on, unit, or zero */
    float wallNormal[3];               /* the most vertical wall it touched, unit, or zero */
    float floorVelocity[3];            /* how the floor under it moved over the last move, as a velocity (an output: a launch that inherits it, a camera) */
    float velocity[3];                 /* the velocity asked for with the surfaces it met taken out of it */
    SupersonicEntity floorEntity;      /* what it stands on, 0 for nothing */
} SupersonicCharacterState;

typedef struct SupersonicScriptCharacter {
    void* opaque;
    int (*move)(void* opaque, SupersonicEntity entity, const float velocity[3], float deltaTime, SupersonicCharacterState* out);
    int (*moveKinematic)(void* opaque, SupersonicEntity entity, const float target[3], float deltaTime);
    int (*addImpulse)(void* opaque, SupersonicEntity entity, const float impulse[3]);
    int (*addImpulseAtPoint)(void* opaque, SupersonicEntity entity, const float impulse[3], const float point[3]);
    int (*trySetHeight)(void* opaque, SupersonicEntity entity, float newHeight);
} SupersonicScriptCharacter;

/* The audio block (14.9, S11): sounds, by a handle the engine's ledger hands out.
 *
 * THE RULE: a script may read this block and branch on it, and a replay still reproduces. `play` and `playAt` return a handle from the AUDIO LEDGER (core/AudioLedger.hpp): a plain counter that starts
 * at 1 and starts again at every scene load, entry to Play, rewind and recording or replay start, never a device's voice id. `isPlaying` and `wasFinished` are answered by that ledger from the
 * number of ticks that have gone by and the clip's length (a clip that cannot be read is ZERO frames: it finishes in the tick after it was started, the same on every machine; an MP3 is measured with dr_mp3 on every platform, so its length is the same everywhere even where Windows plays it through Media Foundation and the voice ends a decoder delay earlier or later), so they are the same
 * on a machine with another sound card, another buffer size or none. WHAT YOU HEAR IS NOT WHAT THIS ANSWERS: the mixer is the truth for the ear and the ledger the truth for the simulation, and
 * they can differ by a device buffer (and by a world hold, which does not advance the ledger while the sound goes on). Do not time a branch to what you hear, and do not lip-sync to this.
 *
 * `path` is an asset path as the engine loads audio from (WAV, MP3 and Ogg Vorbis, and FLAC where the engine has it), copied before the call returns. `volume` is clamped to [0, 1] (a number that
 * is not a number is silence), `pitch` to [0.5, 2] (not a number is 1), and `group` is one of the SUPERSONIC_AUDIO_GROUP_* values, 6 to 15 being the game's own; anything else plays in Sfx. `loop`
 * is nonzero for a sound that loops until it is stopped. play returns 0 when no sound was started: a null or empty path, a path over 4096 bytes, or 256 live sounds already. A handle is retired
 * the tick after the tick it finished in; calls on it after that are inert. `playAt` is a one-shot heard from a world position (`position` is three floats and must be finite) by the listener each frame
 * until it is over; it never loops and makes no entity.
 *
 * stop ends a sound: `fadeSeconds` of 0 or less (or not a number) ends it in the next tick, more fades it out over that time and ends it when the fade has run (a second timed stop of a sound that
 * is already fading out changes nothing; a stop with no time overrides one). setVolume moves a sound's volume to `volume` over `fadeSeconds` (0 or less: at once, within the engine's short ramp);
 * a call that asks for the volume it is already fading to does not restart the fade, and one made on a sound that is stopping is ignored. setPitch changes the rate the clip is read at (and so how long it
 * takes: the ledger's clock follows it). pause(handle, 1) holds the sound where it is and pause(handle, 0) lets it go on; a paused sound is still playing. seek moves a sound to `seconds` in the clip's
 * own time, clamped to [0, the clip's length]; a one-shot sought to its end finishes. setGroupVolume sets the gain of a group (0 to 1) over `fadeSeconds`; the ledger owns the group gains it sets, and
 * every one of them is back at 1 when the ledger starts again (a scene load).
 *
 * isPlaying is 1 for a sound that has been started and has not finished (a paused one is playing), and 0 for 0, for a handle that was never minted, for a retired one and for one that has finished: in the tick after the one it
 * finished in, isPlaying is already 0 and wasFinished says so, once.
 * wasFinished is a one-tick edge: 1 in exactly the tick after the one the sound finished in (its clip ran out, its fade-out ran out, or it was stopped), for a handle that was minted and has just ended, and
 * 0 otherwise, including for a sound that is still playing and for a handle that was never one.
 *
 * Scope: tick. The calls are legal anywhere in the pass. They are queued for the engine and heard at the next frame; they change the ledger at once, so two calls in one tick are decided by the order the scripts ran in. */
#define SUPERSONIC_AUDIO_GROUP_MASTER  0
#define SUPERSONIC_AUDIO_GROUP_MUSIC   1
#define SUPERSONIC_AUDIO_GROUP_SFX     2
#define SUPERSONIC_AUDIO_GROUP_UI      3
#define SUPERSONIC_AUDIO_GROUP_VOICE   4
#define SUPERSONIC_AUDIO_GROUP_AMBIENT 5

typedef struct SupersonicScriptAudio {
    void* opaque;
    unsigned int (*play)(void* opaque, const char* path, float volume, float pitch, int loop, int group);
    unsigned int (*playAt)(void* opaque, const char* path, const float position[3], float volume, float pitch, int group);
    void (*stop)(void* opaque, unsigned int handle, float fadeSeconds);
    void (*setVolume)(void* opaque, unsigned int handle, float volume, float fadeSeconds);
    void (*setPitch)(void* opaque, unsigned int handle, float pitch);
    void (*pause)(void* opaque, unsigned int handle, int paused);
    void (*seek)(void* opaque, unsigned int handle, float seconds);
    int (*isPlaying)(void* opaque, unsigned int handle);
    int (*wasFinished)(void* opaque, unsigned int handle);
    void (*setGroupVolume)(void* opaque, int group, float volume, float fadeSeconds);
} SupersonicScriptAudio;

/* What setNavigationOptions (14.19) writes. The bits of `flags`. */
#define SUPERSONIC_NAV_WRAP               1u   /* past the last element in a direction, go to the far side */
#define SUPERSONIC_NAV_CAPTURE_GAME_INPUT 2u   /* while the ring shows, keys and pad buttons of other actions are held back from the game */
#define SUPERSONIC_NAV_LEFT_STICK         4u   /* a pad's left stick moves the focus too */
#define SUPERSONIC_NAV_TEXT_FIELDS        8u   /* text fields are places the focus can rest */
#define SUPERSONIC_NAV_DEFAULT_FLAGS SUPERSONIC_NAV_CAPTURE_GAME_INPUT   /* the engine's own defaults: wrap, the stick and text fields are off */

typedef struct SupersonicNavigationOptions {   /* 12 bytes on every ABI */
    unsigned int flags;      /* offset 0: SUPERSONIC_NAV_* */
    float repeatDelay;       /* offset 4: seconds before a held direction presses again; 0 is no repeat (the default) */
    float repeatInterval;    /* offset 8: seconds between repeats after that (the engine's default is 0.1) */
} SupersonicNavigationOptions;

/* The widgets block, appended in 14.11, see the history: the value widgets of the engine's UI, a few writes the player's own settings need, and the
 * navigation switch. A toggle and a slider are entities with UIToggle and UISlider components, named by the same SupersonicEntity token as everything else, and
 * every call that takes one answers 0 (or does nothing) for 0, for a token of an entity that is gone, and for an entity that is not what the call is about.
 *
 * WHAT A TICK MAY READ. isChecked, getValue and wasChanged are TICK scope and replay-safe: a widget's value and its change are part of what a tick is handed (the
 * recording keeps them, a replayed tick installs them over whatever the live pointer did), so a script that puts them into its own state replays. wasChanged is true
 * for exactly ONE tick for a change: the first tick that runs after it, and a frame that runs no tick keeps it for the next one. A change a script makes itself
 * (setChecked, setValue) is NOT a change to that script: it knows it wrote, and a latch it did not ask for would tell it about its own write a tick later.
 *
 * WHAT A TICK MUST NOT READ INTO SIMULATION STATE. Hover (ui->isHovered), a text field's text (ui->getText), a submit (ui->wasSubmitted: tick-scoped since 14.0 but read
 * from the live keyboard) and the focus are live UI state and are not recorded. There is deliberately no hasFocus or isFocused: focus is set by the live pad and
 * pointer, a script that branched on it would not replay. setFocus and setNavigation are writes, which a script makes deterministically, and are fine.
 *
 * Scope: tick for isChecked, getValue and wasChanged; frame for the rest. The writes change the UI's own state at once, as setText does, and nothing the simulation
 * reads directly (the UI components are in no state hash), so there is no order to depend on. A value a script writes (setChecked, setValue) is in the next tick's
 * recorded values, so a replay of the same script writes it again and agrees.
 *
 * Which entities. A DISABLED widget keeps its value, is not focusable, and can still be written by a script (a game sets what a player cannot). A widget that is not
 * visible still has its value. */
typedef struct SupersonicScriptWidgets {
    void* opaque;

    /* A toggle's value: 1 checked, 0 unchecked, and 0 for anything that is not a toggle. Tick scope, replay-safe. */
    int (*isChecked)(void* opaque, SupersonicEntity entity);

    /* Sets a toggle's value. In a radio group (group > 0) checking one unchecks the others and unchecking one just unchecks it. Not a change that wasChanged
     * reports to the caller. A no-op for anything that is not a toggle. Works on a disabled toggle. */
    void (*setChecked)(void* opaque, SupersonicEntity entity, int checked);

    /* A slider's value, in its own range (UISliderComponent::minValue to maxValue), and 0 for anything that is not a slider. Tick scope, replay-safe. */
    float (*getValue)(void* opaque, SupersonicEntity entity);

    /* Sets a slider's value, clamped to its range and snapped to its step as the player's drag would be (a NaN is the minimum). Not a change wasChanged reports to
     * the caller. A no-op for anything that is not a slider. Works on a disabled slider. */
    void (*setValue)(void* opaque, SupersonicEntity entity, float value);

    /* 1 for exactly the tick that heard this toggle or slider change (by the pointer or by a navigation key, from live input or from a recording), else 0.
     * Tick scope, replay-safe. A radio group's members are each told: the one that lost the check as well as the one that gained it. */
    int (*wasChanged)(void* opaque, SupersonicEntity entity);

    /* Enables or disables a button, a text field, a toggle or a slider: a disabled one is drawn dimmed, takes no pointer and cannot be focused. A no-op for the rest. */
    void (*setEnabled)(void* opaque, SupersonicEntity entity, int enabled);

    /* Puts the navigation's focus on a button, a toggle or a slider (the ring shows after the player's next navigation press, as it does for any focus), or takes it
     * away for the token 0. A no-op for anything else, and it lasts only while navigation is on: a focus is forgotten when navigation is off, on a scene load, and
     * on Play and Stop. Frame state: not recorded, and not readable (there is no getter). */
    void (*setFocus)(void* opaque, SupersonicEntity entity);

    /* Turns the pad and keyboard navigation on (nonzero) or off (0): UINavigationSettings::enabled. Off is the default. While on, the arrow keys and the D-pad move the
     * focus between the buttons, toggles and sliders of the topmost layer and Enter and the pad's A act on it, and the game's own keys and pad buttons are held back while
     * the ring is showing (UINavigationSettings::captureGameInput). A script that turns it on in the middle of a recording replays: the six navigation actions are named
     * in the recording's header from the tick that used them. */
    void (*setNavigation)(void* opaque, int enabled);

    /* The player's own factor on the UI's size, the one the settings menu offers (UIScaleSettings::userScale): 1 when none was set. Every rectangle and every hit
     * target moves with it together, because the layout pass and the pointer pass read the same number. Frame scope: it is presentation, in no recording and no hash. */
    float (*uiScale)(void* opaque);

    /* Sets it. A value that is not above zero is the default (1), as the engine's own reading of the setting; a NaN or an infinity is refused and changes nothing.
     * Persisting it is the game's (the engine keeps no settings file for it yet). */
    void (*setUiScale)(void* opaque, float scale);

    /* Changes the picture of an image element (UIImageComponent) to the file at `path`, an asset path such as "assets/ui/crest.png", copied at once (the pointer is not
     * retained). An empty path makes the element draw its runtime texture handle again, or nothing. A null path, and an entity that is not an image, change nothing. A
     * file that cannot be read draws nothing and says so once in the log. Frame scope: presentation. */
    void (*setImage)(void* opaque, SupersonicEntity entity, const char* path);

    /* The rest of the navigation's settings (14.19, S14): each bit of `flags` is the value of one of them, so a bit left clear turns it off, and the two times are the repeat of a held direction.
     * 1 when set, 0 (nothing written) for a null record, a bit that is none of these, or a time that is not finite. A negative time is 0; a repeat delay or an interval of 0 is no repeat. It writes wrap,
     * captureGameInput, leftStick, textFields, repeatDelay and repeatInterval of UINavigationSettings, which is made with its defaults if the game has none; it does not turn navigation on or off
     * (setNavigation does) and leaves the ring's look alone. Frame scope: presentation, in no recording and no hash, and Stop in the editor gives back what Play found. */
    int (*setNavigationOptions)(void* opaque, const SupersonicNavigationOptions* options);
} SupersonicScriptWidgets;

/* Tweens, flipbook control and animation events (14.12, S18). The block's `opaque` is the registry, as the widgets block's is. Every entity parameter is a token; a token that names
 * nothing, an entity that lacks the component a call needs, and a null pointer where one is needed are REFUSED without a write, and read as 0.
 *
 * THE TWO CLOCKS, which decide what a script may do with each call. The engine animates on two:
 *   the TICK  - tweens and sprite flipbooks. Their state is in the state hash (a tween only while one exists), they advance by the fixed tick length, and a recording replays them
 *               exactly. Every call below is TICK scope: it may decide simulation state.
 *   the FRAME - skeletal animation. The animator is not in the hash and advances by the frame's delta, once per frame, so its events and its `finished` are PRESENTATION (a
 *               footstep sound, a puff of dust, a "reload done" flourish) and are NOT IN THIS BLOCK: a script runs inside a tick, a tick that read them would make the simulation a
 *               function of the frame rate (a recording does not hold them, a frame with no tick shows them to nobody and one with two shows them twice, a headless run has none),
 *               so they are read by a layer in OnUpdate, from AnimationEvents::skeletal and AnimatorComponent::finished (core/AnimationEvents.hpp).
 * Tick-driven skeletal animation (a skeleton in the hash) is a separate decision the engine has not taken; it is the thing that would put them here.
 *
 * TWEENS. tweenStart moves a value from `from` to `to` over `duration` seconds of SIMULATION time (the tick's fixed step, so a hit-stop delays it and a time scale of one half halves
 * its speed; there is no unscaled variant) through the easing curve `easing`: 0 is linear, then 1 + 3 * family + mode with the families Quad 0, Cubic 1, Quart 2, Quint 3, Sine 4,
 * Expo 5, Circ 6, Back 7, Elastic 8 and Bounce 9 and the modes In 0, Out 1 and InOut 2 (so 1 is InQuad and 30 is InOutBounce); a number past 30 is a straight line. The first value
 * is written at once, and a completed Once tween lands on `to` exactly. `target` is what is written, on the entity named:
 *   SUPERSONIC_TWEEN_POSITION 0       the transform's position, three values (from[0..2], to[0..2])
 *   SUPERSONIC_TWEEN_ROTATION 1       the transform's Euler rotation in RADIANS, three values
 *   SUPERSONIC_TWEEN_SCALE 2          the transform's scale, three values
 *   SUPERSONIC_TWEEN_MATERIAL_TINT 3  the material's albedo colour, four values (r, g, b, a)
 *   SUPERSONIC_TWEEN_ORTHO_HEIGHT 4   the camera's orthographic height, one value (on a camera that carries a CameraFollow rig the rig writes the height from its own zoom
 *                                     later in the same tick, so the tween is not seen there: zoom a rigged camera through the camera block's setZoom)
 *   SUPERSONIC_TWEEN_STATE_VALUE 5    one entry of the entity's ScriptComponent state, named by `stateName`, one value (the entry is made if it is absent)
 * The unused values of from and to are ignored. `loop` is SUPERSONIC_TWEEN_ONCE 0 (runs to `to` and finishes), SUPERSONIC_TWEEN_LOOP 1 (from..to, jumps back, never finishes) or
 * SUPERSONIC_TWEEN_PING_PONG 2 (from..to..from). A tween whose component is missing finishes without writing. An entity that is switched off (setActive 0) does not advance its
 * tweens and resumes where it was. Starting a second tween on the same target of the same entity does NOT replace the first: both run and the later writes last, so stop the old
 * one (tweenStop) first. A tween on the position, rotation or scale of an entity THAT HAS A SCRIPT races that script's write-back (after the last script of the pass the engine
 * writes every scripted entity's context values to its transform), so the first value of a tween started in a pass lands one tick late for such an entity, and a script that
 * tweens a channel of itself must not also assign that channel. Tween an entity with no script, or a channel the context does not carry (the tint, a state value).
 *
 * SPRITE CONTROL acts on an entity's SpriteAnimationComponent. A frame number is counted from the run's first frame, as the component's is.
 *
 * SPRITE EVENTS are read by QUERY, as contacts are: the list is the tick's, and a script walks it with count and at, in a fixed order (by the entity's stable id, then in the order
 * the entity's own events fired), so that the n'th event is the same one in a world made in another creation order. An event comes from an authored track (the scene's "SpriteEvents" key: which cell of the run names an event) and fires when a flipbook step
 * ENTERS that cell; it carries the name as the same 32-bit FNV-1a id events->nameId gives, so a script compares numbers.
 *
 * Scope: TICK for every call of the block. */
#define SUPERSONIC_TWEEN_POSITION 0
#define SUPERSONIC_TWEEN_ROTATION 1
#define SUPERSONIC_TWEEN_SCALE 2
#define SUPERSONIC_TWEEN_MATERIAL_TINT 3
#define SUPERSONIC_TWEEN_ORTHO_HEIGHT 4
#define SUPERSONIC_TWEEN_STATE_VALUE 5

#define SUPERSONIC_TWEEN_ONCE 0
#define SUPERSONIC_TWEEN_LOOP 1
#define SUPERSONIC_TWEEN_PING_PONG 2

/* The kinds of SupersonicAnimationEvent::kind. Not event-queue kinds: an animation event is read by query and is not delivered through events->at. */
#define SUPERSONIC_ANIM_EVENT_SPRITE_FRAME 0         /* a flipbook step entered a cell an authored event names; `frame` is the cell */
#define SUPERSONIC_ANIM_EVENT_SPRITE_FINISHED 1      /* a non-looping flipbook stopped on its last cell this tick */
/* 2 and 3 are not handed out: they are the engine's own kinds of a skeletal key and a clip's finish (core/AnimationEvents.hpp), which a tick script is not given. */

/* One sprite event, as a script reads it: 32 bytes on every ABI. `name` is the 32-bit FNV-1a of the UTF-8 name (the id events->nameId answers), 0 for a Finished entry. `frame` is
 * the cell, counted from the run's first frame. `clip` and `time` are 0 in 14.12 and `reserved` is zero: they are the fields of a skeletal entry, which the engine keeps for its
 * layers and a tick script is not given, left in the record so that it keeps the size every pin and plugin has been built against. `entity` is the token of the entity that owns
 * the flipbook, 0 when it is gone. */
typedef struct SupersonicAnimationEvent {
    SupersonicEntity entity;
    unsigned int kind;
    unsigned int name;
    unsigned int clip;
    unsigned int frame;
    float time;
    unsigned int reserved;
} SupersonicAnimationEvent;

typedef struct SupersonicScriptAnimationEx {
    void* opaque;

    /* Starts a tween on `entity` and writes its first value at once. Returns the tween's id (from 1, unique among the tweens the entity holds now; the count restarts once the entity has none, so an id of a tween that is gone can come back), or 0 when refused: a token that names nothing, an unknown
     * target or loop, a null `from` or `to`, a value that is not finite (of the channels the target uses), a duration that is negative or not finite (a duration of 0 completes
     * at once, and only a Once tween may have it), a STATE_VALUE with no `stateName` (ignored for the other targets), an entity that lacks what the target writes (a transform,
     * a material, a camera, a script), or sixteen tweens already running on the entity. */
    unsigned int (*tweenStart)(void* opaque, SupersonicEntity entity, int target, int easing, int loop,
                               const float* from, const float* to, float duration, const char* stateName);

    /* Stops tween `id` of `entity`, or every tween of it for id 0, leaving each value where it is. Returns how many stopped. */
    unsigned int (*tweenStop)(void* opaque, SupersonicEntity entity, unsigned int id);

    /* 1 while the tween runs (a Once tween that has completed is not running), else 0. id 0 asks whether ANY tween of the entity runs. */
    int (*tweenIsActive)(void* opaque, SupersonicEntity entity, unsigned int id);

    /* 1 on the tick a Once tween completed, from its last update to the start of the next tick's that runs the entity: a script that runs on a tick after the tween step of the
     * tick that completed it reads 1 once, unless the entity is switched off, which the step skips, so it reads 1 until the first tick after the entity is switched on.
     * 0 for a looping tween, which never finishes, and for an id that is not there. id 0 asks whether ANY tween of the entity completed. */
    int (*tweenIsFinished)(void* opaque, SupersonicEntity entity, unsigned int id);

    /* Sets the flipbook playing. A non-looping run that has stopped on its last cell starts again from its first; otherwise the frame and the carried time are kept. */
    void (*spritePlay)(void* opaque, SupersonicEntity entity);

    /* Stops it where it stands: the frame and the carried time are kept, and a later spritePlay goes on from there. */
    void (*spriteStop)(void* opaque, SupersonicEntity entity);

    /* Back to the first cell with no carried time, playing. */
    void (*spriteRestart)(void* opaque, SupersonicEntity entity);

    /* Shows cell `frame` of the run (clamped to the run, counted from its first frame) and clears the carried time. Does not change whether it plays. Jumping fires no event:
     * an event fires when a step ENTERS a cell. */
    void (*spriteSetFrame)(void* opaque, SupersonicEntity entity, unsigned int frame);

    /* 1 when a non-looping run of more than one cell is stopped on its last cell, and stays 1 for as long as it stands there; else 0 (a looping run, a run still going, a single
     * cell and an entity with no flipbook read 0). */
    int (*spriteIsFinished)(void* opaque, SupersonicEntity entity);

    /* How many sprite events this tick's flipbook step produced, and the index'th of them (0 <= index < count): entities in the order of their stable ids (an entity with none
     * after every one that has), and one entity's events in the order they fired. at returns 1 and fills `out`, or 0 for an index out of range or a null out. The list is rebuilt
     * every tick (and is empty on a tick the world is held), so a script reads it on the tick it fired. */
    int (*spriteEventCount)(void* opaque);
    int (*spriteEventAt)(void* opaque, int index, SupersonicAnimationEvent* out);
} SupersonicScriptAnimationEx;

/* The emitter block, appended in 14.13, see the history: the control of a particle emitter a scene placed. An emitter is the entity that carries a
 * ParticleEmitterComponent, named by the same SupersonicEntity token as everything else; every call does nothing for the token 0, for a token of an entity that is
 * gone and for an entity that has no emitter. All five are WRITES of presentation state, which the frame's delta advances after the tick loop: nothing here is in a
 * hash or a recording, nothing here can be read back (a script must not branch on what the frame rate decides), and a replay or a headless run that makes these
 * calls changes nothing it holds. Frame scope. */
typedef struct SupersonicScriptEmitter {
    void* opaque;

    /* Starts the emitter: an idle or stopped one begins a run from its start (the run's clock at 0, a prewarmed pool when the emitter asks for one; the fountain's
     * sequence goes on where it was, so a second run throws other particles than the first), a paused one resumes where it was, a playing one is left alone. */
    void (*play)(void* opaque, SupersonicEntity entity);

    /* Freezes a playing emitter: no new particles, and what is alive stays where it is (it is still drawn). Play resumes it. Does nothing to an emitter that is not playing. */
    void (*pause)(void* opaque, SupersonicEntity entity);

    /* Ends emission. The particles that are alive finish their lives. Play starts a new run. */
    void (*stop)(void* opaque, SupersonicEntity entity);

    /* Removes every live particle at once and changes nothing else: a playing emitter goes on emitting. */
    void (*clear)(void* opaque, SupersonicEntity entity);

    /* Asks for `count` particles on the emitter's next update, over and above what it emits itself. A paused emitter keeps them waiting; an idle or stopped one throws
     * them without starting a run. Requests add up and saturate; a count of 0 or less asks for nothing. */
    void (*burst)(void* opaque, SupersonicEntity entity, int count);
} SupersonicScriptEmitter;

/* The camera block, appended in 14.14, see the history: shake, a new target, a new zoom and a cut, on a 2D camera rig (a camera entity that has a CameraFollowComponent). The camera is
 * a SupersonicEntity token as everywhere, and the token 0 is THE PRIMARY CAMERA. Every call answers 1 when it reached a rig and wrote, and 0, writing nothing, for a token that names
 * nothing, an entity that is not a camera, a camera that has no rig, and for a number a call cannot use. The rig itself runs once a tick, after every script of the tick (the `commands`
 * step): what a call asks is in the picture and the camera of THIS tick. Scope: tick for all four, and in the state hash (the rig's trauma, target and zoom target) - they are made
 * on the simulation, never from live state, and a replay that makes the same calls on the same ticks agrees. No reads: the rig's own state is not something a script branches on
 * (the shake it makes is presentation, and what moves is the camera, which a script that wants its position reads where it always did). */
typedef struct SupersonicScriptCamera {
    void* opaque;

    /* Adds `amount` of trauma, 0 to 1, to the rig (held to 1 in all). The picture shakes by shakeMaxOffset * trauma^2 along the camera's own right and up and the trauma
     * decays by the rig's traumaDecay a second of tick time, so a hit is a shake(0.4) and an explosion a shake(1). An amount that is not above zero, or not finite, adds nothing
     * and answers 0. Two calls in one tick add, in the order the scripts ran in (a fold, each step held to 1: the same bits in every run and every replay, though from a trauma
     * that is not zero the other order can land one bit away). */
    int (*shake)(void* opaque, SupersonicEntity camera, float amount);

    /* Points the rig at `target`, a token of an entity (its stable id is what the rig keeps, so it survives a save). The token 0 CLEARS the target: the rig then leaves the camera
     * where it is. A token that names nothing (a destroyed entity) changes nothing and answers 0. The first tick after a target is set where there was none puts the camera on
     * the target exactly; from one target to another the camera follows across, by the rig's own smoothing. Replaces: the last call of the tick stands. */
    int (*setTarget)(void* opaque, SupersonicEntity camera, SupersonicEntity target);

    /* The orthographic view height the zoom heads for, in world units, inside the rig's limits and by its own smoothing; 0 lets go of it (the zoom stays where it is). A number that
     * is below zero or not finite changes nothing and answers 0. Replaces: the last call of the tick stands. */
    int (*setZoom)(void* opaque, SupersonicEntity camera, float orthoHeight);

    /* The rig's next tick puts the camera exactly on its goal: no smoothing, the velocity and the look-ahead cleared, the zoom on its target. For a scene change or a teleport. */
    int (*cut)(void* opaque, SupersonicEntity camera);
} SupersonicScriptCamera;

/* The effects block, appended in 14.15, see the history: play an effect (a prefab with an emitter and a lifetime) and stop one, both queued to the end of the tick that asked and in the
 * simulation (the entities are hashed, the lifetime is counted in ticks), while what it looks like is presentation. Scope: queued for both calls. */
#define SUPERSONIC_EFFECT_COLOUR      1   /* colour[0..3] applies */
#define SUPERSONIC_EFFECT_COUNT_SCALE 2   /* countScale applies */
#define SUPERSONIC_EFFECT_LIFETIME    4   /* lifetime applies */

/* What a script asks of an effect it plays. 32 bytes on every ABI; a part applies only when its flag is set. */
typedef struct SupersonicEffectParams {
    unsigned int flags;      /* the SUPERSONIC_EFFECT_* parts that apply */
    float colour[4];         /* RGB: the emitters' start and end colour; A: multiplies their alphas */
    float countScale;        /* multiplies each emitter's capacity, rate and burst counts */
    float lifetime;          /* seconds, read as ticks of the fixed step; at least one tick */
    unsigned int reserved;   /* zero */
} SupersonicEffectParams;

typedef struct SupersonicScriptEffects {
    void* opaque;

    /* Plays the effect at `prefabPath` with its root at `position` (null: the origin), `params` null for the prefab as authored. QUEUED: the root is made at the end of this tick and
     * the token returned is the one it will have (it names nothing until then). 0 for an empty path or a null one, a full spawn queue and ids that have run out. */
    SupersonicEntity (*playEffect)(void* opaque, const char* prefabPath, const float position[3], const SupersonicEffectParams* params);

    /* Ends an effect gracefully: its emitters stop emitting, and its root ends on a tick, after the longest particle lifetime. QUEUED, applied after this tick's spawns, so an effect
     * played this tick can be stopped this tick. Answers 1 when queued and 0 for a token that names nothing in this scene, for a null opaque and for a full queue (256 stops and spawns a tick). */
    int (*stopEffect)(void* opaque, SupersonicEntity effect);

    /* Whose effect `effect` is, for the fog of war (14.19, HS12): a game's FogHider (C++, core/VisionPresentation.hpp) then hides it whenever it does not show `owner`, its renderables always and its
     * particles, beams, lights and world UI when the game asked those of the FogHider (core/FogExtras.hpp), as it hides the unit's own. A game that runs no FogHider sees nothing of it. The fog's answer
     * about the owner is taken when this is applied and kept if the owner is gone before the next frame, so the effect of a unit that dies unseen stays unseen. `owner` 0 takes the effect from whoever
     * had it. QUEUED, applied after this tick's spawns and stops and before its destroys, so playEffect and then setOwner in one tick works; the last asked wins. Answers 1 when queued and 0 for an
     * effect that names nothing and is reserved for nothing, an owner that is neither 0 nor live nor reserved, a null opaque and a full queue (256 a tick). An owner that is gone when it is applied
     * changes nothing. Presentation: in no recording, no hash and no checkpoint, so a restore or a rewind forgets it. */
    int (*setOwner)(void* opaque, SupersonicEntity effect, SupersonicEntity owner);
} SupersonicScriptEffects;

/* The globals block, appended in 14.16, see the history: named numbers and strings the engine keeps across a level change (in the state hash and in the editor's snapshots), and a scene load
 * that says which kind it is. Scope: tick for the store (immediate), queued for loadSceneMode (the end of the frame, as loadScene). */
#define SUPERSONIC_LOAD_REPLACE 0   /* the load every scene load was: the whole world goes */
#define SUPERSONIC_LOAD_SWITCH  1   /* the entities that carry the PersistOnLoad tag, and what hangs from them, stay */

typedef struct SupersonicScriptGlobals {
    void* opaque;

    /* 1 when `name` holds a number, 0 when it does not and for a null or empty name. */
    int (*hasGlobal)(void* opaque, const char* name);

    /* The number `name` holds, or `fallback` for a name that holds none (a null or empty name included). */
    float (*getGlobal)(void* opaque, const char* name, float fallback);

    /* Stores a number, now. 1 when stored; 0, with nothing changed and one line in the log, for a name the store refuses (empty, over 64 bytes, a control character), a NaN or an infinity, and a NEW
     * name when 256 numbers are held already. */
    int (*setGlobal)(void* opaque, const char* name, float value);

    /* Copies the string `name` holds into `out` (at most `outSize - 1` bytes and a terminating zero; nothing for a null `out` or an `outSize` of 0) and answers its FULL length in bytes, so a
     * length of `outSize` or more says the buffer was too small. -1, with an empty string written, for a name that holds no string. */
    int (*getGlobalString)(void* opaque, const char* name, char* out, int outSize);

    /* Stores a string, now. 1 when stored; 0 for a bad name, a null value, a value over 1024 bytes, and a NEW name when 256 strings are held, with nothing changed and one line in the log. */
    int (*setGlobalString)(void* opaque, const char* name, const char* value);

    /* loadScene with a mode: SUPERSONIC_LOAD_REPLACE or SUPERSONIC_LOAD_SWITCH. QUEUED to the end of the frame; the path is copied. Any other mode, and a null or empty path, queue nothing (the first
     * with one line in the log). */
    void (*loadSceneMode)(void* opaque, const char* scenePath, int mode);

    /* 1 when the last scene load that was applied failed, 0 otherwise (and where nobody is driving a frame loop). */
    int (*lastLoadFailed)(void* opaque);
} SupersonicScriptGlobals;

/* The animation graph block, appended in 14.18, see the history: the parameters and states of an animator that an animation graph drives. Scope: tick (immediate). */
typedef struct SupersonicScriptAnimationGraph {
    void* opaque;

    /* Stores a Float, Int or Bool parameter of the entity's graph (0 is false), now. 1 when stored; 0 for a token that names nothing, an entity with no graph, a graph that cannot be read,
     * a name the graph does not declare and a value that is not finite. */
    int (*setParameter)(void* opaque, SupersonicEntity entity, const char* name, float value);

    /* Sets a Trigger parameter, which the next transition that reads it clears. 1 when set; 0 as setParameter, and for a parameter that is not a Trigger. */
    int (*setTrigger)(void* opaque, SupersonicEntity entity, const char* name);

    /* The parameter's value (what was set, else the graph's default) of a graph on a SIMULATED animator; `fallback` otherwise. */
    float (*getParameter)(void* opaque, SupersonicEntity entity, const char* name, float fallback);

    /* 1 when the layer of a graph on a SIMULATED animator is in `state` (a cross-fade counts the state it goes to), 0 otherwise. A null or empty `layer` is the first layer. */
    int (*isInState)(void* opaque, SupersonicEntity entity, const char* layer, const char* state);
} SupersonicScriptAnimationGraph;

/* Projectiles (14.19, HP1). A projectile is not a rigid body: ProjectileSystem sweeps it along its motion once a tick (core/ProjectileSystem.hpp). */

/* SupersonicScriptProjectileHit::flags. */
#define SUPERSONIC_PROJECTILE_TRIGGER 1u               /* what was hit is a trigger volume */
#define SUPERSONIC_PROJECTILE_STARTS_OVERLAPPING 2u    /* the projectile began inside it: fraction 0 */

/* SupersonicScriptProjectileHit::outcome. */
#define SUPERSONIC_PROJECTILE_STOPPED 0u   /* it stopped there, and is destroyed */
#define SUPERSONIC_PROJECTILE_PIERCED 1u   /* it went on through */
#define SUPERSONIC_PROJECTILE_BOUNCED 2u   /* it was reflected */

/* One hit of this tick. 88 bytes on every ABI, no padding: the three tokens first. */
typedef struct SupersonicScriptProjectileHit {
    SupersonicEntity projectile;  /* offset 0:  the projectile, as a token */
    SupersonicEntity other;       /* offset 8:  what it hit; 0 if that no longer exists */
    SupersonicEntity owner;       /* offset 16: who fired it, as spawn was told; 0 for no owner. It names the shooter even after the shooter is gone (a dead entity is not valid: entityValid) */
    float point[3];               /* offset 24: where it met the target */
    float normal[3];              /* offset 36: unit, from the target towards the projectile */
    float fraction;               /* offset 48: of the whole tick, also after a bounce */
    float approachSpeed;          /* offset 52: into the surface */
    unsigned int part;            /* offset 56: the tile map's cell or the mesh's triangle, else 0xFFFFFFFF */
    unsigned int flags;           /* offset 60: SUPERSONIC_PROJECTILE_TRIGGER, _STARTS_OVERLAPPING */
    unsigned int outcome;         /* offset 64: SUPERSONIC_PROJECTILE_STOPPED, _PIERCED or _BOUNCED */
    unsigned int surface;         /* offset 68: what `other` is made of, 0 for none */
    unsigned int hitbox;          /* offset 72: the hit zone met, SUPERSONIC_NO_HITBOX for a collider */
    unsigned int group;           /* offset 76: that zone's group, 0 for a collider */
    float damage;                 /* offset 80: that zone's multiplier, 1 for a collider */
    unsigned int reserved;        /* offset 84: written 0 */
} SupersonicScriptProjectileHit;

typedef struct SupersonicScriptProjectiles {
    void* opaque;

    /* A projectile fired: the prefab at `prefabPath` made at `position` with `velocity` (metres per second), its ProjectileComponent added if it has none, and `owner` as who fired it (never hit, and nothing
     * under it either; 0, or a token that names nothing, for nobody). QUEUED, as spawnPrefabEx is (and under its 256 a tick): made at the end of this tick and first moved in the next. Returns the token the
     * root will have; `owner` may be a token of an entity spawned earlier in this tick. 0 for a null or empty path, a null or non-finite vector, a full queue and ids that ran out; a prefab that cannot be
     * read leaves a token that names nothing. A root with a dynamic rigid body (or a parent) never moves as a projectile. It meets the hit zones of a character instead of its collider only when the prefab
     * authors "Projectile": {"HitHitboxes": true}; a script has no way to ask for that, and without it hitAt answers hitbox SUPERSONIC_NO_HITBOX and damage 1. */
    SupersonicEntity (*spawn)(void* opaque, const char* prefabPath, const float position[3],
                              const float velocity[3], SupersonicEntity owner);

    /* How many hits this tick's projectiles made (this tick's physics step ran before the scripts). 0 after a load, a Stop or a held tick. Scope: tick. */
    int (*hitCount)(void* opaque);

    /* Hit `index` of those, in the engine's order (by the projectile, then by the hit's place along its path): 1 and *outHit filled; 0, writing nothing, for an index outside 0 to hitCount - 1 or a
     * null outHit. A projectile or a target that has no token yet is given one, as raycast's entity is. Scope: tick. */
    int (*hitAt)(void* opaque, int index, SupersonicScriptProjectileHit* outHit);
} SupersonicScriptProjectiles;

/* First-person aim and recoil (14.19, HP10), on an entity with a PlayerAimComponent (core/PlayerAim.hpp): where it looks, kept as simulation state.
 *
 * ANGLES are radians: yaw 0 looks along +X and grows turning to the right, pitch up is positive (kept inside the component's limit).
 *
 * All six act at once (IMMEDIATE, on the tick), answer 1, or 0 and change nothing for a token that names nothing, an entity without the components the call needs, a null pointer it needs and any argument
 * that is not finite. A switched-off entity is not refused (as in C++). The sine and cosine are the engine's deterministic ones.
 *
 * THE RECOIL SPRINGS BACK ONLY WHEN THE GAME CALLS PlayerAimSystem::Update (which also turns the aim by the input and is its C++ layer's to call; the engine never does). A game of scripts alone keeps the
 * recoil it kicked. */
typedef struct SupersonicScriptAim {
    void* opaque;

    /* The aim's yaw and pitch, without the recoil; either pointer may be null. */
    int (*angles)(void* opaque, SupersonicEntity entity, float* outYaw, float* outPitch);

    /* Turns the aim right and up by angles (PlayerAimSystem::Look), and moves the camera with it when the aim drives it. */
    int (*look)(void* opaque, SupersonicEntity entity, float yawRight, float pitchUp);

    /* A shot's kick added to the recoil offset, up and right positive, and the shot counted. Needs a RecoilComponent too. */
    int (*kick)(void* opaque, SupersonicEntity entity, float pitchUp, float yawRight);

    /* The next shot's kick from the RecoilComponent's pattern, times `scale`: its next entry, the last one past the end. 0 for an empty pattern, and no shot is counted then. */
    int (*fire)(void* opaque, SupersonicEntity entity, float scale);

    /* Where a shot goes now: the unit vector of the aim plus the recoil. */
    int (*direction)(void* opaque, SupersonicEntity entity, float outDirection[3]);

    /* A direction uniformly inside the cone of `halfAngle` radians about `direction`, drawn from the entity's own "aim.spread" stream: two draws when it answers 1, none when it answers 0. */
    int (*spread)(void* opaque, SupersonicEntity entity, float halfAngle, float outDirection[3]);
} SupersonicScriptAim;

/* Ragdolls (14.19, HP8): a skinned character whose joints are moved by bodies (core/RagdollSystem.hpp). */

/* SupersonicRagdollActivation::flags. */
#define SUPERSONIC_RAGDOLL_HAS_VELOCITY      1u   /* velocity[] is every body's; without it, the character's own rigid body's */
#define SUPERSONIC_RAGDOLL_HAS_IMPULSE_POINT 2u   /* impulsePoint[] is where the impulse lands, on the bone nearest it; without it, the first bone, at its centre */

/* How a character goes limp. 44 bytes on every ABI, no padding. Every float must be finite, the ones the flags do not read too. */
typedef struct SupersonicRagdollActivation {
    unsigned int flags;       /* offset 0:  SUPERSONIC_RAGDOLL_*; any other bit is refused */
    float velocity[3];        /* offset 4:  metres per second */
    float impulse[3];         /* offset 16: newton seconds, added on top; zeros for none */
    float impulsePoint[3];    /* offset 28: in the world */
    float blendSeconds;       /* offset 40: the picture turns from the animation into the fall over this long (a simulated animator only); 0 at once; not negative */
} SupersonicRagdollActivation;

typedef struct SupersonicScriptRagdoll {
    void* opaque;

    /* Makes the character a ragdoll (RagdollSystem::Activate). QUEUED: made at the end of this tick, so isRagdoll answers 0 until the next. `how` null is all defaults. `fromJoint` null or empty makes the whole
     * body a ragdoll, else a PARTIAL one: bodies for the bones at and below that joint only. `character` may be a token of an entity spawned earlier in this tick; the string is copied. Returns 1 when queued,
     * 0 for a token that names nothing and is reserved for nothing, a non-finite field, a negative blendSeconds, an unknown flag, a joint name over 256 bytes and a full queue (256 activations and
     * deactivations a tick in all). 1 does not promise a ragdoll: the engine refuses at the end of the tick, with a line in the log, what it would refuse from C++ (no rig, a definition that does not load, a
     * character that is one already, a partial one of a character whose animator is not simulated). The C++ pose (RagdollActivation::pose) is not exposed: it starts in the animator's or the rest pose. */
    int (*activate)(void* opaque, SupersonicEntity character, const SupersonicRagdollActivation* how, const char* fromJoint);

    /* Takes a ragdoll's bodies away and gives the animation back (RagdollSystem::Deactivate). QUEUED, with the activations, in the order asked; the same returns. Does nothing at the end of the tick for an
     * entity that is not a ragdoll. */
    int (*deactivate)(void* opaque, SupersonicEntity character);

    /* 1 when the character is a ragdoll (whole, partial or frozen), 0 otherwise and for a token that names nothing. Scope: tick. */
    int (*isRagdoll)(void* opaque, SupersonicEntity character);

    /* 1 when the ragdoll is partial (only a limb or the upper body is limp), 0 otherwise. Scope: tick. */
    int (*isPartial)(void* opaque, SupersonicEntity character);
} SupersonicScriptRagdoll;

/* Decals (14.19, HP4): a mark placed on a surface as an entity (core/Decals.hpp, Decals::Place). The decal pool's presentation settings are not the script's but for the distance. */

/* SupersonicDecal::flags. */
#define SUPERSONIC_DECAL_HAS_LIFETIME 1u   /* lifetimeTicks applies; without it, the engine's 1800 (30 s at 60 ticks) */
#define SUPERSONIC_DECAL_HAS_FADE     2u   /* fadeTicks applies; without it, 120, and no longer than the life */
#define SUPERSONIC_DECAL_UNLIT        4u   /* drawn with no lighting */

/* What a script asks of a decal it places. 64 bytes on every ABI, no padding. The colour is read as given: a record zeroed and not filled has alpha 0 and shows nothing. */
typedef struct SupersonicDecal {
    unsigned int flags;           /* offset 0:  SUPERSONIC_DECAL_*; any other bit is refused */
    float point[3];               /* offset 4:  on the surface, in the world */
    float normal[3];              /* offset 16: out of it; not zero, any length */
    float size;                   /* offset 28: metres, square; 0 = 0.15 m */
    float roll;                   /* offset 32: radians about the normal */
    unsigned int lifetimeTicks;   /* offset 36: read with HAS_LIFETIME; 0 = until the capacity (256) takes it */
    unsigned int fadeTicks;       /* offset 40: read with HAS_FADE; the last ticks, over which it fades */
    float color[4];               /* offset 44: times the material's */
    unsigned int blend;           /* offset 60: 0 alpha, 1 additive, 2 premultiplied */
} SupersonicDecal;

typedef struct SupersonicScriptDecals {
    void* opaque;

    /* Places a decal: the `.material` at `materialPath` (null or empty: a plain square of the colour), lying on `on` and riding it, or in the world for `on` 0. QUEUED: made at the end of this tick by
     * Decals::Place, which takes the oldest of those it made past 256. No token is given back. Returns 1 when queued, 0 for a null record, a non-finite field, a zero normal, a negative size, an unknown blend or
     * flag, a token that names nothing and is reserved for nothing, and a full queue (256 a tick). The engine refuses at the end of the tick what it refuses from C++: a surface that is destroyed by then, skinned,
     * animated or wearing hit zones. A surface destroyed at the same boundary takes its decal with it. */
    int (*place)(void* opaque, const SupersonicDecal* decal, const char* materialPath, SupersonicEntity on);

    /* Decals farther than `metres` from the camera are not drawn; 0 or below draws them at any distance. 1 when set, 0 for a number that is not finite. Frame scope: it changes what is drawn and nothing the
     * simulation computes, and Stop in the editor puts back what Play found. */
    int (*setMaxDistance)(void* opaque, float metres);
} SupersonicScriptDecals;

/* Debug lines in the world (14.19, card S22a's step 6). Every call is void, so a script can not branch on what is drawn, and nothing drawn is in the state hash. The lines belong to the TICK: the engine empties
 * them before the first script of the next one, so a script that draws every tick sees its lines stay and a frame with no tick keeps the last tick's. They go over the geometry until setDepthTested(1), which
 * is the script's own and is off again for the next script. A null pointer, a number that is not finite, a radius not above 0 or a zero normal draws nothing. Every windowed run shows them, a packaged game's
 * too: it is a developer's aid, and a shipped script should not call it. In a run with no window every call does nothing. */
typedef struct SupersonicScriptDebug {
    void* opaque;
    void (*line)(void* opaque, const float from[3], const float to[3], const float rgba[4]);
    void (*circle)(void* opaque, const float centre[3], float radius, const float normal[3], const float rgba[4]);   /* 32 segments, in the plane of `normal` */
    void (*box)(void* opaque, const float min[3], const float max[3], const float rgba[4]);                          /* axis aligned */
    void (*sphere)(void* opaque, const float centre[3], float radius, const float rgba[4]);                          /* three great circles */
    void (*capsule)(void* opaque, const float a[3], const float b[3], float radius, const float rgba[4]);
    void (*setDepthTested)(void* opaque, int depthTested);                                                           /* nonzero: hidden by the geometry in front */
} SupersonicScriptDebug;

/* Per-entity state handed to a script each tick. The engine copies values in
 * before the call and copies them back out afterwards - after the LAST script of the
 * pass, from 14. */
typedef struct SupersonicScriptContext {
    /* THE FIXED TICK, not the frame. Scripts run inside the simulation loop
     * as of API 11, so this is the authored tick length and is the same number
     * on every machine - which is what makes a script's motion reproducible
     * rather than a function of how fast the display is keeping up.
     *
     * The version bump is for this line and not for any struct member: the
     * layout is unchanged and the MEANING is not, which is worse, because a
     * version check cannot see it and nothing about a stale plugin would look
     * wrong. It would simply move at the wrong speed. */
    float deltaTime;      /* seconds of simulated time this tick             */
    float elapsed;        /* seconds this script has been running         */
    float position[3];    /* in/out                                        */
    float rotation[3];    /* in/out, radians, Euler XYZ                    */
    float scale[3];       /* in/out                                        */

    /* Explicit padding, 4 bytes at offset 44. entityId is 64 bits and is at 48 on every
     * ABI; before it was 32 bits at 44 and the next member started at 48. Naming the gap
     * is what makes a 32-bit ARM plugin and a 64-bit engine agree where it is. Zero. */
    unsigned int reserved0;

    SupersonicEntity entityId; /* this script's own entity: a token, see its typedef */

    /* Never null. Valid only for the duration of the call. */
    const SupersonicScriptInput* input;
    const SupersonicScriptPhysics* physics;
    const SupersonicScriptAnimation* animation;
    const SupersonicScriptUI* ui;
    const SupersonicScriptData* data;
    const SupersonicScriptWorld* world;
    const SupersonicScriptLog* log;   /* appended in 14.0 */
    const SupersonicScriptLookup* lookup;   /* appended in 14.1 */
    const SupersonicScriptEvents* events;   /* appended in 14.1 */
    const SupersonicScriptTime* timeControl;   /* appended in 14.2 */
    /* Named "rng" and not "random", which would shadow random() from <stdlib.h> in a plugin that includes it. */
    const SupersonicScriptRandom* rng;   /* appended in 14.3 */
    const SupersonicScriptCharacter* character;   /* appended in 14.8 */
    const SupersonicScriptAudio* audio;   /* appended in 14.9 */
    const SupersonicScriptWidgets* widgets;   /* appended in 14.11 */
    const SupersonicScriptAnimationEx* animationEx;   /* appended in 14.12 */
    const SupersonicScriptEmitter* emitter;   /* appended in 14.13 */
    const SupersonicScriptCamera* camera;   /* appended in 14.14 */
    const SupersonicScriptEffects* effects;   /* appended in 14.15 */
    const SupersonicScriptGlobals* globals;   /* appended in 14.16 */
    const SupersonicScriptAnimationGraph* animGraph;   /* appended in 14.18 */
    const SupersonicScriptProjectiles* projectiles;   /* appended in 14.19 */
    const SupersonicScriptAim* aim;   /* appended in 14.19 */
    const SupersonicScriptRagdoll* ragdoll;   /* appended in 14.19 */
    const SupersonicScriptDecals* decals;   /* appended in 14.19 */
    const SupersonicScriptDebug* debug;   /* appended in 14.19 */
} SupersonicScriptContext;

typedef void (*SupersonicScriptUpdateFn)(SupersonicScriptContext* context);

/* Passed to the plugin so it can announce what it provides. */
typedef struct SupersonicScriptHost {
    int apiVersion;
    void* opaque;
    void (*registerScript)(void* opaque, const char* name, SupersonicScriptUpdateFn update);

    /* The engine's minor: how many slots of each block it has. The plugin may not use a slot
     * past the minor it was built against, and the engine will not load one built against a
     * higher minor than its own, so this is for a plugin that wants to ask. Appended in 14.0. */
    int apiMinor;
} SupersonicScriptHost;

/* Every plugin must export exactly these three symbols (the first two from 14: version 13
 * and before exported two). The version is the MAJOR. */
typedef int  (*SupersonicScriptPluginVersionFn)(void);
typedef int  (*SupersonicScriptPluginMinorFn)(void);
typedef void (*SupersonicScriptPluginRegisterFn)(SupersonicScriptHost* host);

#define SUPERSONIC_SCRIPT_PLUGIN_VERSION_SYMBOL  "SupersonicScriptPluginVersion"
#define SUPERSONIC_SCRIPT_PLUGIN_MINOR_SYMBOL    "SupersonicScriptPluginMinor"
#define SUPERSONIC_SCRIPT_PLUGIN_REGISTER_SYMBOL "SupersonicScriptPluginRegister"

/* Defines the version and minor exports, from the header the plugin is compiled against, so a
 * plugin cannot report a number other than the one it was built with. Write it once at file
 * scope in the plugin; the register function is the plugin's own. A plugin that writes the
 * exports by hand and forgets the minor is refused with a message that names it. */
#define SUPERSONIC_SCRIPT_PLUGIN_EXPORTS \
    SUPERSONIC_SCRIPT_EXTERN_C SUPERSONIC_SCRIPT_EXPORT int SupersonicScriptPluginVersion(void) { \
        return SUPERSONIC_SCRIPT_API_VERSION; \
    } \
    SUPERSONIC_SCRIPT_EXTERN_C SUPERSONIC_SCRIPT_EXPORT int SupersonicScriptPluginMinor(void) { \
        return SUPERSONIC_SCRIPT_API_MINOR; \
    }

/* ------------------------------------------------------------------------
 * Layout pins.
 *
 * The instruction at the top of this file - bump the version on any change to
 * the structs - was enforced by an integer comparison and nothing else. The
 * engine checks that the plugin reports the same SUPERSONIC_SCRIPT_API_VERSION
 * it was built with, which catches a plugin someone remembered to bump and is
 * silent about the case that actually happens.
 *
 * That case is the normal hot-reload workflow. Rebuilding ONLY the plugin while
 * the engine keeps running is the entire point of the feature, so editing a
 * struct here and rebuilding the plugin target gives two matching version
 * integers and two different memory layouts. position[3] is then copied in and
 * back out, every frame, per scripted entity, through fields that are no longer
 * where the other side believes they are.
 *
 * These pins make that a compile error in the plugin instead. Change a struct
 * without bumping the version and the plugin stops building, which is the only
 * moment anyone is in a position to notice.
 *
 * THEY ARE UNCONDITIONAL, and for three versions (11, 12 and 13) they were not:
 * they sat inside a preprocessor conditional on the version being exactly 10 and
 * compiled to nothing from 11 on, while the comment above them and ARCHITECTURE.md
 * said they made a change impossible to forget. tests/test_scriptabi.cpp reads
 * this file and fails if ANY preprocessor conditional in it names the version or the
 * minor (whatever the spelling: ==, >=, defined(), #elif), or if a pin stands inside
 * a conditional other than the include guard. It is held against a dozen spellings of
 * the mistake, so the guard itself is known to be able to fail.
 *
 * Two kinds of pin. For each minor, the offset of the LAST member that minor added is
 * frozen: it never changes, whatever is appended after it. And the current size of each
 * block is pinned: it moves, by one slot, with every append, and the same change adds the
 * minor's frozen pin. Adding a slot therefore means editing this block, which is the point.
 *
 * The sizes are expressed in sizeof(void*) rather than absolute bytes so a
 * 32-bit target is not held to 64-bit numbers. They do assume a function
 * pointer is the same width as a data pointer, which is true everywhere this
 * engine builds; if that ever stops being true, this failing is the signal to
 * look rather than something to widen.
 */
#ifdef __cplusplus
#  define SUPERSONIC_ABI_ASSERT(cond, msg) static_assert(cond, msg)
#  define SUPERSONIC_ABI_ALIGNOF(type) alignof(type)
#else
#  define SUPERSONIC_ABI_ASSERT(cond, msg) _Static_assert(cond, msg)
#  define SUPERSONIC_ABI_ALIGNOF(type) _Alignof(type)
#endif

/* x rounded up to a multiple of a (a power of two). */
#define SUPERSONIC_ABI_ROUNDUP(x, a) (((x) + (a) - 1) / (a) * (a))

/* The token is 64 bits on every ABI, which is what makes a 32-bit plugin and a 64-bit engine agree. */
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicEntity) == 8, "SupersonicEntity is 64 bits");

/* The blocks as of the current minor: their size, in pointers. */
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptInput) == 11 * sizeof(void*),
    "SupersonicScriptInput changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptPhysics) == 17 * sizeof(void*),
    "SupersonicScriptPhysics changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptAnimation) == 3 * sizeof(void*),
    "SupersonicScriptAnimation changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptUI) == 10 * sizeof(void*),
    "SupersonicScriptUI changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptData) == 4 * sizeof(void*),
    "SupersonicScriptData changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptWorld) == 17 * sizeof(void*),
    "SupersonicScriptWorld changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptLog) == 2 * sizeof(void*),
    "SupersonicScriptLog changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptLookup) == 8 * sizeof(void*),
    "SupersonicScriptLookup changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptEvents) == 5 * sizeof(void*),
    "SupersonicScriptEvents changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptTime) == 4 * sizeof(void*),
    "SupersonicScriptTime changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptRandom) == 5 * sizeof(void*),
    "SupersonicScriptRandom changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptCharacter) == 6 * sizeof(void*),
    "SupersonicScriptCharacter changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptAudio) == 11 * sizeof(void*),
    "SupersonicScriptAudio changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptWidgets) == 13 * sizeof(void*),
    "SupersonicScriptWidgets changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptAnimationEx) == 12 * sizeof(void*),
    "SupersonicScriptAnimationEx changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicAnimationEvent) == 32,
    "SupersonicAnimationEvent changed; it is 32 bytes on every ABI");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptEmitter) == 6 * sizeof(void*),
    "SupersonicScriptEmitter changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptCamera) == 5 * sizeof(void*),
    "SupersonicScriptCamera changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptEffects) == 4 * sizeof(void*),
    "SupersonicScriptEffects changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicEffectParams) == 32,
    "SupersonicEffectParams changed; it is 32 bytes on every ABI");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptGlobals) == 8 * sizeof(void*),
    "SupersonicScriptGlobals changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptAnimationGraph) == 5 * sizeof(void*),
    "SupersonicScriptAnimationGraph changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptRagdoll) == 5 * sizeof(void*),
    "SupersonicScriptRagdoll changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicRagdollActivation) == 44,
    "SupersonicRagdollActivation changed; it is 44 bytes on every ABI");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptDecals) == 3 * sizeof(void*),
    "SupersonicScriptDecals changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptDebug) == 7 * sizeof(void*),
    "SupersonicScriptDebug changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicDecal) == 64,
    "SupersonicDecal changed; it is 64 bytes on every ABI");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptHost) == 4 * sizeof(void*),
    "SupersonicScriptHost changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");

/* 14.0, frozen: the last member each block had when the minor was cut. */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptInput, cursorMode) == 7 * sizeof(void*), "14.0 input layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptPhysics, isGrounded) == 2 * sizeof(void*), "14.0 physics layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAnimation, isPlaying) == 2 * sizeof(void*), "14.0 animation layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptUI, wasSubmitted) == 7 * sizeof(void*), "14.0 ui layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptData, setState) == 3 * sizeof(void*), "14.0 data layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWorld, loadScene) == 8 * sizeof(void*), "the 13 world layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWorld, entityValid) == 9 * sizeof(void*), "14.0 world layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWorld, getPosition) == 10 * sizeof(void*), "14.0 world layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWorld, getWorldPosition) == 11 * sizeof(void*), "14.0 world layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWorld, setPosition) == 12 * sizeof(void*), "14.0 world layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptLog, message) == 1 * sizeof(void*), "14.0 log layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptHost, apiMinor) == 3 * sizeof(void*), "14.0 host layout changed");

/* 14.1, frozen the same way: the last member of each block the minor added, and the event record, which
 * a plugin reads by offset and which is 40 bytes on every ABI. */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptLookup, removeFromGroup) == 7 * sizeof(void*), "14.1 lookup layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptEvents, at) == 4 * sizeof(void*), "14.1 events layout changed");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicEvent) == 40, "SupersonicEvent changed size");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicEvent, kind) == 0 && offsetof(SupersonicEvent, name) == 4 &&
                      offsetof(SupersonicEvent, source) == 8 && offsetof(SupersonicEvent, target) == 16 &&
                      offsetof(SupersonicEvent, value) == 24, "14.1 event layout changed");

/* 14.2, frozen: the last member of the block the minor added. */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptTime, requestWorldHold) == 3 * sizeof(void*), "14.2 time layout changed");

/* 14.3, frozen: the last member of the block the minor added. */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptRandom, chance) == 4 * sizeof(void*), "14.3 random layout changed");

/* 14.5, frozen: S1's four physics slots (3 to 6, after isGrounded) and the world block's contactAtEx (13, after setPosition). */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptPhysics, raycastEx) == 3 * sizeof(void*), "14.5 physics layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptPhysics, isGroundedEx) == 4 * sizeof(void*), "14.5 physics layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptPhysics, layerMask) == 5 * sizeof(void*), "14.5 physics layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptPhysics, ignoreCollision) == 6 * sizeof(void*), "14.5 physics layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWorld, contactAtEx) == 13 * sizeof(void*), "14.5 world layout changed");

/* 14.6, frozen: the last member of the world block the minor appended to, and the first (the three slots are 14, 15 and 16, after 14.5's contactAtEx at 13). */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWorld, spawnPrefabEx) == 14 * sizeof(void*), "14.6 world layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWorld, setActive) == 15 * sizeof(void*), "14.6 world layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWorld, isActive) == 16 * sizeof(void*), "14.6 world layout changed");

/* 14.7, frozen: the members the minor added to the physics block (S3's raycastAll and overlap, X1's shapeCast: slots 7, 8 and 9, after 14.5's four at
 * 3 to 6; the cards of later minors append after them and add their own pins), and the records, which a plugin reads and writes by offset. */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptPhysics, raycastAll) == 7 * sizeof(void*), "14.7 physics layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptPhysics, overlap) == 8 * sizeof(void*), "14.7 physics layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptPhysics, shapeCast) == 9 * sizeof(void*), "14.7 physics layout changed");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptShapeHit) == 48, "SupersonicScriptShapeHit changed size");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptShapeHit, point) == 0 && offsetof(SupersonicScriptShapeHit, normal) == 12 &&
                      offsetof(SupersonicScriptShapeHit, distance) == 24 && offsetof(SupersonicScriptShapeHit, fraction) == 28 &&
                      offsetof(SupersonicScriptShapeHit, penetration) == 32 && offsetof(SupersonicScriptShapeHit, flags) == 36 &&
                      offsetof(SupersonicScriptShapeHit, entity) == 40, "14.7 shape hit layout changed");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptRayHit) == 40, "SupersonicScriptRayHit changed size");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptRayHit, point) == 0 && offsetof(SupersonicScriptRayHit, normal) == 12 &&
                      offsetof(SupersonicScriptRayHit, distance) == 24 && offsetof(SupersonicScriptRayHit, flags) == 28 &&
                      offsetof(SupersonicScriptRayHit, entity) == 32, "14.7 ray hit layout changed");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptShape) == 48, "SupersonicScriptShape changed size");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptShape, kind) == 0 && offsetof(SupersonicScriptShape, centre) == 4 &&
                      offsetof(SupersonicScriptShape, rotation) == 16 && offsetof(SupersonicScriptShape, radius) == 28 &&
                      offsetof(SupersonicScriptShape, height) == 32 && offsetof(SupersonicScriptShape, halfExtent) == 36,
                      "14.7 shape layout changed");

/* 14.8, frozen: the character block (S2) and its record, which a plugin reads by offset: 72 bytes on every ABI, the 64-bit token last at 64. */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptCharacter, move) == 1 * sizeof(void*), "14.8 character layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptCharacter, moveKinematic) == 2 * sizeof(void*), "14.8 character layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptCharacter, addImpulse) == 3 * sizeof(void*), "14.8 character layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptCharacter, addImpulseAtPoint) == 4 * sizeof(void*), "14.8 character layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptCharacter, trySetHeight) == 5 * sizeof(void*), "14.8 character layout changed");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicCharacterState) == 72, "SupersonicCharacterState changed size");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicCharacterState, grounded) == 0 && offsetof(SupersonicCharacterState, onWall) == 4 &&
                      offsetof(SupersonicCharacterState, onCeiling) == 8 && offsetof(SupersonicCharacterState, ticksSinceGrounded) == 12 &&
                      offsetof(SupersonicCharacterState, floorNormal) == 16 && offsetof(SupersonicCharacterState, wallNormal) == 28 &&
                      offsetof(SupersonicCharacterState, floorVelocity) == 40 && offsetof(SupersonicCharacterState, velocity) == 52 &&
                      offsetof(SupersonicCharacterState, floorEntity) == 64, "14.8 character state layout changed");

/* 14.9, frozen: the audio block (S11), every slot, a block of its own after the character block. */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAudio, play) == 1 * sizeof(void*), "14.9 audio layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAudio, playAt) == 2 * sizeof(void*), "14.9 audio layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAudio, stop) == 3 * sizeof(void*), "14.9 audio layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAudio, setVolume) == 4 * sizeof(void*), "14.9 audio layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAudio, setPitch) == 5 * sizeof(void*), "14.9 audio layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAudio, pause) == 6 * sizeof(void*), "14.9 audio layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAudio, seek) == 7 * sizeof(void*), "14.9 audio layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAudio, isPlaying) == 8 * sizeof(void*), "14.9 audio layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAudio, wasFinished) == 9 * sizeof(void*), "14.9 audio layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAudio, setGroupVolume) == 10 * sizeof(void*), "14.9 audio layout changed");
/* 14.10 (S12), frozen: the three members the minor added to the input block, slots 8, 9 and 10 after 14.0's cursorMode at 7. */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptInput, padConnected) == 8 * sizeof(void*), "14.10 input layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptInput, rumble) == 9 * sizeof(void*), "14.10 input layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptInput, vibrate) == 10 * sizeof(void*), "14.10 input layout changed");
/* 14.11, frozen: the widgets block (S14), every slot, and the event kind it added. */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWidgets, isChecked) == 1 * sizeof(void*), "14.11 widgets layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWidgets, setChecked) == 2 * sizeof(void*), "14.11 widgets layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWidgets, getValue) == 3 * sizeof(void*), "14.11 widgets layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWidgets, setValue) == 4 * sizeof(void*), "14.11 widgets layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWidgets, wasChanged) == 5 * sizeof(void*), "14.11 widgets layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWidgets, setEnabled) == 6 * sizeof(void*), "14.11 widgets layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWidgets, setFocus) == 7 * sizeof(void*), "14.11 widgets layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWidgets, setNavigation) == 8 * sizeof(void*), "14.11 widgets layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWidgets, uiScale) == 9 * sizeof(void*), "14.11 widgets layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWidgets, setUiScale) == 10 * sizeof(void*), "14.11 widgets layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWidgets, setImage) == 11 * sizeof(void*), "14.11 widgets layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAnimationEx, tweenStart) == 1 * sizeof(void*), "14.12 animationEx layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAnimationEx, tweenStop) == 2 * sizeof(void*), "14.12 animationEx layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAnimationEx, tweenIsActive) == 3 * sizeof(void*), "14.12 animationEx layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAnimationEx, tweenIsFinished) == 4 * sizeof(void*), "14.12 animationEx layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAnimationEx, spritePlay) == 5 * sizeof(void*), "14.12 animationEx layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAnimationEx, spriteStop) == 6 * sizeof(void*), "14.12 animationEx layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAnimationEx, spriteRestart) == 7 * sizeof(void*), "14.12 animationEx layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAnimationEx, spriteSetFrame) == 8 * sizeof(void*), "14.12 animationEx layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAnimationEx, spriteIsFinished) == 9 * sizeof(void*), "14.12 animationEx layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAnimationEx, spriteEventCount) == 10 * sizeof(void*), "14.12 animationEx layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAnimationEx, spriteEventAt) == 11 * sizeof(void*), "14.12 animationEx layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicAnimationEvent, entity) == 0, "14.12 animation event layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicAnimationEvent, kind) == 8, "14.12 animation event layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicAnimationEvent, name) == 12, "14.12 animation event layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicAnimationEvent, clip) == 16, "14.12 animation event layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicAnimationEvent, frame) == 20, "14.12 animation event layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicAnimationEvent, time) == 24, "14.12 animation event layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicAnimationEvent, reserved) == 28, "14.12 animation event layout changed");
SUPERSONIC_ABI_ASSERT(SUPERSONIC_ANIM_EVENT_SPRITE_FINISHED == 1, "the animation event kinds a script is handed are numbers 0 and 1");
SUPERSONIC_ABI_ASSERT(SUPERSONIC_EVENT_UI_VALUE_CHANGED == 3, "the UI_VALUE_CHANGED event kind is number 3");
/* 14.14, frozen: the camera block (S16), every slot. */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptCamera, shake) == 1 * sizeof(void*), "14.14 camera layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptCamera, setTarget) == 2 * sizeof(void*), "14.14 camera layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptCamera, setZoom) == 3 * sizeof(void*), "14.14 camera layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptCamera, cut) == 4 * sizeof(void*), "14.14 camera layout changed");

/* 14.15, frozen: the effects block (S27), every slot, the parameter record a plugin fills by offset, and the flags. */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptEffects, playEffect) == 1 * sizeof(void*), "14.15 effects layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptEffects, stopEffect) == 2 * sizeof(void*), "14.15 effects layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicEffectParams, flags) == 0 && offsetof(SupersonicEffectParams, colour) == 4 &&
                      offsetof(SupersonicEffectParams, countScale) == 20 && offsetof(SupersonicEffectParams, lifetime) == 24 &&
                      offsetof(SupersonicEffectParams, reserved) == 28, "14.15 effect params layout changed");
SUPERSONIC_ABI_ASSERT(SUPERSONIC_EFFECT_COLOUR == 1 && SUPERSONIC_EFFECT_COUNT_SCALE == 2 && SUPERSONIC_EFFECT_LIFETIME == 4,
                      "the effect parameter flags are the numbers 1, 2 and 4");

/* 14.16, frozen: the globals block (S19), every slot, and the two load modes. */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptGlobals, hasGlobal)       == 1 * sizeof(void*), "14.16 globals layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptGlobals, getGlobal)       == 2 * sizeof(void*), "14.16 globals layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptGlobals, setGlobal)       == 3 * sizeof(void*), "14.16 globals layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptGlobals, getGlobalString) == 4 * sizeof(void*), "14.16 globals layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptGlobals, setGlobalString) == 5 * sizeof(void*), "14.16 globals layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptGlobals, loadSceneMode)   == 6 * sizeof(void*), "14.16 globals layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptGlobals, lastLoadFailed)  == 7 * sizeof(void*), "14.16 globals layout changed");
SUPERSONIC_ABI_ASSERT(SUPERSONIC_LOAD_REPLACE == 0 && SUPERSONIC_LOAD_SWITCH == 1, "the load modes are the numbers 0 and 1");

/* The context is pinned member by member, not just by total size: reordering
 * two float[3] fields leaves sizeof unchanged and swaps rotation with scale.
 * Offsets, not sizes, up to the first pointer: they are the same on every ABI. */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, deltaTime) == 0,  "context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, elapsed)   == 4,  "context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, position)  == 8,  "context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, rotation)  == 20, "context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, scale)     == 32, "context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, reserved0) == 44, "context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, entityId)  == 48, "context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, input)     == 56, "context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, physics)   == 56 + 1 * sizeof(void*), "context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, animation) == 56 + 2 * sizeof(void*), "context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, ui)        == 56 + 3 * sizeof(void*), "context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, data)      == 56 + 4 * sizeof(void*), "context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, world)     == 56 + 5 * sizeof(void*), "context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, log)       == 56 + 6 * sizeof(void*), "14.0 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, lookup)    == 56 + 7 * sizeof(void*), "14.1 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, events)    == 56 + 8 * sizeof(void*), "14.1 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, timeControl) == 56 + 9 * sizeof(void*), "14.2 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, rng)       == 56 + 10 * sizeof(void*), "14.3 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, character) == 56 + 11 * sizeof(void*), "14.8 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, audio)     == 56 + 12 * sizeof(void*), "14.9 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, widgets)   == 56 + 13 * sizeof(void*), "14.11 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, animationEx) == 56 + 14 * sizeof(void*), "14.12 context layout changed");
/* 14.13, frozen: the emitter block (X6), every slot, and the context pointer that carries it. The pointer sits after S18's 14.12 `animationEx` and before S16's 14.14
 * `camera`, which is the order of the minors (the Wave 3 merge put the three lanes' blocks in it). */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptEmitter, play)  == 1 * sizeof(void*), "14.13 emitter layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptEmitter, pause) == 2 * sizeof(void*), "14.13 emitter layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptEmitter, stop)  == 3 * sizeof(void*), "14.13 emitter layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptEmitter, clear) == 4 * sizeof(void*), "14.13 emitter layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptEmitter, burst) == 5 * sizeof(void*), "14.13 emitter layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, emitter)   == 56 + 15 * sizeof(void*), "14.13 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, camera)    == 56 + 16 * sizeof(void*), "14.14 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, effects)   == 56 + 17 * sizeof(void*), "14.15 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, globals)   == 56 + 18 * sizeof(void*), "14.16 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptUI, setTextKey) == 8 * sizeof(void*), "14.17 ui layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptUI, setTextArg) == 9 * sizeof(void*), "14.17 ui layout changed");
/* 14.18, frozen: the animation graph block (HP13), every slot. */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAnimationGraph, setParameter) == 1 * sizeof(void*), "14.18 animation graph layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAnimationGraph, setTrigger)   == 2 * sizeof(void*), "14.18 animation graph layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAnimationGraph, getParameter) == 3 * sizeof(void*), "14.18 animation graph layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAnimationGraph, isInState)    == 4 * sizeof(void*), "14.18 animation graph layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, animGraph) == 56 + 19 * sizeof(void*), "14.18 context layout changed");
/* 14.19, frozen: the physics block's seven (slots 10 to 16, after 14.7's shapeCast at 9), the two new blocks, every slot, their records, which a plugin reads by offset, and the numbers. */
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptPhysics, surfaceOf) == 10 * sizeof(void*), "14.19 physics layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptPhysics, surfaceId) == 11 * sizeof(void*), "14.19 physics layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptPhysics, contactSurface) == 12 * sizeof(void*), "14.19 physics layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptPhysics, raycastSurface) == 13 * sizeof(void*), "14.19 physics layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptPhysics, shapeCastSurface) == 14 * sizeof(void*), "14.19 physics layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptPhysics, raycastHitboxes) == 15 * sizeof(void*), "14.19 physics layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptPhysics, overlapHitboxes) == 16 * sizeof(void*), "14.19 physics layout changed");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptHitboxHit) == 56, "SupersonicScriptHitboxHit changed size");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptHitboxHit, entity) == 0 && offsetof(SupersonicScriptHitboxHit, hitbox) == 8 &&
                      offsetof(SupersonicScriptHitboxHit, group) == 12 && offsetof(SupersonicScriptHitboxHit, damage) == 16 &&
                      offsetof(SupersonicScriptHitboxHit, distance) == 20 && offsetof(SupersonicScriptHitboxHit, point) == 24 &&
                      offsetof(SupersonicScriptHitboxHit, normal) == 36 && offsetof(SupersonicScriptHitboxHit, flags) == 48 &&
                      offsetof(SupersonicScriptHitboxHit, surface) == 52, "14.19 hit zone layout changed");
SUPERSONIC_ABI_ASSERT(SUPERSONIC_NO_HITBOX == 0xFFFFFFFFu, "14.19 numbers changed");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptProjectiles) == 4 * sizeof(void*),
    "SupersonicScriptProjectiles changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptProjectiles, spawn) == 1 * sizeof(void*), "14.19 projectiles layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptProjectiles, hitCount) == 2 * sizeof(void*), "14.19 projectiles layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptProjectiles, hitAt) == 3 * sizeof(void*), "14.19 projectiles layout changed");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptProjectileHit) == 88, "SupersonicScriptProjectileHit changed size");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptProjectileHit, projectile) == 0 && offsetof(SupersonicScriptProjectileHit, other) == 8 &&
                      offsetof(SupersonicScriptProjectileHit, owner) == 16 && offsetof(SupersonicScriptProjectileHit, point) == 24 &&
                      offsetof(SupersonicScriptProjectileHit, normal) == 36 && offsetof(SupersonicScriptProjectileHit, fraction) == 48 &&
                      offsetof(SupersonicScriptProjectileHit, approachSpeed) == 52 && offsetof(SupersonicScriptProjectileHit, part) == 56 &&
                      offsetof(SupersonicScriptProjectileHit, flags) == 60 && offsetof(SupersonicScriptProjectileHit, outcome) == 64 &&
                      offsetof(SupersonicScriptProjectileHit, surface) == 68 && offsetof(SupersonicScriptProjectileHit, hitbox) == 72 &&
                      offsetof(SupersonicScriptProjectileHit, group) == 76 && offsetof(SupersonicScriptProjectileHit, damage) == 80 &&
                      offsetof(SupersonicScriptProjectileHit, reserved) == 84, "14.19 projectile hit layout changed");
SUPERSONIC_ABI_ASSERT(SUPERSONIC_PROJECTILE_TRIGGER == 1u && SUPERSONIC_PROJECTILE_STARTS_OVERLAPPING == 2u && SUPERSONIC_PROJECTILE_STOPPED == 0u &&
                      SUPERSONIC_PROJECTILE_PIERCED == 1u && SUPERSONIC_PROJECTILE_BOUNCED == 2u, "14.19 numbers changed");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicScriptAim) == 7 * sizeof(void*),
    "SupersonicScriptAim changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAim, angles) == 1 * sizeof(void*), "14.19 aim layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAim, look) == 2 * sizeof(void*), "14.19 aim layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAim, kick) == 3 * sizeof(void*), "14.19 aim layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAim, fire) == 4 * sizeof(void*), "14.19 aim layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAim, direction) == 5 * sizeof(void*), "14.19 aim layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptAim, spread) == 6 * sizeof(void*), "14.19 aim layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, projectiles) == 56 + 20 * sizeof(void*), "14.19 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, aim) == 56 + 21 * sizeof(void*), "14.19 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptRagdoll, activate) == 1 * sizeof(void*), "14.19 ragdoll layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptRagdoll, deactivate) == 2 * sizeof(void*), "14.19 ragdoll layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptRagdoll, isRagdoll) == 3 * sizeof(void*), "14.19 ragdoll layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptRagdoll, isPartial) == 4 * sizeof(void*), "14.19 ragdoll layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicRagdollActivation, flags) == 0 && offsetof(SupersonicRagdollActivation, velocity) == 4 &&
                      offsetof(SupersonicRagdollActivation, impulse) == 16 && offsetof(SupersonicRagdollActivation, impulsePoint) == 28 &&
                      offsetof(SupersonicRagdollActivation, blendSeconds) == 40, "14.19 ragdoll activation layout changed");
SUPERSONIC_ABI_ASSERT(SUPERSONIC_RAGDOLL_HAS_VELOCITY == 1u && SUPERSONIC_RAGDOLL_HAS_IMPULSE_POINT == 2u, "14.19 numbers changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, ragdoll) == 56 + 22 * sizeof(void*), "14.19 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptDecals, place) == 1 * sizeof(void*), "14.19 decals layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptDecals, setMaxDistance) == 2 * sizeof(void*), "14.19 decals layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicDecal, flags) == 0 && offsetof(SupersonicDecal, point) == 4 && offsetof(SupersonicDecal, normal) == 16 &&
                      offsetof(SupersonicDecal, size) == 28 && offsetof(SupersonicDecal, roll) == 32 && offsetof(SupersonicDecal, lifetimeTicks) == 36 &&
                      offsetof(SupersonicDecal, fadeTicks) == 40 && offsetof(SupersonicDecal, color) == 44 && offsetof(SupersonicDecal, blend) == 60, "14.19 decal layout changed");
SUPERSONIC_ABI_ASSERT(SUPERSONIC_DECAL_HAS_LIFETIME == 1u && SUPERSONIC_DECAL_HAS_FADE == 2u && SUPERSONIC_DECAL_UNLIT == 4u, "14.19 numbers changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, decals) == 56 + 23 * sizeof(void*), "14.19 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptDebug, line) == 1 * sizeof(void*), "14.19 debug layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptDebug, circle) == 2 * sizeof(void*), "14.19 debug layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptDebug, box) == 3 * sizeof(void*), "14.19 debug layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptDebug, sphere) == 4 * sizeof(void*), "14.19 debug layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptDebug, capsule) == 5 * sizeof(void*), "14.19 debug layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptDebug, setDepthTested) == 6 * sizeof(void*), "14.19 debug layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptContext, debug) == 56 + 24 * sizeof(void*), "14.19 context layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptEffects, setOwner) == 3 * sizeof(void*), "14.19 effects layout changed");
SUPERSONIC_ABI_ASSERT(offsetof(SupersonicScriptWidgets, setNavigationOptions) == 12 * sizeof(void*), "14.19 widgets layout changed");
SUPERSONIC_ABI_ASSERT(sizeof(SupersonicNavigationOptions) == 12 && offsetof(SupersonicNavigationOptions, flags) == 0 && offsetof(SupersonicNavigationOptions, repeatDelay) == 4 &&
                      offsetof(SupersonicNavigationOptions, repeatInterval) == 8, "14.19 navigation options layout changed");
SUPERSONIC_ABI_ASSERT(SUPERSONIC_NAV_WRAP == 1u && SUPERSONIC_NAV_CAPTURE_GAME_INPUT == 2u && SUPERSONIC_NAV_LEFT_STICK == 4u && SUPERSONIC_NAV_TEXT_FIELDS == 8u &&
                      SUPERSONIC_NAV_DEFAULT_FLAGS == SUPERSONIC_NAV_CAPTURE_GAME_INPUT, "14.19 numbers changed");
/* The total is the end of the last pointer, rounded up to the struct's own alignment (8 where
 * a 64-bit integer is 8-aligned, which is every ABI this builds for but some 32-bit ones). */
SUPERSONIC_ABI_ASSERT(
    sizeof(SupersonicScriptContext) ==
        SUPERSONIC_ABI_ROUNDUP(56 + 25 * sizeof(void*), SUPERSONIC_ABI_ALIGNOF(SupersonicScriptContext)),
    "SupersonicScriptContext changed; bump SUPERSONIC_SCRIPT_API_VERSION, or the minor for an append");

#ifdef __cplusplus
}
#endif

#endif /* SUPERSONIC_SCRIPT_PLUGIN_API_H */
