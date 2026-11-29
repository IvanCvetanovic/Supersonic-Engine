#include "core/SimulationDriver.hpp"

#include "core/Application.hpp"
#include "core/ContactTracker.hpp"
#include "core/EventQueue.hpp"
#include "core/Input.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/LayerStack.hpp"
#include "core/Log.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/Profiler.hpp"
#include "core/RecordingSession.hpp"
#include "core/SceneManager.hpp"
#include "core/ScriptEngine.hpp"
#include "core/SimulationClock.hpp"
#include "core/SpriteAnimationSystem.hpp"
#include "core/TickPacer.hpp"
#include "core/TimeControl.hpp"
#include "core/UIInput.hpp"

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
    auto& clock = m_p.registry.ctx().contains<SimulationClock>()
                      ? m_p.registry.ctx().get<SimulationClock>()
                      : m_p.registry.ctx().emplace<SimulationClock>();
    const float gameTick = clock.fixedDelta > 0.0f ? clock.fixedDelta : kDefaultGameTick;

    const int physicsSubsteps = std::max(
        1, static_cast<int>(std::lround(gameTick / kFixedPhysicsStep)));
    const float physicsStep = gameTick / static_cast<float>(physicsSubsteps);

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
        if (!m_p.recording.Step(m_p.registry, clock.tick)) break;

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
            for (int sub = 0; sub < physicsSubsteps; ++sub) {
                SUPERSONIC_PROFILE(Physics);
                PhysicsSystem::Update(m_p.registry, physicsStep, &m_stepContacts);
                if (sub + 1 < physicsSubsteps) {
                    m_contacts.insert(m_contacts.end(),
                                      m_stepContacts.begin(), m_stepContacts.end());
                }
            }
        } else {
            // HELD: the solver does not run, and it is the solver that clears this list, so the
            // last step's contacts would be appended to this tick's below as if they had just
            // happened. A held tick touched nothing.
            m_stepContacts.clear();
        }

        // The simulation's own clock, advanced once per TICK and never
        // from the frame delta. Everything that needs to know what time
        // it is in the world reads this; anything reading a wall clock
        // instead cannot be replayed.
        ++clock.tick;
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
        if (tickPlan.runSprites) {
            SUPERSONIC_PROFILE(Sprites);
            SpriteAnimationSystem::Update(m_p.registry, gameTick);
        }

        // A game's simulation, on the game's tick. AFTER physics, so a
        // tick reads the positions this step just produced rather than
        // the previous one's.
        {
            SUPERSONIC_PROFILE(GameLayers);
            m_p.layers.FixedUpdate(m_p.registry, gameTick);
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
            m_p.contactTracker.Update(m_contacts);
        } else {
            m_p.contactTracker.HoldTick();
        }

        if (tickPlan.runScripts) { SUPERSONIC_PROFILE(Scripts); ScriptEngine::Update(m_p.registry, gameTick); }

        // Immediately after, and inside the same tick. Spawning or
        // destroying during the script pass invalidates the iteration
        // the pass is in the middle of, and a spawn queued by one tick
        // must exist before the next one runs rather than appearing at
        // the end of the frame.
        ScriptEngine::ApplyPendingCommands(m_p.registry);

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
        TickPacer::ReplayIsStalled(m_p.pacer.StalledFrames(), in.nobodyWatching, clock.tick,
                                   m_p.recording.ReplayTickCount())) {
        m_p.recording.NoteStalled(clock.tick);
        SUPERSONIC_LOG_ERROR("Replay")
            << "stalled at tick " << clock.tick << " of " << m_p.recording.ReplayTickCount()
            << ": the game has been paused (or its time scale is 0) for " << m_p.pacer.StalledFrames()
            << " frames by code that runs per frame, and nothing resumed it, so the rest of the recording "
               "was never run. Ending the run." << std::endl;
        Application::RequestQuit();
    }
}

void SimulationDriver::ClearContactViews() {
    m_frameContacts.clear();
    m_debugContacts.Clear();
}

void SimulationDriver::ClearDebugContacts() {
    m_debugContacts.Clear();
}

void SimulationDriver::ClearFramePaused() {
    m_framePaused = false;
}

} // namespace Supersonic
