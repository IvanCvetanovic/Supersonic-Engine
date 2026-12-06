// A host that runs the real SupersonicApp with one layer that no game would write: it PAUSES THE
// GAME FROM OnUpdate, forever, once the simulation has reached a tick.
//
// WHY IT EXISTS. The time dial refuses a pause asked for inside a tick (no tick runs while paused, so
// nothing in a tick could ever resume), which leaves one way to strand a replay: per-frame code - a
// layer's OnUpdate, which runs once per frame - pausing from simulation state ("the player died") with
// nothing to resume it, and a --hidden replay has no live device to do that. The run would stop
// advancing and end as "Replay reproduced X of N" with exit status 0: a verification that passes
// without checking most of what it was asked to. SupersonicApp now counts the frames a replay
// has been stopped for and fails the run with its own message. That is app wiring, which no suite
// can construct (it needs a window and a device), so this is the smallest host that runs it for real:
// tools/verify-replay-stall.sh records a short run with the engine and replays it through this.
//
//   replay_stall_host [every engine argument: --hidden --frames N --fixed-step --scene ... --replay f]
//   SUPERSONIC_STALL_AT_TICK=N     pause from OnUpdate once the simulation tick reaches N
//                                  (unset, or 0, never: the control that must pass)
//   SUPERSONIC_STALL_RESUME_KEY=1  A PAUSE MENU FOR A PERSON, not part of any scripted check: the pause above ends
//                                  when Space is pressed (read in OnUpdate, which runs while the game is paused:
//                                  that is what a pause menu is), and the layer then reports, from OnFixedUpdate, every
//                                  tick whose input shows Space as pressed. The press that RESUMED must not be one
//                                  of them (a paused game drops the input queued meanwhile, so a key made in a menu
//                                  does not reach the world when it closes); a press made while the game is running
//                                  must be reported once (the control: the probe can see a press at all). Run windowed
//                                  with a scene (--scene starts Play) and no --frames, and press Space.
//   SUPERSONIC_HOLD_PROBE_AT=T     THE WORLD HOLD'S EVENTS AND CONTACTS, THROUGH THE REAL APP (a different check, which
//                                  needs no replay): at tick T this layer emits one event and asks for a 5-tick world
//                                  hold from OnFixedUpdate, and reads, on every tick after, what the app delivers it. The
//                                  app's two calls on a held tick - EventQueue::BeginTick(registry, held) and the
//                                  contact tracker's HoldTick - are wiring no suite can construct, and this is the
//                                  smallest program that runs them. After the hold it prints `[Probe] PASS` or
//                                  `[Probe] FAIL ...` and the host exits non-zero on a FAIL:
//                                    - no event is delivered on the 5 held ticks, the one emitted at T is delivered on
//                                      the first tick after them, and it is not delivered again;
//                                    - no Enter or Exit edge reaches the layer on any held tick (the tracker is told the
//                                      tick is held BEFORE the layers run since S1, so the first held tick reads a Stay
//                                      where it used to read the real tick T's edge);
//                                    - the check was not vacuous: the tick that asked for the hold, T, DID read an edge (the
//                                      tracker stands above the layers since S1, so the layer reads the real tick's own Enter or
//                                      Exit in that very tick). If it did not, the probe says NOTHING TO CHECK and fails: pick
//                                      another T (0 prints every tick's edges and events and holds nothing, to choose one).
//                                  Run: --hidden --frames 200 --fixed-step --scene assets/scenes/MainScene.scene. MainScene
//                                  has boxes landing on a floor, so edges exist on some ticks.
//
//   SUPERSONIC_SEED_PROBE=1        THE RUN SEED, THROUGH THE REAL APP (a different check): a layer that does what a game
//                                  wanting a different run each time does. In OnAttach it claims a seed from ENTROPY (the
//                                  steady clock's nanoseconds) with RandomService::ClaimRunSeed, USES THE NUMBER IT IS GIVEN
//                                  BACK to derive its level's root (Reseed) and place an entity by that root (so hashed state at
//                                  checkpoint 0 depends on which seed is in force, and a recording that kept the root it derived
//                                  and not the seed it claimed would have the replay derive from the derived root),
//                                  and from OnFixedUpdate draws one number a tick from a shared stream (so the stream, and with
//                                  it the root seed, is in the hash from the first tick on). It prints `[SeedProbe] claimed
//                                  <entropy>, in force <seed>`. The app's two lines that carry the seed - the recorder's capture
//                                  on the first tick and the replayer's pin before any layer attaches - are wiring no suite can
//                                  construct; tools/verify-seed-probe.sh records a run, replays it (the layer asks for other
//                                  entropy and must be given the recorded seed back), and runs the controls that must FAIL: the
//                                  same file with its seed line removed, and with another seed in it.
//
// It returns what the engine's own main() does for a replay: non-zero when it diverged, and
// non-zero when it stalled (LaunchOptions::ReplayFailure, the call main() makes).

#include "core/Components.hpp"
#include "core/ContactTracker.hpp"
#include "core/EngineLayer.hpp"
#include "core/EventQueue.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/RandomService.hpp"
#include "core/SimulationClock.hpp"
#include "core/SupersonicApp.hpp"
#include "core/TimeControl.hpp"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

class PauseFromUpdateLayer final : public Supersonic::EngineLayer {
public:
    PauseFromUpdateLayer(unsigned long long stallAtTick, bool resumeOnKey)
        : m_stallAtTick(stallAtTick), m_resumeOnKey(resumeOnKey) {}
    const char* Name() const override { return "PauseFromUpdate"; }

    void OnAttach(entt::registry&) override {
        if (m_resumeOnKey) Supersonic::Input::BindActionKey(kProbe, Supersonic::Key::Space);
    }

    // Per frame, which is the only place a pause is accepted: the decision reads simulation state
    // (the clock's tick), as "the player died" would, and nothing here ever resumes it - unless a person
    // asked for the pause menu (SUPERSONIC_STALL_RESUME_KEY), which resumes once, on Space.
    void OnUpdate(entt::registry& registry, float) override {
        if (m_stallAtTick == 0) return;
        auto& dial = Supersonic::TimeControl::Get(registry);
        if (m_resumeOnKey && m_paused && Supersonic::Input::WasPressed(kProbe)) {
            dial.SetPaused(false);
            m_paused = false;
            m_resumed = true;
            const auto* clock = registry.ctx().find<Supersonic::SimulationClock>();
            std::cout << "[Host] Space pressed in OnUpdate while paused: resumed at tick "
                      << (clock != nullptr ? clock->tick : 0) << ". No tick below should report that press." << std::endl;
            return;
        }
        if (m_resumed) return;
        const auto* clock = registry.ctx().find<Supersonic::SimulationClock>();
        if (clock != nullptr && clock->tick >= m_stallAtTick) {
            if (!m_paused && m_resumeOnKey) {
                std::cout << "[Host] Paused from OnUpdate at tick " << clock->tick << ". Press Space to resume." << std::endl;
            }
            m_paused = true;
            dial.SetPaused(true);
        }
    }

    // What a tick was handed: a press edge on Space. Read only when the pause menu is asked for.
    void OnFixedUpdate(entt::registry& registry, float) override {
        if (!m_resumeOnKey || !Supersonic::Input::TickWasPressed(kProbe)) return;
        const auto* clock = registry.ctx().find<Supersonic::SimulationClock>();
        std::cout << "[Host] tick " << (clock != nullptr ? clock->tick : 0) << " was handed a Space press"
                  << (m_resumed ? "" : " (the game has not been paused yet: the control)") << "." << std::endl;
    }

private:
    static constexpr const char* kProbe = "HostProbe";
    unsigned long long m_stallAtTick;
    bool m_resumeOnKey;
    bool m_paused{false};
    bool m_resumed{false};
};

// WHAT A LAYER IS DELIVERED UNDER A WORLD HOLD, read through the real app (SUPERSONIC_HOLD_PROBE_AT). Layers tick
// under a hold and read the event queue and the contact tracker, so this is the layer a game would write.
class HoldProbeLayer final : public Supersonic::EngineLayer {
public:
    static constexpr unsigned kHoldTicks = 5;
    explicit HoldProbeLayer(unsigned long long at) : m_at(at) {}
    const char* Name() const override { return "HoldProbe"; }
    bool Failed() const { return m_failed; }

    void OnFixedUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<Supersonic::SimulationClock>();
        if (clock == nullptr) return;
        const unsigned long long tick = clock->tick;               // already counted: the tick this call is part of

        // What this tick was handed: the events, and the contact edges of every entity.
        const std::size_t events = Supersonic::EventQueue::Current(registry).size();
        std::size_t enters = 0;
        std::size_t stays = 0;
        std::size_t exits = 0;
        if (auto* const* tracker = registry.ctx().find<Supersonic::ContactTracker*>(); tracker != nullptr && *tracker != nullptr) {
            for (const auto entity : registry.view<Supersonic::TransformComponent>()) {
                const auto* list = (*tracker)->For(entity);
                if (list == nullptr) continue;
                for (const auto& event : *list) {
                    if (event.phase == Supersonic::ContactTracker::Phase::Enter) ++enters;
                    else if (event.phase == Supersonic::ContactTracker::Phase::Stay) ++stays;
                    else ++exits;
                }
            }
        }

        if (m_at == 0) {                                           // the scan: choose a tick
            if (events + enters + exits > 0) {
                std::cout << "[Probe] tick " << tick << ": " << events << " event(s), contacts enter " << enters << " stay " << stays
                          << " exit " << exits << std::endl;
            }
            return;
        }

        if (tick == m_at) {
            m_edgesWhenAsked = enters + exits;                     // THIS tick's edge: the tracker stands above the layers (S1)
            Supersonic::EventQueue::Event probe;
            probe.kind = Supersonic::EventQueue::kUser;
            probe.name = Supersonic::EventQueue::NameId("host_probe");
            m_emitted = Supersonic::EventQueue::Emit(registry, probe);
            Supersonic::TimeControl::Get(registry).RequestWorldHold(kHoldTicks);
            return;
        }
        if (tick < m_at) return;

        const unsigned long long after = tick - m_at;              // 1 is the first held tick
        if (after > kHoldTicks + 2) return;                        // the verdict was given; the rest is not this check's
        const bool held = after <= kHoldTicks;
        std::cout << "[Probe] tick " << tick << (held ? " (held)" : "       ") << ": " << events << " event(s), contacts enter "
                  << enters << " stay " << stays << " exit " << exits << std::endl;
        if (held && events != 0) fail("a held tick delivered an event to a layer: the queue's tick ran on a held tick");
        if (held && enters + exits != 0) fail("a held tick read an Enter or an Exit: the tracker was not told the tick is held");
        if (after == kHoldTicks + 1 && events != 1) fail("the tick after the hold did not deliver the one event emitted when it was asked for");
        if (after == kHoldTicks + 2) {
            if (events != 0) fail("the event was delivered a second time");
            if (!m_emitted) fail("the event was refused when the layer emitted it");
            if (m_edgesWhenAsked == 0) fail("NOTHING TO CHECK: the tick that asked for the hold read no contact edge, so a tracker that repeated one would pass; "
                                            "pick another SUPERSONIC_HOLD_PROBE_AT (0 lists the ticks that have edges)");
            if (!m_failed) std::cout << "[Probe] PASS: nothing was delivered under the hold, the event arrived once on the first tick after it, and no contact edge repeated" << std::endl;
        }
    }

private:
    void fail(const char* why) {
        m_failed = true;
        std::cout << "[Probe] FAIL: " << why << std::endl;
    }
    unsigned long long m_at;
    bool m_emitted{false};
    bool m_failed{false};
    std::size_t m_edgesWhenAsked{0};
};

// WHAT A GAME THAT WANTS A DIFFERENT RUN EACH TIME DOES (SUPERSONIC_SEED_PROBE): claims a seed from entropy in OnAttach and
// uses what it is given back, deriving its level's root from it. The entity it places carries that root in its position, so the state hash at checkpoint 0 -
// taken before any tick has drawn - already depends on which seed is in force, and a pin that arrived after OnAttach would
// leave the replay with the entropy's seed and diverge there.
class SeedProbeLayer final : public Supersonic::EngineLayer {
public:
    const char* Name() const override { return "SeedProbe"; }

    void OnAttach(entt::registry& registry) override {
        const auto entropy = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        Supersonic::RandomService& random = Supersonic::RandomService::Get(registry);
        const uint64_t inForce = random.ClaimRunSeed(entropy);
        std::cout << "[SeedProbe] claimed " << entropy << ", in force " << inForce << std::endl;
        // A game that numbers its levels derives each level's root from its claim, so the root in force is NOT what
        // the game claimed. The recording must keep the claim: a replay hands it back to this ClaimRunSeed, and this
        // derivation then lands on the root of the run that was recorded.
        random.Reseed(Supersonic::RandomService::Mix64(inForce ^ 0x5EED5EEDull));
        const entt::entity marker = registry.create();
        registry.emplace<Supersonic::TransformComponent>(marker).position.x = static_cast<float>(random.RootSeed() & 0xFFFFu);
    }

    // One draw a tick from a shared stream: the stream is in the state hash from the first tick.
    void OnFixedUpdate(entt::registry& registry, float) override {
        Supersonic::RandomService::Get(registry).Stream("probe").NextU64();
    }
};

// The value of an environment variable, or empty. getenv is what MSVC calls unsafe (C4996, an error under /WX), so the
// Windows branch asks the CRT for a copy, as tests/DeviceFixture.hpp does for its switches.
std::string envText(const char* name) {
#ifdef _WIN32
    std::string out;
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, name) == 0 && text != nullptr) out = text;
    std::free(text);
    return out;
#else
    const char* text = std::getenv(name);
    return text != nullptr ? text : "";
#endif
}

} // namespace

int main(int argc, char** argv) {
    const auto options = Supersonic::LaunchOptions::Parse(argc, argv);
    if (!options.ok) {
        std::cerr << "[Host] " << options.error << std::endl;
        return EXIT_FAILURE;
    }
    // The tick to pause at (unset or 0: never), whether Space resumes it, and the tick of the hold probe (unset: none).
    const std::string stallText = envText("SUPERSONIC_STALL_AT_TICK");
    const unsigned long long stallAt = stallText.empty() ? 0 : std::strtoull(stallText.c_str(), nullptr, 10);
    const bool resumeOnKey = envText("SUPERSONIC_STALL_RESUME_KEY") == "1";
    const std::string probeText = envText("SUPERSONIC_HOLD_PROBE_AT");
    const bool probing = !probeText.empty();
    const unsigned long long probeAt = probing ? std::strtoull(probeText.c_str(), nullptr, 10) : 0;

    try {
        Supersonic::SupersonicApp app(options);
        app.PushLayer(std::make_unique<PauseFromUpdateLayer>(stallAt, resumeOnKey));
        if (envText("SUPERSONIC_SEED_PROBE") == "1") app.PushLayer(std::make_unique<SeedProbeLayer>());
        HoldProbeLayer* probe = nullptr;
        if (probing) {
            auto owned = std::make_unique<HoldProbeLayer>(probeAt);
            probe = owned.get();
            app.PushLayer(std::move(owned));
        }
        app.Run();
        // The very call the engine's own main() makes, so the exit status below is the one a real run gets.
        if (const std::string failure = Supersonic::LaunchOptions::ReplayFailure(app.ReplayDiverged(), app.ReplayStalled());
            !failure.empty()) {
            std::cerr << "[Host] " << failure << "; failing the run." << std::endl;
            return EXIT_FAILURE;
        }
        if (probe != nullptr && probeAt != 0 && probe->Failed()) {
            std::cerr << "[Host] The hold probe failed; failing the run." << std::endl;
            return EXIT_FAILURE;
        }
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
