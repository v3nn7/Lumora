#pragma once

#include "core/MoveOnlyTask.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <type_traits>
#include <vector>

namespace lumora {

/// Fixed pool of worker threads executing submitted jobs FIFO.
///
/// - submit() returns a std::future (exceptions propagate through it).
/// - parallelFor() splits a range into chunks; the calling thread works too, so it is safe to
///   call from the main thread and never deadlocks waiting for busy workers.
/// Jobs must not block waiting for other queued jobs (use the caller-runs pattern instead).
class JobSystem {
public:
    /// workers == 0: hardware_concurrency() - 1 (at least one).
    explicit JobSystem(unsigned workers = 0);
    ~JobSystem();
    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;

    /// Process-wide pool, created on first use.
    [[nodiscard]] static JobSystem& global();

    template <class F>
    auto submit(F&& job) -> std::future<std::invoke_result_t<std::decay_t<F>>> {
        using R = std::invoke_result_t<std::decay_t<F>>;
        auto task = std::make_shared<std::packaged_task<R()>>(std::forward<F>(job));
        std::future<R> future = task->get_future();
        enqueue([task] { (*task)(); });
        return future;
    }

    /// Calls fn(begin, end) over [0, count) in chunks of at most `grain` items; blocks until done.
    void parallelFor(std::size_t count, std::size_t grain, const std::function<void(std::size_t, std::size_t)>& fn);

    [[nodiscard]] unsigned workerCount() const noexcept { return static_cast<unsigned>(workers_.size()); }
    /// Jobs waiting to start (diagnostics).
    [[nodiscard]] std::size_t pending() const;

private:
    void enqueue(MoveOnlyTask job);
    bool runOne();  // executes one queued job on the calling thread if available
    void workerLoop();

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<MoveOnlyTask> queue_;
    std::atomic<bool> stopRequested_{false};
    std::vector<std::thread> workers_;
};

} // namespace lumora
