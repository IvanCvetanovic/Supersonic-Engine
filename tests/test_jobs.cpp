// Regression tests for the job system.
//
// Everything ran on one thread before this. The failure modes of the fix are all
// silent: a fence that returns before the work is done produces a wrong result
// once in a hundred runs, an item skipped at the tail of a dispatch loses a
// vertex, and a leaked counter hangs the engine rather than crashing it.
//
// These run the pool for real rather than mocking it, and each concurrency check
// repeats enough times that a race has to be very lucky to hide.

#include "TestHarness.hpp"
#include "core/JobSystem.hpp"
#include "core/Log.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace Supersonic;

static void testDispatchRunsInlineWithoutAPool() {
    // Every caller relies on this: no pool means the work still happens, so a
    // headless test or a packaged tool needs no special case.
    JobSystem::Shutdown();
    CHECK_MSG(!JobSystem::IsInitialized(), "no pool should be running here");

    std::vector<int> values(100, 0);
    JobSystem::Dispatch(100, 8, [&values](JobSystem::JobArgs args) {
        values[args.jobIndex] = 1;
    });

    CHECK_EQ(static_cast<size_t>(std::count(values.begin(), values.end(), 1)), size_t{100});
}

static void testEveryItemRunsExactlyOnce() {
    JobSystem::Initialize(4);
    CHECK(JobSystem::IsInitialized());
    CHECK_EQ(JobSystem::ThreadCount(), 4u);

    // A count that is not a multiple of the group size, which is where an
    // off-by-one at the tail hides.
    constexpr uint32_t kCount = 10'001;
    std::vector<std::atomic<int>> hits(kCount);
    for (auto& hit : hits) hit.store(0);

    JobSystem::Dispatch(kCount, 128, [&hits](JobSystem::JobArgs args) {
        hits[args.jobIndex].fetch_add(1);
    });
    JobSystem::Wait();

    size_t missing = 0;
    size_t duplicated = 0;
    for (const auto& hit : hits) {
        const int n = hit.load();
        if (n == 0) ++missing;
        if (n > 1) ++duplicated;
    }
    CHECK_MSG(missing == 0, "no item may be skipped");
    CHECK_MSG(duplicated == 0, "and none may run twice");
}

static void testWaitIsARealFence() {
    // Repeated, because a fence that is merely usually correct passes once.
    for (int attempt = 0; attempt < 20; ++attempt) {
        constexpr uint32_t kCount = 4096;
        std::vector<uint32_t> values(kCount, 0);

        JobSystem::Dispatch(kCount, 64, [&values](JobSystem::JobArgs args) {
            values[args.jobIndex] = args.jobIndex + 1;
        });
        JobSystem::Wait();

        CHECK_MSG(!JobSystem::IsBusy(), "Wait must leave nothing outstanding");

        // Read immediately after the fence with no further synchronisation: if
        // Wait returned early, some entry is still zero.
        const uint64_t sum = std::accumulate(values.begin(), values.end(), uint64_t{0});
        const uint64_t expected = uint64_t{kCount} * (kCount + 1) / 2;
        if (sum != expected) {
            CHECK_MSG(false, "Wait returned before every job had finished");
            break;
        }
    }
}

static void testGroupsCoverContiguousRanges() {
    constexpr uint32_t kCount = 1000;
    constexpr uint32_t kGroup = 100;
    std::vector<uint32_t> groupOf(kCount, 0xFFFFFFFFu);

    JobSystem::Dispatch(kCount, kGroup, [&groupOf](JobSystem::JobArgs args) {
        groupOf[args.jobIndex] = args.groupIndex;
    });
    JobSystem::Wait();

    // Item i must be in group i / kGroup, so per-group scratch space is a valid
    // thing for a caller to key on.
    for (uint32_t i = 0; i < kCount; ++i) {
        if (groupOf[i] != i / kGroup) {
            CHECK_MSG(false, "item " + std::to_string(i) + " landed in the wrong group");
            return;
        }
    }
    CHECK(true);
}

static void testWorkActuallySpreadsAcrossThreads() {
    // Counts distinct thread ids, and does not leave it to the scheduler to
    // produce a second one.
    //
    // This used to rely on the groups overlapping "genuinely" in time. They
    // do not on a busy machine: one thread can drain all sixty-four groups
    // before another is scheduled, and the check failed in roughly one run in
    // five on a two-core CI runner and most runs with the cores busy - with
    // nothing wrong in the pool. So each job now holds its thread until a
    // second thread has started a job too, which turns "did the work spread"
    // into something the pool itself decides rather than the machine's load.
    //
    // The wait is bounded by one deadline shared by every job. A pool that
    // really did run everything on one thread therefore costs the test one
    // deadline and then fails the check, rather than costing it a deadline per
    // group.
    if (std::thread::hardware_concurrency() < 2) {
        CHECK_MSG(true, "single-core host, nothing to spread");
        return;
    }

    std::vector<std::atomic<size_t>> ids(64);
    for (auto& id : ids) id.store(0);

    std::atomic<size_t> firstThread{0};
    std::atomic<bool> secondThreadSeen{false};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);

    JobSystem::Dispatch(2048, 32, [&](JobSystem::JobArgs args) {
        const size_t hash = std::hash<std::thread::id>{}(std::this_thread::get_id());
        ids[args.groupIndex % ids.size()].store(hash);

        size_t expected = 0;
        if (!firstThread.compare_exchange_strong(expected, hash) && expected != hash) {
            secondThreadSeen.store(true);
        }
        while (!secondThreadSeen.load() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::yield();
        }
    });
    JobSystem::Wait();

    std::vector<size_t> distinct;
    for (const auto& id : ids) {
        const size_t value = id.load();
        if (value == 0) continue;
        if (std::find(distinct.begin(), distinct.end(), value) == distinct.end()) {
            distinct.push_back(value);
        }
    }
    CHECK_MSG(distinct.size() >= 2, "the dispatch must have run on more than one thread");
}

static void testExecuteRunsSingleTasks() {
    std::atomic<int> counter{0};
    for (int i = 0; i < 50; ++i) {
        JobSystem::Execute([&counter] { counter.fetch_add(1); });
    }
    JobSystem::Wait();
    CHECK_EQ(counter.load(), 50);
}

static void testAThrowingJobDoesNotHangTheFence() {
    // A leaked pending counter is the worst outcome here: every later Wait
    // blocks forever, which presents as a frozen engine rather than as the
    // exception that caused it.
    JobSystem::Dispatch(16, 4, [](JobSystem::JobArgs args) {
        if (args.jobIndex == 7) throw std::runtime_error("deliberate");
    });
    JobSystem::Wait();
    CHECK_MSG(!JobSystem::IsBusy(), "the counter must come down even when a job throws");

    // And the pool must still be usable afterwards.
    std::atomic<int> counter{0};
    JobSystem::Dispatch(100, 10, [&counter](JobSystem::JobArgs) { counter.fetch_add(1); });
    JobSystem::Wait();
    CHECK_EQ(counter.load(), 100);
}

static void testDegenerateArgumentsAreHarmless() {
    std::atomic<int> counter{0};

    JobSystem::Dispatch(0, 16, [&counter](JobSystem::JobArgs) { counter.fetch_add(1); });
    JobSystem::Wait();
    CHECK_EQ(counter.load(), 0);

    // A zero group size would divide by zero if it were not clamped.
    JobSystem::Dispatch(10, 0, [&counter](JobSystem::JobArgs) { counter.fetch_add(1); });
    JobSystem::Wait();
    CHECK_EQ(counter.load(), 10);

    JobSystem::Dispatch(5, 16, nullptr);
    JobSystem::Wait();
    CHECK(true);
}

static void testInitializeIsIdempotentAndShutdownIsSafe() {
    const unsigned int before = JobSystem::ThreadCount();
    JobSystem::Initialize(8);
    CHECK_MSG(JobSystem::ThreadCount() == before,
              "a second Initialize must not spin up another pool");

    JobSystem::Shutdown();
    CHECK(!JobSystem::IsInitialized());
    JobSystem::Shutdown(); // must not crash or hang
    CHECK(!JobSystem::IsInitialized());

    // And it must come back up cleanly.
    JobSystem::Initialize(2);
    CHECK_EQ(JobSystem::ThreadCount(), 2u);
    std::atomic<int> counter{0};
    JobSystem::Dispatch(64, 8, [&counter](JobSystem::JobArgs) { counter.fetch_add(1); });
    JobSystem::Wait();
    CHECK_EQ(counter.load(), 64);
    JobSystem::Shutdown();
}

static void testAHugeGroupSizeStillRunsTheTask() {
    // The group count was `(jobCount + groupSize - 1) / groupSize` in 32 bits. With a
    // pool running, a job count of 2 and a group size of 0xFFFFFFFF wrapped to zero
    // groups: nothing was queued and the task silently never ran.
    JobSystem::Initialize(4);
    std::atomic<int> counter{0};
    JobSystem::Dispatch(2, 0xFFFFFFFFu, [&counter](JobSystem::JobArgs) { counter.fetch_add(1); });
    JobSystem::Wait();
    CHECK_MSG(counter.load() == 2, "both items run with a group size larger than the job count");

    counter = 0;
    JobSystem::Dispatch(1000, 0x80000000u, [&counter](JobSystem::JobArgs) { counter.fetch_add(1); });
    JobSystem::Wait();
    CHECK_MSG(counter.load() == 1000, "and with a group size of two to the thirty-first");
}

// ---- X4, step 2: Submit and the handle it returns --------------------------------------------------------------------------------

static void testADefaultHandleNamesNoJobAndANullTaskIsAFailedOne() {
    const JobHandle none;
    CHECK_MSG(!none.Valid() && none.IsDone() && !none.Failed() && none.Error().empty(), "a default handle names no job: not valid, done, not failed, no error");
    none.Wait();   // returns at once
    CHECK(true);

    JobSystem::Shutdown();
    const JobHandle null = JobSystem::Submit(nullptr);
    CHECK_MSG(null.Valid() && null.IsDone() && null.Failed() && null.Error() == "no task", "a null task is a handle that is done and failed, with a reason, and the reason is the one the null task has (not what calling an empty function throws)");
}

static void testSubmitRunsInlineWithoutAPoolAndTheHandleIsAlreadyDone() {
    JobSystem::Shutdown();
    CHECK(!JobSystem::IsInitialized());
    const std::thread::id caller = std::this_thread::get_id();
    std::thread::id ranOn;
    int produced = 0;
    const JobHandle handle = JobSystem::Submit([&] { ranOn = std::this_thread::get_id(); produced = 7; });
    CHECK_MSG(handle.Valid() && handle.IsDone() && !handle.Failed(), "with no pool the task has run before Submit returns");
    CHECK_MSG(ranOn == caller && produced == 7, "on the calling thread, with its result visible");
    handle.Wait();   // done already
    CHECK(!JobSystem::IsBusy());
}

static void testSubmitRunsOnAWorkerAndTheHandleSaysWhenItIsDone() {
    JobSystem::Initialize(2);
    std::atomic<bool> started{false};
    std::atomic<bool> release{false};
    int produced = 0;   // a plain int: the handle's release and acquire are what make it readable (ThreadSanitizer holds the claim)
    const std::thread::id caller = std::this_thread::get_id();
    std::thread::id ranOn;
    const JobHandle handle = JobSystem::Submit([&] {
        ranOn = std::this_thread::get_id();
        started.store(true);
        while (!release.load()) std::this_thread::yield();
        produced = 99;
    });
    while (!started.load()) std::this_thread::yield();
    CHECK_MSG(!handle.IsDone(), "a job that is still running is not done");
    release.store(true);
    handle.Wait();
    CHECK_MSG(handle.IsDone() && !handle.Failed(), "and is once its Wait returns");
    CHECK_MSG(produced == 99, "with what the job wrote visible to the thread that waited");
    CHECK_MSG(ranOn != caller, "on a worker, not on the caller");
    JobSystem::Wait();
    JobSystem::Shutdown();
}

static void testAHandlesWaitDoesNotWaitForEveryOtherJob() {
    // THE POINT OF A HANDLE. JobSystem::Wait is "everything"; a handle's Wait is one job. One worker, held by a job that does not finish until the test lets it: a job queued behind it
    // is run by the thread that waits for it, and the wait returns while the first is still in the pool.
    JobSystem::Initialize(1);
    std::atomic<bool> blockerStarted{false};
    std::atomic<bool> release{false};
    const JobHandle blocker = JobSystem::Submit([&] {
        blockerStarted.store(true);
        while (!release.load()) std::this_thread::yield();
    });
    while (!blockerStarted.load()) std::this_thread::yield();   // the worker has it: what is submitted next waits in the queue
    int quick = 0;
    const JobHandle second = JobSystem::Submit([&] { quick = 5; });
    second.Wait();
    CHECK_MSG(second.IsDone() && quick == 5, "the waiter ran the queued job itself");
    CHECK_MSG(!blocker.IsDone() && JobSystem::IsBusy(), "and returned while the other job was still running (JobSystem::Wait would still be waiting)");
    release.store(true);
    blocker.Wait();
    CHECK(blocker.IsDone());
    JobSystem::Wait();
    JobSystem::Shutdown();
}

static void testAThrowingSubmittedJobIsTheHandlesAndTheFenceStillOpens() {
    for (const bool pool : {false, true}) {
        JobSystem::Shutdown();
        if (pool) JobSystem::Initialize(2);
        Log::Clear();
        const JobHandle thrower = JobSystem::Submit([] { throw std::runtime_error("boom"); });
        const JobHandle odd = JobSystem::Submit([] { throw 42; });
        const JobHandle fine = JobSystem::Submit([] {});
        thrower.Wait();
        odd.Wait();
        fine.Wait();
        const std::string where = pool ? " (pool)" : " (inline)";
        CHECK_MSG(thrower.IsDone() && thrower.Failed() && thrower.Error() == "boom", "a std exception is kept, with its message" + where);
        CHECK_MSG(odd.IsDone() && odd.Failed() && !odd.Error().empty(), "anything else is a failure with a message" + where);
        CHECK_MSG(fine.IsDone() && !fine.Failed() && fine.Error().empty(), "and a job that did not throw is not failed" + where);
        JobSystem::Wait();   // the counter came down for every one of them: this returns
        CHECK_MSG(!JobSystem::IsBusy(), "so the pool is idle" + where);
        // REVIEW PASS (X4): a job that threw is said once in the log (nobody may be waiting on its handle), each in its own words; found by the statement sweep, which deleted both lines and passed.
        bool saidBoom = false, saidOdd = false;
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.level != Log::Level::Error || entry.category != "JobSystem") continue;
            if (entry.message.find("Job threw: boom") != std::string::npos) saidBoom = true;
            if (entry.message.find("Job threw a non-std exception") != std::string::npos) saidOdd = true;
        }
        CHECK_MSG(saidBoom, "a std exception a job threw is logged as an error of the job system, with its message" + where);
        CHECK_MSG(saidOdd, "and so is anything else" + where);
        Log::Clear();
    }
    JobSystem::Shutdown();
}

static void testSubmitValueReturnsTheResultOfTheJob() {
    for (const bool pool : {false, true}) {
        JobSystem::Shutdown();
        if (pool) JobSystem::Initialize(2);
        auto number = JobSystem::SubmitValue<int>([] { return 42; });
        auto text = JobSystem::SubmitValue<std::string>([] { return std::string("decoded"); });
        auto failing = JobSystem::SubmitValue<int>([]() -> int { throw std::runtime_error("no value"); });
        number.handle.Wait();
        text.handle.Wait();
        failing.handle.Wait();
        const std::string where = pool ? " (pool)" : " (inline)";
        CHECK_MSG(!number.handle.Failed() && number.Value() == 42, "an int comes back" + where);
        CHECK_MSG(!text.handle.Failed() && text.Value() == "decoded", "and a string" + where);
        CHECK_MSG(failing.handle.Failed() && failing.handle.Error() == "no value", "a job that throws has an error and no value to read" + where);
    }
    JobSystem::Shutdown();
}

static void testAJobCanSubmitAndWaitForAJobOfItsOwnWithoutStarvingThePool() {
    // Sixteen outer jobs on two workers, each submitting an inner job and waiting for it. A wait that blocked would leave both workers waiting for inner jobs that sit behind the
    // other outer jobs: a deadlock. A handle's Wait helps (it runs queued jobs), so this finishes.
    JobSystem::Initialize(2);
    constexpr int kOuter = 16;
    std::atomic<int> inner{0};
    std::vector<JobHandle> outer;
    for (int i = 0; i < kOuter; ++i) {
        outer.push_back(JobSystem::Submit([&inner] {
            const JobHandle child = JobSystem::Submit([&inner] { inner.fetch_add(1); });
            child.Wait();
        }));
    }
    for (const JobHandle& handle : outer) handle.Wait();
    CHECK_EQ(inner.load(), kOuter);
    JobSystem::Wait();
    JobSystem::Shutdown();
}

static void testManyThreadsSubmitAndWaitAtOnce() {
    JobSystem::Initialize(3);
    constexpr int kThreads = 4;
    constexpr int kEach = 300;
    std::atomic<int> ran{0};
    std::atomic<int> notDone{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&] {
            std::vector<JobHandle> mine;
            for (int i = 0; i < kEach; ++i) mine.push_back(JobSystem::Submit([&ran] { ran.fetch_add(1); }));
            for (const JobHandle& handle : mine) {
                handle.Wait();
                if (!handle.IsDone()) notDone.fetch_add(1);
            }
        });
    }
    for (std::thread& thread : threads) thread.join();
    CHECK_EQ(ran.load(), kThreads * kEach);
    CHECK_EQ(notDone.load(), 0);
    JobSystem::Wait();
    JobSystem::Shutdown();
}

static void testAHandleOutlivesTheJobsTaskAndThePool() {
    JobSystem::Initialize(2);
    JobHandle kept;
    {
        std::atomic<int> value{0};
        kept = JobSystem::Submit([&value] { value.store(3); });
        kept.Wait();
        CHECK_EQ(value.load(), 3);
    }
    JobSystem::Shutdown();   // drains and joins
    CHECK_MSG(kept.Valid() && kept.IsDone() && !kept.Failed(), "a handle kept past the pool's Shutdown still reads done");
    kept.Wait();
    // A job that is queued when the pool shuts down has run by the time Shutdown returns, and its handle says so.
    JobSystem::Initialize(1);
    std::atomic<int> count{0};
    std::vector<JobHandle> queued;
    for (int i = 0; i < 50; ++i) queued.push_back(JobSystem::Submit([&count] { count.fetch_add(1); }));
    JobSystem::Shutdown();
    bool all = true;
    for (const JobHandle& handle : queued) all = all && handle.IsDone();
    CHECK_MSG(all && count.load() == 50, "fifty queued jobs have all run when Shutdown returns, and every handle is done");
}

static void testADispatchHandsBackItsOwnCompletion() {
    // X4, step 3. Without a pool, or for a dispatch of one group, the work ran before Dispatch returned and the handle names nothing: it is done. With a pool and several groups it is a
    // handle of the dispatch's own, done exactly when every group has run, and whatever the groups wrote is there to read after its Wait.
    JobSystem::Shutdown();
    std::vector<int> inline_(300, 0);
    const JobHandle none = JobSystem::Dispatch(300u, 64u, [&](JobSystem::JobArgs args) { inline_[args.jobIndex] = 1; });
    CHECK_MSG(none.IsDone() && !none.Failed() && std::accumulate(inline_.begin(), inline_.end(), 0) == 300, "no pool: the dispatch ran here and its handle is done");
    CHECK_MSG(JobSystem::Dispatch(0u, 64u, [](JobSystem::JobArgs) {}).IsDone(), "an empty dispatch is a handle that is done");

    JobSystem::Initialize(3);
    std::vector<int> sums(5000, 0);
    const JobHandle handle = JobSystem::Dispatch(5000u, 100u, [&](JobSystem::JobArgs args) { sums[args.jobIndex] = static_cast<int>(args.jobIndex) + 1; });
    handle.Wait();
    CHECK(handle.IsDone());
    long long total = 0;
    for (const int value : sums) total += value;
    CHECK_MSG(total == 5000LL * 5001LL / 2, "every item of every group had run when Wait returned, and its write is visible here");
    CHECK_MSG(JobSystem::Dispatch(10u, 100u, [](JobSystem::JobArgs) {}).IsDone(), "one group runs inline even with a pool: nothing to wait for");
    JobSystem::Wait();
    JobSystem::Shutdown();
}

static void testADispatchesWaitDoesNotWaitForEveryOtherJob() {
    // The reason Dispatch hands a handle back. One worker is held by a job that does not end until the test says so; a dispatch made now and waited on through its handle completes (the
    // waiting thread runs its groups) while the pool still has that job: the pool-wide wait would not have returned.
    JobSystem::Initialize(1);
    std::atomic<bool> blockerStarted{false};
    std::atomic<bool> release{false};
    const JobHandle blocker = JobSystem::Submit([&] {
        blockerStarted.store(true);
        while (!release.load()) std::this_thread::yield();
    });
    while (!blockerStarted.load()) std::this_thread::yield();
    std::atomic<int> ran{0};
    const JobHandle handle = JobSystem::Dispatch(400u, 50u, [&](JobSystem::JobArgs) { ran.fetch_add(1); });
    handle.Wait();
    CHECK_EQ(ran.load(), 400);
    CHECK_MSG(!blocker.IsDone() && JobSystem::IsBusy(), "the dispatch's wait returned while an unrelated job was still running");
    release.store(true);
    blocker.Wait();
    JobSystem::Wait();
    JobSystem::Shutdown();
}

static void testAJobCanDispatchAndWaitForItsOwnDispatch() {
    // What a glTF decoded on a worker does (MeshData::computeTangents): a job dispatches and waits. With the pool-wide wait that is a deadlock (the job waits for itself); with the
    // dispatch's handle it is not, on a pool of one worker or of several, with the outer jobs outnumbering the workers.
    for (const unsigned int workers : {1u, 3u}) {
        JobSystem::Initialize(workers);
        constexpr int kOuter = 12;
        std::vector<int> done(kOuter, 0);
        std::vector<JobHandle> outer;
        for (int i = 0; i < kOuter; ++i) {
            outer.push_back(JobSystem::Submit([&done, i] {
                std::vector<int> cells(600, 0);
                JobSystem::Dispatch(600u, 40u, [&cells](JobSystem::JobArgs args) { cells[args.jobIndex] = 2; }).Wait();
                done[static_cast<size_t>(i)] = std::accumulate(cells.begin(), cells.end(), 0);
            }));
        }
        for (const JobHandle& handle : outer) handle.Wait();
        bool all = true;
        for (const int value : done) all = all && value == 1200;
        CHECK_MSG(all, "every outer job saw its own dispatch finished, on " + std::to_string(workers) + " worker(s)");
        JobSystem::Wait();
        JobSystem::Shutdown();
    }
}

static void testAHandlesWaitRunsOnlyItsOwnWorkAndNeverAnotherJobsDecode() {
    // REVIEW PASS (X4), finding 5. A wait on a handle used to run whatever job was at the front of the queue, so a frame's own Dispatch(...).Wait() (the particles', the terrain's) that was
    // made while a level's decodes were queued ran one of those decodes on the calling thread and took as long as it did. One worker, held by a job that does not end until the test says so;
    // three jobs that stand for decodes queued behind it; a dispatch and a submitted job of the waiter's own made after them. Waiting for either must run that work and nothing else.
    JobSystem::Initialize(1);
    const std::thread::id caller = std::this_thread::get_id();
    std::atomic<bool> blockerStarted{false};
    std::atomic<bool> release{false};
    const JobHandle blocker = JobSystem::Submit([&] {
        blockerStarted.store(true);
        while (!release.load()) std::this_thread::yield();
    });
    while (!blockerStarted.load()) std::this_thread::yield();
    // A job nobody owns (Execute's: fire and forget) queued ahead of them as well: a handle's wait is no more its business than the decodes are.
    std::atomic<int> anonymousRan{0};
    JobSystem::Execute([&] { anonymousRan.fetch_add(1); });
    std::atomic<int> decodesRan{0};
    std::atomic<int> decodesOnTheCaller{0};
    std::vector<JobHandle> decodes;
    for (int i = 0; i < 3; ++i) {
        decodes.push_back(JobSystem::Submit([&] {
            decodesRan.fetch_add(1);
            if (std::this_thread::get_id() == caller) decodesOnTheCaller.fetch_add(1);
        }));
    }

    std::atomic<int> items{0};
    JobSystem::Dispatch(400u, 50u, [&](JobSystem::JobArgs) { items.fetch_add(1); }).Wait();
    CHECK_EQ(items.load(), 400);
    CHECK_MSG(decodesRan.load() == 0 && decodesOnTheCaller.load() == 0,
              "a dispatch's wait ran the dispatch's own groups and none of the three jobs queued ahead of them (ran " + std::to_string(decodesRan.load()) + ")");

    int own = 0;
    const JobHandle mine = JobSystem::Submit([&] { own = 7; });
    mine.Wait();
    CHECK_MSG(own == 7 && decodesRan.load() == 0, "a submitted job's wait ran that job, jumping the queue, and none of the others");
    CHECK_MSG(anonymousRan.load() == 0, "and neither wait ran the job nobody owns that was queued first (ran " + std::to_string(anonymousRan.load()) + ")");
    CHECK_MSG(!blocker.IsDone(), "the worker was held throughout: nothing but this thread could have run any of it");

    release.store(true);
    // Polled and not waited for: a wait for one of them would run it here (its own work), which is the rule and not what this line looks at.
    for (const JobHandle& decode : decodes) {
        while (!decode.IsDone()) std::this_thread::yield();
    }
    CHECK_MSG(decodesRan.load() == 3 && decodesOnTheCaller.load() == 0, "the three ran, on the worker, when it was free");
    JobSystem::Wait();   // the pool's own wait helps with anything queued and returns when nothing is
    CHECK_MSG(anonymousRan.load() == 1, "the job nobody owns ran once, when the pool was waited for");
    blocker.Wait();
    JobSystem::Wait();
    JobSystem::Shutdown();
}

static void testAJobThatWaitsForItsOwnDispatchDoesNotRunTheNextJobInsideItsWait() {
    // REVIEW PASS (X4), finding 14. A glTF decoded on a worker dispatches its tangents and waits. When that wait ran the next queued job, which did the same, the stack of the first held
    // every queued decode (forty models, forty frames deep) and every one of them finished at the same instant, when the chain unwound. Each job here notes how many jobs are open on its
    // own thread: with a wait that runs only its own groups it is one, however many are queued.
    JobSystem::Initialize(1);
    static thread_local int open = 0;
    std::atomic<int> deepest{0};
    std::vector<JobHandle> handles;
    for (int i = 0; i < 8; ++i) {
        handles.push_back(JobSystem::Submit([&] {
            ++open;
            int seen = deepest.load();
            while (open > seen && !deepest.compare_exchange_weak(seen, open)) {}
            std::vector<int> cells(600, 0);
            JobSystem::Dispatch(600u, 40u, [&cells](JobSystem::JobArgs args) { cells[args.jobIndex] = 1; }).Wait();
            --open;
        }));
    }
    for (const JobHandle& handle : handles) handle.Wait();
    CHECK_MSG(deepest.load() == 1, "no job ran inside another's wait: the deepest nesting was " + std::to_string(deepest.load()));
    JobSystem::Wait();
    JobSystem::Shutdown();
}

static void runTests() {
    testDispatchRunsInlineWithoutAPool();
    testEveryItemRunsExactlyOnce();
    testWaitIsARealFence();
    testGroupsCoverContiguousRanges();
    testWorkActuallySpreadsAcrossThreads();
    testExecuteRunsSingleTasks();
    testAThrowingJobDoesNotHangTheFence();
    testDegenerateArgumentsAreHarmless();
    testAHugeGroupSizeStillRunsTheTask();
    testInitializeIsIdempotentAndShutdownIsSafe();

    // X4, step 2: Submit and its handle.
    testADefaultHandleNamesNoJobAndANullTaskIsAFailedOne();
    testSubmitRunsInlineWithoutAPoolAndTheHandleIsAlreadyDone();
    testSubmitRunsOnAWorkerAndTheHandleSaysWhenItIsDone();
    testAHandlesWaitDoesNotWaitForEveryOtherJob();
    testAThrowingSubmittedJobIsTheHandlesAndTheFenceStillOpens();
    testSubmitValueReturnsTheResultOfTheJob();
    testAJobCanSubmitAndWaitForAJobOfItsOwnWithoutStarvingThePool();
    testManyThreadsSubmitAndWaitAtOnce();
    testAHandleOutlivesTheJobsTaskAndThePool();

    // X4, step 3: Dispatch's own handle.
    testADispatchHandsBackItsOwnCompletion();
    testADispatchesWaitDoesNotWaitForEveryOtherJob();
    testAJobCanDispatchAndWaitForItsOwnDispatch();

    // Review pass: a wait runs its own work only.
    testAHandlesWaitRunsOnlyItsOwnWorkAndNeverAnotherJobsDecode();
    testAJobThatWaitsForItsOwnDispatchDoesNotRunTheNextJobInsideItsWait();
}

// X4, step 2: nine cases of Submit and its handle (inline and on a worker, a wait that is one job's and not the pool's, an exception kept on the handle, a value, a job that waits for its own
// job on a pool smaller than the jobs, four threads submitting at once, a handle that outlives Shutdown) make it 75 (GCC 13.3, Release; nothing here depends on the machine). Step 3's
// three Dispatch cases make 84 and the review pass's two (a wait that runs only its own work) make 90; the sweep's survivors (the pool's anonymous job a wait must not run, the null task's own
// message, the two log lines of a job that threw) make 96. Measured on GCC 13.3, Release, and again under ThreadSanitizer (RelWithDebInfo): 96 in both.
TEST_MAIN("test_jobs", 96)
