#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace Supersonic {

// Worker-thread pool with a counter-based fence.
//
// Everything in this engine ran on one thread. That is the right default - most
// of the frame is either Vulkan command recording or ECS iteration that mutates
// shared state, and neither is safe to spread across threads without care - but
// it left the genuinely independent per-item work (particle integration,
// heightfield generation, per-vertex mesh post-processing) serialised for no
// reason.
//
// Deliberately small: a queue, N workers, and a pending counter. There is no
// work stealing and no job graph, because nothing here needs one, and a
// scheduler nobody can reason about is worse than a loop.
class JobSystem;

// What `JobSystem::Submit` hands back (card X4, step 2): one job's own completion, which a caller can ask about and wait for without waiting for every other job in the pool.
//
// A handle is a cheap shared reference to the job's state, so it can be copied, kept in a cache entry and outlive the job (the job holds its own reference too, so a handle that is dropped
// before the job runs costs the job nothing). `IsDone()` is an acquire load of a flag the job's worker stores with release AFTER it has written everything it produced, so a thread that
// reads `true` reads the job's results too. `Failed()` and `Error()` may be read once `IsDone()`; a job that throws is a job that finished, with its message kept here and logged once.
//
// `Wait()` is this job's wait and not the pool's: the calling thread runs the work that belongs to THIS handle (the job it names if that is still queued, or the queued groups of the
// dispatch it names) until it is done, and returns while unrelated jobs are still running or queued. It runs no other job: a frame's own wait must not take as long as a level's decode
// that happened to be queued ahead of it, and a decode that waits for its own dispatch must not run the next decode inside that wait. It is safe to call from inside a job (it helps with
// its own work rather than blocks, so a job that waits for a job it submitted, or for its own dispatch, cannot starve the pool), which the global `JobSystem::Wait()` is not.
class JobHandle {
public:
    JobHandle() = default;

    // False for a default-constructed handle, which names no job: it is "done" and has not failed.
    bool Valid() const { return m_state != nullptr; }
    bool IsDone() const;
    void Wait() const;
    bool Failed() const;
    const std::string& Error() const;

private:
    friend class JobSystem;
    struct State {
        std::atomic<bool> done{false};
        bool failed{false};   // written before `done` is released
        std::string error;    // the same
    };
    std::shared_ptr<State> m_state;
};

// A job that produces a value: the handle, and the value once `IsDone()` (and not `Failed()`).
template <typename T>
class JobResult {
public:
    JobHandle handle;
    // The value the job returned. Valid only after `handle.IsDone()` and only when the job did not throw; read it from one thread at a time.
    T& Value() const { return *m_value; }

private:
    friend class JobSystem;
    std::shared_ptr<T> m_value;
};

class JobSystem {
public:
    struct JobArgs {
        // Index of the item within the dispatch.
        uint32_t jobIndex{0};
        // Index of the group this job belongs to, for per-group scratch space.
        uint32_t groupIndex{0};
    };

    // Starts the workers. threadCount of 0 asks for hardware_concurrency minus
    // one, leaving a core for the thread that submits the work. Calling this
    // twice is a no-op, so a system can initialise it lazily without
    // coordinating with anyone else.
    static void Initialize(unsigned int threadCount = 0);

    // Drains outstanding work and joins. Safe to call without Initialize.
    static void Shutdown();

    static bool IsInitialized();
    static unsigned int ThreadCount();

    // Runs one task on a worker.
    static void Execute(const std::function<void()>& task);

    // Runs one task on a worker and returns its handle. With no pool running the task runs HERE, before Submit returns, and the handle is already done: a caller never checks first, and a
    // headless run (which has no pool) loads exactly as it would with one. The task's exception, if it throws, is caught and kept on the handle (and logged once): it never reaches a
    // worker's loop. A null task is a handle that is done and failed.
    static JobHandle Submit(std::function<void()> task);

    // The same, for a task that returns a value: `auto job = JobSystem::SubmitValue<Decoded>([] { return decode(); }); ... job.handle.Wait(); use(job.Value());`.
    template <typename T>
    static JobResult<T> SubmitValue(std::function<T()> task) {
        JobResult<T> result;
        result.m_value = std::make_shared<T>();
        std::shared_ptr<T> slot = result.m_value;
        result.handle = Submit([task = std::move(task), slot] { *slot = task(); });
        return result;
    }

    // Parallel-for over jobCount items, handed out in groups of groupSize. A
    // group is the unit of scheduling: one item per job would spend more time in
    // the queue than in the work.
    //
    // Falls back to running inline on the calling thread when the pool is not
    // running, so a caller never has to check first and headless tests need no
    // special case.
    //
    // Returns THIS dispatch's own completion (card X4, step 3): done when every group of it has finished, and a handle that is already done when the dispatch ran inline. A caller that
    // needs its results waits on that, `JobSystem::Dispatch(...).Wait()`, and not on the global `Wait()` below, which waits for every job in the pool: from inside a job (a glTF decoded on a
    // worker calls this to make its tangents) the global wait never returns, because it waits for the job that is waiting, and from the main thread it holds a frame until a prefetch decode that
    // has nothing to do with it is over. The handle's `Failed()` is never true: a group that throws is logged by the worker and counted finished, as it always was.
    static JobHandle Dispatch(uint32_t jobCount, uint32_t groupSize,
                              const std::function<void(JobArgs)>& task);

    // True while any submitted work is outstanding.
    static bool IsBusy();

    // Blocks until everything submitted so far has finished. The calling thread
    // helps out rather than sleeping, so a Wait from the main thread does not
    // waste a core.
    //
    // Not to be called from inside a job: it would wait on a counter that its
    // own unfinished job is holding up.
    static void Wait();

    // The rule for every wait: `JobHandle::Wait` is for one job, from anywhere. `JobSystem::Wait` (above) is for "everything", from the thread that owns the pool only, never from inside
    // a job and never from a thread that a job is waiting on.

private:
    friend class JobHandle;
    // Runs one queued job on the calling thread: the front of the queue, or - with `onlyOwnedBy` - the first job whose handle state that is (a handle's own work). False when there is none.
    static bool tryRunOneJob(const void* onlyOwnedBy = nullptr);
    // Execute and Submit: queues `task` (inline when no pool runs). `owner` is the state of the handle that will say it is done, null for none.
    static void enqueue(const std::function<void()>& task, const void* owner);
};

} // namespace Supersonic
