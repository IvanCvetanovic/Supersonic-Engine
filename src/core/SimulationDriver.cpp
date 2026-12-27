#include "core/SimulationDriver.hpp"
#include "core/TickScope.hpp"

#include "core/AnimationFeedback.hpp"
#include "core/Application.hpp"
#include "core/AudioLedger.hpp"
#include "core/CameraFollow.hpp"
#include "core/CameraRig3DSystem.hpp"
#include "core/HitboxSystem.hpp"
#include "core/ContactTracker.hpp"
#include "core/EventQueue.hpp"
#include "core/Input.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/LayerStack.hpp"
#include "core/MovingPlatformSystem.hpp"
#include "core/PathFollowerSystem.hpp"
#include "core/Log.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/WeaponEffects.hpp"
#include "core/RagdollSystem.hpp"
#include "core/Profiler.hpp"
#include "core/RecordingSession.hpp"
#include "core/RuntimeState.hpp"
#include "core/SceneManager.hpp"
#include "core/RootMotion.hpp"
#include "core/SimAnimator.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptDebugBlock.hpp"
#include "core/ScriptEngine.hpp"
#include "core/SimulationClock.hpp"
#include "core/SpriteAnimationSystem.hpp"
#include "core/SpriteEvents.hpp"
#include "core/TweenSystem.hpp"
#include "core/TickPacer.hpp"
#include "core/TimeControl.hpp"
#include "core/TransformSystem.hpp"
#include "core/UIInput.hpp"
#include "core/ViewportInfo.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>

namespace Supersonic {

// SimulationDriver::Simulate is the block of SupersonicApp::Run that ran between the editor's two gates (`ShouldSimulate() ||
// stepping`, and not rewinding), MOVED here with its comments (HU17, C3). The statements are the app's, in the app's order, with the
// app's profile scopes. What changed is only what the move forces: the app's members it read are the ones the driver borrows
// (`m_registry` is `m_p.registry`, `m_pacer` is `m_p.pacer`, `m_layers`, `m_contactTracker`, `m_sceneManager` and
// `m_recordingSession` are `m_p.layers`, `m_p.contactTracker`, `m_p.sceneManager` and `m_p.recording`), the frame's three locals
// are the fields of `in`, `m_options.maxFrames > 0` is `in.nobodyWatching`, and `framePaused`, a local of Run's, is the driver's
// `m_framePaused`. One statement is added, the dial's reference (`TimeControl::Get`), which Run keeps for the code outside the
// block. The one line that stayed behind is `m_perfTicks = m_pacer.Ticks();`, which Run reads straight after the call: the pacer
// counts ticks only in EndTick and zeroes them only in BeginFrame, so the stall guard between the two places does not touch it.
void SimulationDriver::Simulate(const FrameInput& in) {
    // X4, step 5: for the length of this body a tick may be running on this thread (core/TickScope.hpp), so that SceneManager::Progress, whose answer moves with the speed of a worker, is
    // refused from a layer or a script and read only by whatever draws the loading screen. Not one of the tick's twenty steps and not in the loop: it names nothing the table does.
    const TickScope tickScope;

    // The game's pacing dial (core/TimeControl.hpp), in the registry's context. The editor's own Pause is the editor's; this one is
    // the game's, and a game's own pause menu works through it. Run holds the same reference for the code outside the block.
    TimeControl& timeControl = TimeControl::Get(m_p.registry);

    // THE GAME TICK IS THE OUTER LOOP and physics substeps inside it.
    //
    // The two used to be one loop at one rate, so "how often does the
    // world think" and "how often does the solver integrate" were the
    // same question. They are not: HUSK simulates at 20 Hz, and under
    // the old arrangement it would have paid for 60 and had no way to
    // ask for anything else.
    //
    // The substep count keeps the solver at its own rate whatever the
    // game chooses - a 20 Hz tick runs three 1/60 physics steps, a
    // 60 Hz tick runs one - so changing the game rate does not change
    // how physics behaves, which would be a very quiet way to make
    // every collision in a project feel different.
    //
    // THE SOLVER'S RATE IS THE SCENE'S (PhysicsSettings::solver.stepHz, 60 unless a scene says otherwise, held to 15..480), applied HERE and so
    // by every caller of the tick: the windowed app and the headless host. It is read from the registry's context (a world with none is the
    // defaults) and shared out by SolverSettings::Substeps, which reads it sanitised and rounds: a rate that does not divide the tick is not
    // honoured, 90 Hz under a 60 Hz tick is two steps and really 120 Hz, and one under the tick's own is the tick's.
    //
    // The LENGTH of the tick is read once a frame, here (the pacer is handed it and counts its ticks in it); the RATE is read every tick, below,
    // right before the solver, because it is what a layer or a script may write from inside a tick (a game that assigns a whole fresh
    // PhysicsSettings does), and a plan read once a frame would apply it at the next FRAME: tick k+1 would be stepped at the old rate when it
    // fell in the same frame as k and at the new one when it opened the next, so the physics of a tick would depend on how many ticks the
    // frame happened to hold, and a replay (which records ticks, not frames) at another cadence would diverge.
    auto& clock = m_p.registry.ctx().contains<SimulationClock>()
                      ? m_p.registry.ctx().get<SimulationClock>()
                      : m_p.registry.ctx().emplace<SimulationClock>();
    const float gameTick = clock.fixedDelta > 0.0f ? clock.fixedDelta : kDefaultGameTick;

    // The frame's real time becomes ticks owed, through the dial: scaled, with a hit-stop taken out
    // of it, and nothing while paused (core/TickPacer.hpp). At its defaults that is `deltaTime`, to the
    // bit. The time the clamp above threw away is reported in the simulation's seconds, which at the
    // defaults is the number it was.
    //
    // `stepping` is the editor's Step: exactly one tick, whatever the display rate, and not out of the
    // time the frame owed. It used to feed the frame's delta, so at 144 Hz most presses ran none.
    m_p.pacer.BeginFrame(timeControl, in.deltaTime, gameTick, in.clampedAway, in.stepping);
    clock.droppedSeconds += m_p.pacer.ClampDropped();
    m_framePaused = m_p.pacer.FramePaused();

    // What the whole frame touched, for the editor's contact count.
    // Separate from the per-tick list below, because the two want
    // opposite things and used to be one vector serving both badly.
    m_frameContacts.clear();

    while (m_p.pacer.NextTick()) {
        // THIS TICK'S CONTACTS, cleared per tick rather than per frame.
        //
        // The clear used to sit outside this loop while the tracker
        // below ran inside it, so the second tick of a frame was handed
        // the first tick's contacts as well as its own - and Enter,
        // Stay and Exit became a function of how many ticks the frame
        // happened to run. A pair that touched on one tick and came
        // apart on the next never reported Exit at all if both ticks
        // fell in one frame, and did report it if they did not.
        //
        // That is the same class of bug as scripts running on the frame
        // delta, in the same place, and it was carried over deliberately
        // when scripts moved inside the tick - the note that used to be
        // here said "frame-cumulative rather than per tick, which is
        // what it already was". It was harmless while the tracker was
        // read once a frame by the editor. It stopped being harmless
        // when a script started reading it inside a tick.
        m_contacts.clear();

        // Inside the loop, before anything moves. See the note on
        // BeginTick for why once per frame would look like it worked.
        InterpolationSystem::BeginTick(m_p.registry);

        // Hand this tick the input edges nothing has consumed yet. A
        // frame that runs no tick would otherwise lose the press, and a
        // frame that runs three would report it to all three.
        Input::BeginTickInput();

        // And the same for clicks, which are computed once per frame by
        // the UI pass and read inside the tick by any script that has a
        // button. Separate call because a click belongs to an entity
        // and Input knows nothing about the registry.
        UIInput::BeginTickClicks(m_p.registry);

        // Write this tick's input down, or feed it back in. AFTER the
        // two latches above, which decide what this tick owns, and
        // before anything reads them.
        //
        // A replay that has run out of recorded ticks stops the loop
        // here rather than carrying on: a run fed nothing would keep
        // simulating, keep hashing, and eventually be described as a
        // reproduction of something it stopped following.
        //
        // The index is the RUN's tick (S19): a scene load starts `clock.tick` over, and a recording that crossed one indexed its input, took its
        // checkpoints and ended its replay by a number that had started again.
        if (!m_p.recording.Step(m_p.registry, clock.runTick)) break;

        // THE DIAL'S TICK BEGINS here, and not earlier: after RecordingSession::Step has accepted the tick, so a
        // replay that has run out of recorded ticks leaves nothing behind it. It marks the tick as
        // running (TimeControl::inTick: a hold is accepted only now, a pause is refused now) and
        // returns what the tick runs, which a world hold changes: the plan is the dial as the tick
        // began, so a hold a layer asks for during tick k takes effect on tick k+1.
        const TimeControl::TickPlan tickPlan = m_p.pacer.BeginTick();

        // THE EVENT QUEUE'S TICK BEGINS here (core/EventQueue.hpp), and not earlier: AFTER
        // RecordingSession::Step, whose checkpoint hash must see what the LAST tick emitted still
        // pending (that is state: this tick is about to read it), and BEFORE anything that can
        // emit. It moves that pending list to the one this tick's layers and scripts read,
        // sorted by a total key, and makes Emit legal. Paired with EndTick below. The `break`
        // above (a replay out of ticks) never reaches either, and nothing between the two can
        // leave the tick early.
        //
        // A HELD tick delivers nothing and keeps what is pending: the scripts are skipped under a hold,
        // so delivering here would show the events to the layers alone and EndTick would clear them
        // before any script could read them (a script that emitted and asked for a hold in the same
        // tick was never heard). The first tick after the hold delivers them all.
        EventQueue::BeginTick(m_p.registry, tickPlan.held);

        if (tickPlan.runPhysics) {
            // THE MOVING PLATFORMS' TICK (S35), once, before the solver's steps and inside this step's own block, which is the place and not a step of its own: a
            // held tick (the world hold) runs no solver and moves no platform either, and the tick's names, ARCHITECTURE.md 8f's table, stay twenty. MoveKinematic's
            // dt is the game tick (a rider takes the platform's velocity in each of the N steps below, so it is displacement over the TICK that carries it by exactly
            // the move), and the layers and scripts that run after the solver see the platforms already moved, which is the order S2's carry needs.
            MovingPlatformSystem::Update(m_p.registry, gameTick);
            // AND THE PATH FOLLOWERS (HU8), in the same place for the same reasons: a held tick moves none, and whatever stands on a kinematic one is carried by the move.
            PathFollowerSystem::Update(m_p.registry, gameTick);
            // THE ANCHORS OF PARTIAL RAGDOLLS (HP8), likewise before the solver's steps: the bodies a simulated limb hangs from go where the animation has them.
            RagdollSystem::Drive(m_p.registry, gameTick);

            // THIS TICK'S SOLVER PLAN, from the settings as the tick finds them (see the note above on why not once a frame). Inside the
            // physics step's own block: a held tick runs no solver and needs none. The settings are looked up afresh every tick and no pointer
            // to them is kept across one: a layer or a script may have assigned a whole new PhysicsSettings since the last.
            const auto* physicsSettings = m_p.registry.ctx().find<PhysicsSettings>();
            const SolverSettings::Substep solverPlan = (physicsSettings != nullptr ? physicsSettings->solver : SolverSettings{}).Substeps(gameTick);
            const int physicsSubsteps = solverPlan.count;
            const float physicsStep = solverPlan.step;
            // The approaching pairs of every substep, the last included (the contacts' last substep waits for the fold below; nothing needs that of these), cleared
            // here and not at the top of the tick: every tick passes through one branch of this block, and a statement of its own up there would be a step of its own.
            m_approaching.clear();
            for (int sub = 0; sub < physicsSubsteps; ++sub) {
                SUPERSONIC_PROFILE(Physics);
                PhysicsSystem::Update(m_p.registry, physicsStep, &m_stepContacts, &m_stepApproaching);
                if (sub + 1 < physicsSubsteps) {
                    m_contacts.insert(m_contacts.end(),
                                      m_stepContacts.begin(), m_stepContacts.end());
                }
                m_approaching.insert(m_approaching.end(), m_stepApproaching.begin(), m_stepApproaching.end());
            }

            // THE PROJECTILES' TICK (HP1), once, after the solver's steps and inside this step's own block: each is swept from where it is to where it will be, so it meets the targets where
            // this tick's solver left them, and the layers and scripts that run next read the hits. It does nothing at all in a registry with no ProjectileComponent.
            // The weapon kit's flashes before and impacts after (HP9, core/WeaponEffects.hpp): presentation only, in no hash.
            WeaponEffects::BeforeProjectiles(m_p.registry, gameTick);
            ProjectileSystem::Update(m_p.registry, gameTick);
            WeaponEffects::AfterProjectiles(m_p.registry, clock.tick);
            // THE RAGDOLLS' TICK (HP8), once, after the solver and the projectiles: a heap that has held still is put to sleep, one that has slept long enough is frozen, and the
            // bodies of a character that is gone go. It does nothing at all in a registry with no ragdoll.
            RagdollSystem::Tick(m_p.registry, gameTick);
        } else {
            // HELD: the solver does not run, and it is the solver that clears this list, so the
            // last step's contacts would be appended to this tick's below as if they had just
            // happened. A held tick touched nothing, and nothing was about to.
            m_stepContacts.clear();
            m_stepApproaching.clear();
            m_approaching.clear();
            ProjectileSystem::ClearHits(m_p.registry);
        }

        // The simulation's own clock, advanced once per TICK and never
        // from the frame delta. Everything that needs to know what time
        // it is in the world reads this; anything reading a wall clock
        // instead cannot be replayed.
        ++clock.tick;
        // The run's own count, which a scene load does not start over (SimulationClock::runTick): what the recording session is indexed by.
        ++clock.runTick;
        // A held tick is counted by the clock, so a replay's tick numbers and a recording's index stay
        // what they are, and counted again as held: the world's own time, which a script's elapsed is
        // read from, does not advance for it (SimulationClock::WorldSeconds).
        if (tickPlan.held) ++clock.heldTicks;

        // Sprite flipbooks, on the tick and not on the frame.
        //
        // Per frame this would animate at whatever rate the display
        // was keeping up at, which is the defect SimulationClock was
        // built to end, and it would sit outside the replay entirely.
        // Before the layers, so a game that reads a sprite's frame in
        // its own FixedUpdate reads this tick's rather than the last
        // one's - the same ordering argument that puts the layers after
        // physics.
        //
        // The tweens (S18) step in the same block, after the flipbooks: they run exactly when the flipbooks do (never
        // under a world hold) and before the layers and scripts, so a tween started on tick k writes its value on
        // k + 1 and the layer of k + 1 reads that tick's value, the flipbooks' own rule.
        //
        // The sprite events (S18) are collected FIRST, from the flipbooks' state as the last tick left it (the state
        // the hash holds), because what Update will do to it is what they describe; Update itself is not touched. A held
        // tick advances nothing, so it has no events: the list is emptied, not left to read as the last tick's.
        //
        // The glue from those events to a sound or an effect (S27, core/AnimationFeedback.hpp) is the block's last statement: an event named
        // `fx:<prefab>` queues a spawn that the `commands` step of THIS tick applies, and one named `cue:<path>` queues a request for the audio
        // system. It reads the list this very tick filled, so a held tick (which runs none of the block) dispatches nothing.
        if (tickPlan.runSprites) {
            SpriteEvents::Collect(m_p.registry, gameTick);
            SUPERSONIC_PROFILE(Sprites);
            SpriteAnimationSystem::Update(m_p.registry, gameTick);
            TweenSystem::Update(m_p.registry, gameTick);
            // HP5: the animators marked `simulated`, on the tick.
            SimAnimationSystem::Tick(m_p.registry, gameTick);
            // HP6: the bodies of the simulated animators that move by their clips' root motion, over the stretch the clocks just moved
            // (core/RootMotion.hpp). After the physics step, so a platform has moved before the character on it is moved.
            RootMotionSystem::Tick(m_p.registry, gameTick);
            AnimationFeedback::DispatchSprite(m_p.registry, clock.tick);
        } else {
            SpriteEvents::Clear(m_p.registry);
            SimAnimationSystem::Hold(m_p.registry);
            RootMotionSystem::Hold(m_p.registry);
        }

        m_contacts.insert(m_contacts.end(), m_stepContacts.begin(), m_stepContacts.end());

        // The tick is complete, so fold the whole of it into the
        // frame's running total - which is what the editor shows, and
        // which would blink whenever a frame ran more than one tick if
        // it reported only the last. Appended wholesale here rather
        // than mirrored at each of the inserts above, so there is one
        // place that decides what a tick's contacts are.
        m_frameContacts.insert(m_frameContacts.end(),
                               m_contacts.begin(), m_contacts.end());

        // The debug view's own copy of THIS tick's contacts, which is the last tick's for every frame until the next
        // one (a frame with no tick has an empty frame list). EVERY tick, whatever the view's switch says: gated on it,
        // a list fed while it was on was drawn stale after the switch went off and on again, and a switch turned on
        // while paused drew an old list for the whole pause instead of the frozen last tick. The cost is one copy of
        // a vector per tick (test_debugdraw reads this statement's place in the source).
        m_debugContacts.OnTick(m_contacts);

        // SCRIPTS RUN ON THE TICK, which is the whole point of the
        // exercise. They used to run once per frame on the frame delta,
        // so a script's motion was a function of how fast the display
        // was keeping up - the exact bug SimulationClock was built to
        // end, surviving in the one place a game actually writes its
        // logic.
        //
        // Before the tracker, so "what did I touch" is answered about
        // the contacts this frame has produced so far rather than the
        // previous frame's. Frame-cumulative rather than per tick,
        // which is what it already was.
        // The scene's choice, read each tick so a scene loaded with it on
        // (or switched off) takes effect at once. Off is the order the
        // set iterates in, which is what every recording was made against.
        //
        // Neither runs while the world is held. The tracker turns a tick's contacts into Enter, Stay
        // and Exit, and fed an empty list for a held tick it would report Exit for every pair that is
        // touching - which is not what happened: nothing moved. A script does not run, because what
        // it would do is part of the world, and it is the engine's own part of the world that holds.
        //
        // The layers DO run under a hold, and read the tracker through the registry, so a held tick
        // tells it so (HoldTick): the pairs are still touching, nothing starts or stops, and the
        // last real tick's Enter and Exit are not delivered again to every held tick that follows.
        if (tickPlan.updateContacts) {
            const auto* physics = m_p.registry.ctx().find<PhysicsSettings>();
            m_p.contactTracker.SetSortedExits(physics != nullptr && physics->sortedContactExits);
            // Exits by the order their pairs were seen in, the solver's, which canonicalOrder makes the stable ids' (card HS18).
            m_p.contactTracker.SetCanonicalExits(physics != nullptr && physics->canonicalOrder);
            // The approach memory is a time, not a count of ticks (ContactTracker::kApproachMemorySeconds): a scene on a 480 Hz tick needs 240 of them.
            m_p.contactTracker.SetTickSeconds(gameTick);
            m_p.contactTracker.Update(m_contacts, m_approaching);
        } else {
            m_p.contactTracker.HoldTick();
        }

        // A game's simulation, on the game's tick. AFTER physics, so a
        // tick reads the positions this step just produced rather than
        // the previous one's - and, since S1, AFTER the contact tracker
        // as well: what a layer reads of "what touched me" is THIS tick's
        // Enter, Stay and Exit, as a script's always was. The tracker (and
        // the contact fold it is fed from, and the debug view's copy of the
        // list) used to stand below the layers, so a layer read the tick
        // before's and a script, later in the same tick, read this one's:
        // two readers of one fact, a tick apart. The tracker is fed by the
        // physics step alone, so the move changes WHEN a layer sees an event
        // and nothing the engine computes: a layer that reads the tracker
        // reacts a tick sooner, and whatever that reaction writes (a game's
        // own state, hashed through a contributor) moves with it. No scene,
        // script or recording of the engine's own reads the tracker from a
        // layer, so none of their hashes moves.
        {
            SUPERSONIC_PROFILE(GameLayers);
            // A toggle or slider that changed value tells this tick (and, a tick later, every layer and script) with UI_VALUE_CHANGED: from the tick, from the edge the tick was
            // handed (BeginTickClicks, or the recording's own in a replay), so the event is the same in both.
            UIInput::EmitValueChangedEvents(m_p.registry);
            m_p.layers.FixedUpdate(m_p.registry, gameTick);
        }

        if (tickPlan.runScripts) { SUPERSONIC_PROFILE(Scripts); ScriptEngine::Update(m_p.registry, gameTick); }

        // Immediately after, and inside the same tick. Spawning or
        // destroying during the script pass invalidates the iteration
        // the pass is in the middle of, and a spawn queued by one tick
        // must exist before the next one runs rather than appearing at
        // the end of the frame.
        {
            ScriptEngine::ApplyPendingCommands(m_p.registry);
            // THE AUDIO LEDGER's clock (S11, core/AudioLedger.hpp): one tick of the simulation's own answer to "is that sound
            // still going", the same length of tick the scripts were just given, after everything that can command audio from
            // a tick (layers, scripts) and before anything reads it (the next tick). It does nothing for a registry with no
            // ledger, so a game that never plays through it pays one lookup. A HELD tick passes no world time - the layers
            // tick under a hold and the scripts do not - and so does not advance it, as it does not advance the world's seconds.
            if (tickPlan.runScripts) AudioLedger::Tick(m_p.registry, gameTick);
            // THE 2D CAMERA RIG (S16, core/CameraFollow.hpp): each camera with a CameraFollowComponent takes this tick's step toward its target, after every
            // script and every spawn or destroy they asked for (so a target a script just moved or destroyed is read as it now is) and before the events end and
            // the interpolation captures (so the drawn camera is smooth at any frame rate). The same gate as the ledger: a held tick passes no world time. It
            // does nothing for a registry with no rig, and reads the recording's own ViewportInfo, never CameraComponent::aspect. Not a step of its own: a
            // statement of this one's block, which ARCHITECTURE.md 8f says in the `commands` row.
            if (tickPlan.runScripts) CameraFollowSystem::Update(m_p.registry, gameTick);
            // THE 3D CAMERA RIGS (HU18, core/CameraRig3DSystem.hpp), after the 2D one and under the same gate: a camera a rig drives takes this tick's step, from the
            // world as the scripts left it, and the interpolation below captures it. A registry with no rig is not touched.
            if (tickPlan.runScripts) CameraRig3DSystem::Update(m_p.registry, gameTick);
            // HIT ZONES' HISTORY (HP7, core/HitboxSystem.hpp): where every zone is at the end of this tick's moves, for a rewind to read. After the
            // commands above, so a character a script spawned or destroyed is in or out of it. Every tick, a held one too; a registry that never had
            // a set pays one lookup. Also a statement of this block and not a step.
            HitboxSystem::Record(m_p.registry, clock.tick);
        }

        // The tick's events end HERE, after the last thing that can emit: the commands just
        // applied emit ENTITY_DESTROYED for a script's queued destroy. What was delivered this
        // tick is cleared and Emit is refused until the next BeginTick, so a layer's OnUpdate
        // (once per frame, after this loop) can neither read an event nor emit one.
        EventQueue::EndTick(m_p.registry);

        // What this tick produced is what the next frames interpolate
        // towards. After the scripts, so it captures the tick's whole
        // result rather than physics' half of it.
        InterpolationSystem::EndTick(m_p.registry);

        // The recorded input stops standing in for the devices here,
        // and not one line later: everything after this point in the
        // frame runs per frame, and the editor camera reading a
        // replayed mouse delta would take the view away from whoever is
        // watching the replay.
        Input::EndReplayedTick();

        m_p.pacer.EndTick();

        // A TICK ASKED FOR A DIFFERENT SCENE, so stop ticking this one.
        //
        // The load itself still happens at frame scope, below BuildUI,
        // because clearing and refilling the registry while a panel is
        // iterating views over it is the crash that placement is there
        // to avoid. What was wrong was carrying on: the load was
        // requested by a tick and the frame kept running the remaining
        // ticks against the scene being left, so how much extra
        // simulation a level transition ran depended on how far behind
        // the machine happened to be.
        //
        // On a fast machine, none. On one running late, up to four more
        // ticks of a level the game has already decided to leave -
        // which is enough for the player to be killed by something in a
        // scene they were no longer in.
        if (m_p.sceneManager.HasPending()) break;
    }

    // What the loop could not run is written off and COUNTED, and alpha is the remainder
    // it could not consume: both are TickPacer's (core/TickPacer.hpp), which is where the
    // reasons for them are written down.
    m_p.pacer.EndFrame();
    clock.droppedSeconds += m_p.pacer.Dropped();
    clock.alpha = m_p.pacer.Alpha();

    // A REPLAY THAT NOTHING WILL RESUME. A pause (or a scale of 0) asked for by per-frame code stops every
    // tick, and a hidden replay has no live device to start them again: the loop would sit here until the
    // frame budget ran out and the verdict would read "reproduced X of N" with exit status 0. So a
    // replay that has been stopped for kReplayStallFrames frames in a row, with recorded ticks left and
    // nobody watching (--frames), is reported, ended and failed. A hit-stop and a counted hold expire
    // by themselves and never count; a replay without --frames is a person's to resume.
    if (m_p.recording.Replaying() && !m_p.recording.Stalled() &&
        TickPacer::ReplayIsStalled(m_p.pacer.StalledFrames(), in.nobodyWatching, clock.runTick,
                                   m_p.recording.ReplayTickCount())) {
        m_p.recording.NoteStalled(clock.runTick);
        SUPERSONIC_LOG_ERROR("Replay")
            << "stalled at tick " << clock.runTick << " of " << m_p.recording.ReplayTickCount()
            << ": the game has been paused (or its time scale is 0) for " << m_p.pacer.StalledFrames()
            << " frames by code that runs per frame, and nothing resumed it, so the rest of the recording "
               "was never run. Ending the run." << std::endl;
        Application::RequestQuit();
    }
}

// THE FRAME'S OTHER PHASES (HU17, C4), lifted out of SupersonicApp::Run at the statements where they stood, with their comments. What changed
// is only what a lift forces: the app's members they read are the ones the driver borrows (`m_registry` is `m_p.registry`, `m_layers` is
// `m_p.layers`, `m_pacer` is `m_p.pacer`, `m_contactTracker` is `m_p.contactTracker`, `m_sceneManager` is `m_p.sceneManager`), the two
// values Run decided are arguments (`discard`, `shouldSimulateNow`), the paused flag is the driver's own member, and the editor layer's call
// after a load is the hook the app gave the driver (its lambda reads the editor layer when it is called, not when the driver was built).

void SimulationDriver::PreSimulate(bool discard) {
    // Nothing is going to consume this frame's input edges, so drop them.
    //
    // The latch that hands a press to exactly one tick is only correct
    // while a tick is coming to collect it. In the editor, while paused, and
    // while the time-travel debugger is scrubbing, none is - and the
    // presses queued up instead of expiring, so the first tick after Play
    // was handed every key touched since the last one. A character jumping
    // and firing on frame one from input given a minute earlier, in the
    // editor, before the game started.
    //
    // Deliberately outside the rewind check as well as the play check,
    // because a scrub runs no ticks either.
    //
    // And while the GAME is paused (TimeControl): nothing is going to consume them either, and a key
    // pressed in a pause menu must not reach the world on the first tick after it closes. A hit-stop and a
    // scale of 0 are NOT in this list: a press made during a freeze is buffered for the first tick after
    // it (TimeControl::DiscardsQueuedInput).
    if (discard) {
        Input::DiscardPendingTickInput();
    }

    // Tell every layer whose scene was replaced since it last looked (EngineLayer::OnSceneChanged).
    // ONE call covers a game's loadScene, a New scene, an editor undo and redo and Stop after Play,
    // because every successful load bumps the registry's SceneGeneration and LayerStack compares it
    // with what each layer was last told: no call site that replaces a scene has to remember to
    // announce it. Here, between the frame's last replacement (the editor's panels and the frame-scope
    // scene load both run after the tick loop) and the first tick that could read a stale handle.
    m_p.layers.SyncScene(m_p.registry);

    // A restored checkpoint's contributors, after the layers have been told of the new scene (a layer that rebuilds its own state there is overwritten by what was saved).
    if (m_restored != nullptr) {
        RuntimeState::ApplyContributors(m_p.registry, *m_restored);
        m_restored.reset();
    }

    // Whether the game's dial was paused when this frame's ticks were paced (the driver's, set by Simulate): read again
    // after the layers, which may have resumed it, by the discard of clicks below. Cleared HERE, where it used to be
    // declared, so a frame whose simulate block does not run reads not paused.
    ClearFramePaused();
}

void SimulationDriver::Interpolate() {
    // And the frame is drawn between the last two ticks. After the loop
    // and after alpha, so it uses the remainder this frame arrived at: the pacer's
    // own, which is the float the block stored in the clock's alpha.
    InterpolationSystem::Apply(m_p.registry, m_p.pacer.Alpha());
}

void SimulationDriver::UpdateLayers(float deltaTime) {
    // The per-frame half, after the engine's own systems and before the
    // world transforms are resolved below - so a layer that moves
    // something has it rendered this frame rather than next.
    { SUPERSONIC_PROFILE(GameLayers); m_p.layers.Update(m_p.registry, deltaTime); }
}

void SimulationDriver::ResolveWorldTransforms() {
    // The frame resolves the parent/child graph twice: before the editor runs, so the gizmo and viewport picking operate on current world
    // matrices rather than last frame's, and again after the UI, because the editor may have moved, reparented or created entities and
    // rendering reads world matrices, so they must reflect what the user just did rather than lagging a frame behind it.
    { SUPERSONIC_PROFILE(Transform); TransformSystem::UpdateWorldTransforms(m_p.registry); }
}

namespace {

// The additive loads and unloads that were asked for (card X4), one at a time, after the primary scene's own load has been applied. The world that was running goes on: none of them
// clears the contact tracker, resets the pacer or tells the editor (a replacement does each; see SceneMembership.hpp for what an additive scene leaves alone), and each is a line of a
// recording, written or compared the way a load is, at the run tick it was applied at.
void applyPendingSceneOperations(SceneManager& sceneManager, entt::registry& registry, RecordingSession& recording) {
    SceneOperationResult operation;
    // A bound, as the tick loop has: an operation cannot queue another, but a loop that cannot end is not one to leave for the next change to find.
    for (int applied = 0; applied < 4096 && sceneManager.ApplyPendingOperation(registry, operation); ++applied) {
        if (operation.result.ok) {
            SUPERSONIC_LOG_INFO("SupersonicApp") << operation.result.message;
            recording.NoteSceneOperation(registry);
        } else {
            // Refused: a scene id that is taken or not loaded, a file that does not load. The world is as it was.
            SUPERSONIC_LOG_ERROR("SupersonicApp") << operation.result.message;
        }
    }
}

} // namespace

SimulationDriver::SimulationDriver(const Parts& parts, SceneLoadedHook onSceneLoaded) : m_p(parts), m_onSceneLoaded(std::move(onSceneLoaded)) {
    // What a Runtime save takes from this driver: the tracker's memory and the pacer's remainder, which no registry holds.
    RuntimeState::DriverHooks hooks;
    hooks.capture = [this] { return RuntimeState::DriverState{m_p.pacer.Accumulator(), m_p.contactTracker.Save()}; };
    hooks.restoring = [this] { return m_restored != nullptr; };
    m_p.registry.ctx().insert_or_assign<RuntimeState::DriverHooks>(std::move(hooks));
}

void SimulationDriver::ApplyPendingSceneLoad() {
    if (!m_p.sceneManager.HasPending()) return;

    SerializationResult result{};
    if (!m_p.sceneManager.ApplyPending(m_p.registry, result)) {
        applyPendingSceneOperations(m_p.sceneManager, m_p.registry, m_p.recording);
        return;
    }

    if (result.ok) {
        SUPERSONIC_LOG_INFO("SupersonicApp") << result.message;

        // What was touching in the level just left is not touching in this
        // one. Play clears the tracker (below) and a load did not, so the first
        // tick of a new level began by reporting Exit for every pair of the old
        // one - to handles the clear had retired, which is why no script ever
        // saw them. Said here so the next reader of the tracker does not have
        // to work out that the stale events were invisible by luck.
        m_p.contactTracker.Clear();
        // And the contacts the debug view holds: they name entities of the level just left.
        ClearDebugContacts();
        // And the focus navigation holds: a handle in the registry's context survives the clear, and may now name another element (S14, stage 4).
        UIInput::ResetNavigation(m_p.registry);
        // A recording writes the load down at the run tick it was applied at, and a replay checks that it is the load the file lists (S19).
        m_p.recording.NoteSceneLoaded(m_p.registry);
    } else {
        // A failed load leaves the previous scene open - Deserialize parses
        // before it touches the registry - so this is a report, not a crash.
        SUPERSONIC_LOG_ERROR("SupersonicApp") << result.message;
    }

    // The editor's reaction to a load it may not have asked for: its selection
    // and its undo stack both describe a scene that is no longer open. The hook is the app's, and it reads the editor layer when it is
    // CALLED: the layer is made later in the constructor than the driver is built.
    if (m_onSceneLoaded) {
        m_onSceneLoaded(result);
    }

    // The new scene starts from a whole tick, not from part of one.
    //
    // Whatever the accumulator was holding was time owed to the level being
    // left, and the tick loop breaks out the moment a load is queued precisely
    // so that time is not spent there. Carrying it across would spend it in the
    // new scene instead - a level that begins a fraction of a tick in, by an
    // amount that depends on when during the frame the previous level asked to
    // leave.
    //
    // Deliberately NOT counted as dropped time. droppedSeconds means "this
    // machine could not keep up", which a game can read and act on; a scene
    // change is not that, and folding it in would make every level transition
    // look like a performance problem.
    m_p.pacer.Reset();

    // A restored checkpoint (core/RuntimeState.hpp): what the driver holds, after the two resets above, which is what a plain load leaves behind, and then the picture the saved
    // run was drawing (the frame's resolve below is what reads it).
    if (std::shared_ptr<const RuntimeState::Block> restored = m_p.sceneManager.TakeRestoredRuntime()) {
        const RuntimeState::DriverState& driver = RuntimeState::Driver(*restored);
        m_p.contactTracker.Restore(driver.contacts);
        m_p.pacer.RestoreAccumulator(driver.accumulator);
        InterpolationSystem::Apply(m_p.registry, RuntimeState::Alpha(*restored));
        m_restored = std::move(restored);
    }

    // What was asked beside the load, in the same frame: it runs in the world the load made.
    applyPendingSceneOperations(m_p.sceneManager, m_p.registry, m_p.recording);
}

void SimulationDriver::CloseFrameInput(bool shouldSimulateNow) {
    // Clicks nothing is going to consume, dropped DOWN HERE rather than
    // beside the keyboard's equivalent at the top of the frame.
    //
    // The two look like the same thing and are not, because the two kinds
    // of input are computed at opposite ends of the frame. Devices are
    // polled before the tick loop, so a discard placed there sees this
    // frame's key edges. Clicks are computed by the UI pass inside BuildUI,
    // which runs AFTER the tick loop - so the same discard placed there saw
    // only the PREVIOUS frame's, and the last click made before Play was
    // pressed survived into the first tick of the run. Which is the bug the
    // latch was added to fix, arriving by a different route.
    //
    // Same every-frame assignment as the tracker above, and for the reason
    // written there: a clear that is ever missed leaves a click queued with
    // nothing on screen to explain why the game did something on its first
    // tick.
    //
    // Also while the game is paused: a click made in a pause menu must not reach the world on the first
    // tick after it closes, and the menu's own OnUpdate may have resumed the game earlier in this very
    // frame, which is why the state the frame BEGAN with counts as well as the one it ended with.
    if (!shouldSimulateNow || m_framePaused || TimeControl::Get(m_p.registry).DiscardsQueuedInput()) {
        UIInput::DiscardPendingClicks(m_p.registry);
    }

    // Re-published because a scene load clears the registry, and a stale
    // context entry is worse than a missing one.
    m_p.registry.ctx().insert_or_assign<ContactTracker*>(&m_p.contactTracker);
}

// THE TWO POINTERS THE LAYERS READ (HU17, C5), MOVED out of the SupersonicApp constructor, where they were two statements with only comments between
// them, with those comments. The app calls this at the place the first stood, so neither is published at a moment it was not; the frame's close
// republishes the tracker ALONE (CloseFrameInput), as it always did, because a load clears the registry and a stale context entry is worse than a
// missing one, and it has never published the scene manager. A host with no window calls this once and nothing else.
void SimulationDriver::PublishContext() {
    // Published through the registry context, the way AudioSystem publishes its
    // engine, so ScriptEngine can reach it without a wider signature and a game
    // linking the library can reach it at all.
    m_p.registry.ctx().insert_or_assign<ContactTracker*>(&m_p.contactTracker);

    // The same way, and for the same reason. A game switching level has to be
    // able to say so from wherever its code lives - an EngineLayer, or a script
    // through the plugin ABI - and neither of those has ever been able to see
    // the editor. Published as a pointer rather than a value because clearing
    // the registry is exactly what a scene load does, and the object doing it
    // should not live inside the thing being cleared.
    m_p.registry.ctx().insert_or_assign<SceneManager*>(&m_p.sceneManager);
}

// THE HEADLESS COMPOSITE (HU17, C4): the frame minus presentation, written once, for a caller with no window. See the header for what it
// leaves out and why. The order is Run's, phase for phase (a source-text case in tests/test_simdriver.cpp holds the two together).
void SimulationDriver::RunFrame(float deltaTime) {
    // A delta the pacer cannot be fed is a frame of nothing (see the header): a NaN is added to the accumulator and never leaves it, a negative number
    // is a debt of ticks, an infinity is dropped as infinite seconds. Run never has one (ComputeFrameDelta clamps a free-running delta and a fixed
    // step is bounded by the launch options); a host calling this does not have those guards. Not the 0.10 s clamp, which a long fixed step would not survive.
    if (!std::isfinite(deltaTime) || deltaTime < 0.0f) {
        if (!m_badDeltaLogged) {
            m_badDeltaLogged = true;
            SUPERSONIC_LOG_ERROR("SimulationDriver") << "RunFrame was handed a delta of " << deltaTime
                                                     << " s, which is not a finite number of seconds at or above zero: that frame is fed 0 s (this is said once).";
        }
        deltaTime = 0.0f;
    }

    // The devices, where Run polls them: nothing held and the pointer where a snapshot of nothing puts it. Under Input::IgnoreLiveDevices (a host
    // with no window sets it, as a --hidden window does) this is the away snapshot, the pointer at (-1, -1).
    Input::Update(RawInputState{});

    PreSimulate(TimeControl::Get(m_p.registry).DiscardsQueuedInput());

    Simulate({deltaTime, 0.0, false, true});

    Interpolate();

    UpdateLayers(deltaTime);

    ResolveWorldTransforms();

    // Where BuildUI publishes where the game is and the camera's aspect: after the first pass and before the scene load. The first tick of the
    // first frame has seen none, as in the app.
    if (m_viewWidth >= 1 && m_viewHeight >= 1) {
        PublishVirtualViewport(m_p.registry, static_cast<float>(m_viewWidth), static_cast<float>(m_viewHeight));
    }

    ApplyPendingSceneLoad();

    CloseFrameInput(true);

    ResolveWorldTransforms();
}

void SimulationDriver::SetVirtualView(int width, int height) {
    m_viewWidth = width;
    m_viewHeight = height;
}

void SimulationDriver::ClearContactViews() {
    ClearDebugContacts();
    m_frameContacts.clear();
}

void SimulationDriver::ClearDebugContacts() {
    m_debugContacts.Clear();
    // And what the scripts of the last tick drew (14.19): it is of the world that is gone as much as the contacts are.
    if (auto* drawn = m_p.registry.ctx().find<DebugTickLayer>()) drawn->shapes.Clear();
}

void SimulationDriver::ClearFramePaused() {
    m_framePaused = false;
}

} // namespace Supersonic
