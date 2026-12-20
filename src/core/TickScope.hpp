#pragma once

namespace Supersonic {

// "A tick is running on this thread" (card X4, step 5). SimulationDriver::Simulate holds one for the length of its body, so that a call whose answer depends on how fast a
// worker thread is - SceneManager::Progress and IsPrepared, the progress of a level being read ahead - can refuse to answer from inside the simulation, where an answer that
// moved with the machine's timing would make the world a function of it. A thread-local depth, so a tick on the main thread is not seen by a worker and a nested scope (a tick
// that runs a tick, which a test's host does) closes only its own.
class TickScope {
public:
    TickScope() { ++depth(); }
    ~TickScope() { --depth(); }
    TickScope(const TickScope&) = delete;
    TickScope& operator=(const TickScope&) = delete;

    static bool Active() { return depth() > 0; }

private:
    static int& depth() {
        static thread_local int value = 0;
        return value;
    }
};

} // namespace Supersonic
