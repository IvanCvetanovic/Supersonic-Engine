#include "core/JobSystem.hpp"
#include "core/Log.hpp"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <iostream>
#include <mutex>
#include <thread>
#include <vector>

namespace Supersonic {

namespace {

struct Job {
    std::function<void(JobSystem::JobArgs)> task;
    uint32_t groupIndex{0};
    uint32_t begin{0};
    uint32_t end{0};
    // Called once after the group's items have run (or one of them threw), before the pool's counter comes down: a dispatch's handle counts its groups through it.
    std::function<void()> finished;
    // The state of the handle that says this job is done (a Submit's, a Dispatch's); null for Execute, which has none. A handle's Wait runs jobs with ITS state here and no others.
    const void* owner{nullptr};
};

struct Pool {
    std::vector<std::thread> workers;
    std::deque<Job> queue;

    std::mutex mutex;
    std::condition_variable wake;

    // Counts groups submitted but not yet finished. A counter rather than a
    // per-dispatch future, because the fence needed here is "everything is done",
    // and that is one atomic instead of an allocation per dispatch.
    std::atomic<uint32_t> pending{0};
    std::atomic<bool> running{false};
};

Pool& pool() {
    static Pool instance;
    return instance;
}

} // namespace

bool JobSystem::IsInitialized() {
    return pool().running.load(std::memory_order_acquire);
}

unsigned int JobSystem::ThreadCount() {
    return static_cast<unsigned int>(pool().workers.size());
}

bool JobSystem::tryRunOneJob(const void* onlyOwnedBy) {
    Pool& p = pool();

    Job job;
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        // The front of the queue, or - for a handle's wait - the first job that handle owns. A waiter that ran whatever was at the front ran another job's work in the middle of its
        // own wait (a level's glTF decode inside a frame's particle dispatch), and nested: a decode that waits for its own tangents ran the next decode inside that wait.
        auto next = p.queue.begin();
        if (onlyOwnedBy != nullptr) {
            next = std::find_if(p.queue.begin(), p.queue.end(), [onlyOwnedBy](const Job& queued) { return queued.owner == onlyOwnedBy; });
        }
        if (next == p.queue.end()) return false;
        job = std::move(*next);
        p.queue.erase(next);
    }

    // The counter must come down even if the job throws. Leaking it once hangs
    // every future Wait() forever, which presents as a frozen engine rather than
    // as the exception that caused it.
    try {
        for (uint32_t i = job.begin; i < job.end; ++i) {
            job.task(JobArgs{i, job.groupIndex});
        }
    } catch (const std::exception& e) {
        SUPERSONIC_LOG_ERROR("JobSystem") << "Job threw: " << e.what() << std::endl;
    } catch (...) {
        SUPERSONIC_LOG_ERROR("JobSystem") << "Job threw a non-std exception." << std::endl;
    }

    if (job.finished) job.finished();

    p.pending.fetch_sub(1, std::memory_order_release);
    return true;
}

void JobSystem::Initialize(unsigned int threadCount) {
    Pool& p = pool();
    if (p.running.load(std::memory_order_acquire)) return;

    if (threadCount == 0) {
        const unsigned int hardware = std::max(1u, std::thread::hardware_concurrency());
        // One core is left for the thread that submits the work, which is also
        // the thread that records Vulkan commands.
        threadCount = hardware > 1 ? hardware - 1 : 1;
    }

    p.running.store(true, std::memory_order_release);
    p.workers.reserve(threadCount);

    for (unsigned int i = 0; i < threadCount; ++i) {
        p.workers.emplace_back([] {
            Pool& self = pool();
            while (true) {
                if (tryRunOneJob()) continue;

                std::unique_lock<std::mutex> lock(self.mutex);
                // The predicate is re-checked under the lock, so a job queued
                // between the failed pop above and this wait is not missed.
                self.wake.wait(lock, [&self] {
                    return !self.queue.empty() || !self.running.load(std::memory_order_acquire);
                });
                if (!self.running.load(std::memory_order_acquire) && self.queue.empty()) return;
            }
        });
    }

    SUPERSONIC_LOG_INFO("JobSystem") << threadCount << " worker thread(s) started ("
              << std::thread::hardware_concurrency() << " hardware threads reported)." << std::endl;
}

void JobSystem::Shutdown() {
    Pool& p = pool();
    if (!p.running.load(std::memory_order_acquire)) return;

    // Finish what was submitted before tearing down, so a job holding a
    // reference to something the caller is about to destroy has already run.
    Wait();

    p.running.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        p.wake.notify_all();
    }

    for (auto& worker : p.workers) {
        if (worker.joinable()) worker.join();
    }
    p.workers.clear();

    SUPERSONIC_LOG_INFO("JobSystem") << "Workers joined." << std::endl;
}

bool JobHandle::IsDone() const {
    return m_state == nullptr || m_state->done.load(std::memory_order_acquire);
}

void JobHandle::Wait() const {
    // Runs what is queued FOR THIS HANDLE while it is not done: the job it names, or the groups of the dispatch it names. Nothing else. The work is either still queued (this thread
    // takes it, ahead of whatever else is queued), or running on a worker or on another waiter (a yield and a look again), or done. Helping with ANY queued job, as JobSystem::Wait
    // does for the pool, made a frame's own wait run a level's decodes (review pass, finding 5) and nest them (finding 14); it is the pool owner's wait that may do that.
    while (!IsDone()) {
        if (!JobSystem::tryRunOneJob(m_state.get())) std::this_thread::yield();
    }
}

bool JobHandle::Failed() const {
    return m_state != nullptr && IsDone() && m_state->failed;
}

const std::string& JobHandle::Error() const {
    static const std::string none;
    return (m_state != nullptr && IsDone()) ? m_state->error : none;
}

JobHandle JobSystem::Submit(std::function<void()> task) {
    JobHandle handle;
    handle.m_state = std::make_shared<JobHandle::State>();
    std::shared_ptr<JobHandle::State> state = handle.m_state;

    if (!task) {
        state->failed = true;
        state->error = "no task";
        state->done.store(true, std::memory_order_release);
        return handle;
    }

    // The task's own wrapper: whatever it does, the handle is finished when it returns, and an exception is the handle's and not the worker loop's.
    std::function<void()> wrapped = [task = std::move(task), state] {
        try {
            task();
        } catch (const std::exception& e) {
            state->failed = true;
            state->error = e.what();
            SUPERSONIC_LOG_ERROR("JobSystem") << "Job threw: " << e.what() << std::endl;
        } catch (...) {
            state->failed = true;
            state->error = "a non-std exception";
            SUPERSONIC_LOG_ERROR("JobSystem") << "Job threw a non-std exception." << std::endl;
        }
        state->done.store(true, std::memory_order_release);
    };

    enqueue(wrapped, state.get());   // inline, here, when the pool is not running
    return handle;
}

void JobSystem::Execute(const std::function<void()>& task) {
    enqueue(task, nullptr);
}

void JobSystem::enqueue(const std::function<void()>& task, const void* owner) {
    if (!task) return;

    if (!IsInitialized()) {
        task();
        return;
    }

    Pool& p = pool();
    p.pending.fetch_add(1, std::memory_order_acquire);
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        Job job;
        job.task = [task](JobArgs) { task(); };
        job.begin = 0;
        job.end = 1;
        job.owner = owner;
        p.queue.push_back(std::move(job));
    }
    p.wake.notify_one();
}

JobHandle JobSystem::Dispatch(uint32_t jobCount, uint32_t groupSize,
                              const std::function<void(JobArgs)>& task) {
    if (jobCount == 0 || !task) return JobHandle();
    if (groupSize == 0) groupSize = 1;

    // Inline when there is no pool, or when the whole dispatch is one group -
    // handing a single group to a worker and then waiting for it costs more than
    // doing it here.
    //
    // In 64 bits: `jobCount + groupSize - 1` wraps in 32 when the group size is
    // large - jobCount 2 with a group size of 0xFFFFFFFF made zero groups, so with
    // a pool running the task was queued as nothing and never ran, with no error.
    // The count itself is at most jobCount, so it fits the narrower type again.
    const auto groupCount = static_cast<uint32_t>(
        (static_cast<uint64_t>(jobCount) + groupSize - 1) / groupSize);
    if (!IsInitialized() || groupCount == 1) {
        for (uint32_t i = 0; i < jobCount; ++i) {
            task(JobArgs{i, 0});
        }
        return JobHandle();
    }

    // The dispatch's own completion: the last group to finish stores `done`. The decrement is acq_rel so that every group's writes are visible to the thread that makes the last one, and its
    // release store of `done` hands them all to whoever sees the handle done.
    JobHandle handle;
    handle.m_state = std::make_shared<JobHandle::State>();
    auto remaining = std::make_shared<std::atomic<uint32_t>>(groupCount);
    std::shared_ptr<JobHandle::State> state = handle.m_state;

    Pool& p = pool();
    p.pending.fetch_add(groupCount, std::memory_order_acquire);
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        for (uint32_t group = 0; group < groupCount; ++group) {
            Job job;
            job.task = task;
            job.owner = state.get();
            job.groupIndex = group;
            job.begin = group * groupSize;   // below jobCount by construction, so it fits
            job.end = static_cast<uint32_t>(
                std::min<uint64_t>(static_cast<uint64_t>(job.begin) + groupSize, jobCount));
            job.finished = [remaining, state] {
                if (remaining->fetch_sub(1, std::memory_order_acq_rel) == 1) {
                    state->done.store(true, std::memory_order_release);
                }
            };
            p.queue.push_back(std::move(job));
        }
    }
    p.wake.notify_all();
    return handle;
}

bool JobSystem::IsBusy() {
    return pool().pending.load(std::memory_order_acquire) > 0;
}

void JobSystem::Wait() {
    // The waiting thread runs jobs instead of blocking. Otherwise the main
    // thread idles through every dispatch it issues, which on a 4-core machine
    // throws away a quarter of the available work.
    while (IsBusy()) {
        if (!tryRunOneJob()) {
            std::this_thread::yield();
        }
    }
}

} // namespace Supersonic
