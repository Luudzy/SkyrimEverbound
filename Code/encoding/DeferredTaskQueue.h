#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <utility>

/**
 * @brief Lock-and-swap deferred task queue with capacity bounds, execution budgets, session cancellation,
 * and shutdown safety.
 *
 * TiltedPhoques::TaskQueue::Drain() (TiltedCore v0.2.9) holds its non-recursive std::mutex across every callback
 * invocation, which deadlocks on reentrant enqueue or lock-order inversion with engine worker threads. This queue
 * pops a bounded batch under lock, executes every callback with no mutex held, preserves strict FIFO order across
 * budgeted drains, and destroys discarded/completed functors outside the lock.
 */
struct DeferredTaskQueue
{
    static constexpr size_t kDefaultMaxPending = 8192;

    struct DrainResult
    {
        size_t Executed{};
        size_t Cancelled{};
        size_t Deferred{};
        bool HitBudget{false};
        size_t Pending{};
        size_t ShallowPendingBytes{};
        uint64_t ElapsedUs{};
        uint64_t OldestBatchUs{};
    };

    explicit DeferredTaskQueue(const size_t aMaxPending = kDefaultMaxPending) noexcept
        : m_maxPending(aMaxPending > 0 ? aMaxPending : 1)
    {
    }

    bool Enqueue(std::function<void()> aFunctor, const bool aSessionScoped = false) noexcept
    {
        return EnqueueWithSession(aSessionScoped ? GetSessionGeneration() : 0, std::move(aFunctor));
    }

    bool EnqueueForSession(uint64_t aSession, std::function<void()> aFunctor) noexcept
    {
        return aSession != 0 && EnqueueWithSession(aSession, std::move(aFunctor));
    }

private:
    bool EnqueueWithSession(uint64_t aSession, std::function<void()> aFunctor) noexcept
    {
        if (!aFunctor)
            return false;

        std::function<void()> rejected;
        {
            const std::lock_guard lock(m_mutex);
            if (m_closed.load(std::memory_order_acquire) ||
                (aSession != 0 && aSession != m_sessionGeneration.load(std::memory_order_acquire)))
            {
                rejected = std::move(aFunctor);
            }
            else if (m_pending.load(std::memory_order_relaxed) >= m_maxPending)
            {
                m_droppedOverflow.fetch_add(1, std::memory_order_relaxed);
                rejected = std::move(aFunctor);
            }
            else
            {
                m_tasks.push_back(Task{aSession, aSession != 0, Clock::now(), std::move(aFunctor)});
                const size_t cDepth = m_pending.fetch_add(1, std::memory_order_relaxed) + 1;
                m_peakPending.store(std::max(cDepth, m_peakPending.load(std::memory_order_relaxed)), std::memory_order_relaxed);
                return true;
            }
        }
        // Destroy rejected functor outside the lock so destructor side effects cannot deadlock.
        rejected = nullptr;
        return false;
    }

public:
    uint64_t CancelSession() noexcept
    {
        std::deque<Task> discarded;
        uint64_t nextGeneration = 0;
        {
            const std::lock_guard lock(m_mutex);
            nextGeneration = m_sessionGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;

            std::deque<Task> retained;
            for (auto& task : m_tasks)
            {
                if (task.SessionScoped)
                    discarded.push_back(std::move(task));
                else
                    retained.push_back(std::move(task));
            }
            m_tasks.swap(retained);
        }
        ReleaseDiscarded(discarded);
        return nextGeneration;
    }

    void Shutdown() noexcept
    {
        std::deque<Task> discarded;
        {
            const std::lock_guard lock(m_mutex);
            m_closed.store(true, std::memory_order_release);
            m_sessionGeneration.fetch_add(1, std::memory_order_acq_rel);
            m_tasks.swap(discarded);
        }
        ReleaseDiscarded(discarded);
    }

    /**
     * @brief Drains queued tasks with optional count and wall-clock microsecond budgets.
     *
     * At least one eligible task always runs per non-empty Drain() call to guarantee forward progress.
     * Any tasks left unexecuted because of aMaxTasks or aTimeBudgetUs remain in strict FIFO order for
     * the next Drain(). Concurrent and reentrant drains perform no work.
     * Shutdown() and CancelSession() invalidate unclaimed work. A callback already
     * claimed by the drain may finish, so the owner must quiesce the drain before destruction.
     */
    DrainResult Drain(const size_t aMaxTasks = 0, const uint64_t aTimeBudgetUs = 0) noexcept
    {
        const auto cStart = Clock::now();
        std::deque<Task> batch;
        DrainResult result{};
        {
            const std::lock_guard lock(m_mutex);
            if (m_draining || m_closed.load(std::memory_order_acquire) || m_tasks.empty())
                return {};
            m_draining = true;
            result.OldestBatchUs = ElapsedUs(m_tasks.front().EnqueuedAt, Clock::now());

            if (aMaxTasks == 0 || m_tasks.size() <= aMaxTasks)
            {
                m_tasks.swap(batch);
            }
            else
            {
                for (size_t i = 0; i < aMaxTasks; ++i)
                {
                    batch.push_back(std::move(m_tasks.front()));
                    m_tasks.pop_front();
                }
                result.HitBudget = !m_tasks.empty();
            }
        }

        size_t index = 0;
        const size_t cBatchSize = batch.size();
        for (; index < cBatchSize; ++index)
        {
            auto& task = batch[index];
            if (m_closed.load(std::memory_order_acquire))
            {
                ++result.Cancelled;
                task.Functor = nullptr;
                ReleasePending(1);
                continue;
            }

            if (task.SessionScoped && task.SessionGeneration != m_sessionGeneration.load(std::memory_order_acquire))
            {
                ++result.Cancelled;
                task.Functor = nullptr;
                ReleasePending(1);
                continue;
            }

            if (aTimeBudgetUs > 0 && result.Executed > 0)
            {
                if (ElapsedUs(cStart, Clock::now()) >= aTimeBudgetUs)
                {
                    result.HitBudget = true;
                    break;
                }
            }

            auto functor = std::move(task.Functor);
            task.Functor = nullptr;
            functor();
            functor = nullptr;
            ReleasePending(1);
            ++result.Executed;
        }

        // Re-prepend any unexecuted tasks due to time budget back to the front of m_tasks in FIFO order.
        if (index < cBatchSize)
        {
            std::deque<Task> discarded;
            {
                const std::lock_guard lock(m_mutex);
                const bool cClosedNow = m_closed.load(std::memory_order_acquire);
                const uint64_t cCurrentSession = m_sessionGeneration.load(std::memory_order_acquire);
                for (size_t r = cBatchSize; r > index; --r)
                {
                    auto& leftover = batch[r - 1];
                    if (cClosedNow || (leftover.SessionScoped && leftover.SessionGeneration != cCurrentSession))
                    {
                        ++result.Cancelled;
                        discarded.push_back(std::move(leftover));
                    }
                    else
                    {
                        m_tasks.push_front(std::move(leftover));
                    }
                }
            }
            ReleaseDiscarded(discarded);
        }

        {
            const std::lock_guard lock(m_mutex);
            result.Deferred = m_tasks.size();
            result.Pending = PendingSize();
            // std::function does not expose heap capture sizes or allocator retention.
            result.ShallowPendingBytes = result.Pending * sizeof(Task);
            result.ElapsedUs = ElapsedUs(cStart, Clock::now());
            m_draining = false;
        }
        return result;
    }

    [[nodiscard]] size_t PendingSize() const noexcept { return m_pending.load(std::memory_order_relaxed); }
    [[nodiscard]] size_t Capacity() const noexcept { return m_maxPending; }
    [[nodiscard]] size_t PeakPending() const noexcept { return m_peakPending.load(std::memory_order_relaxed); }
    [[nodiscard]] uint64_t DroppedOverflow() const noexcept { return m_droppedOverflow.load(std::memory_order_relaxed); }
    [[nodiscard]] uint64_t GetSessionGeneration() const noexcept { return m_sessionGeneration.load(std::memory_order_acquire); }
    [[nodiscard]] bool IsClosed() const noexcept { return m_closed.load(std::memory_order_acquire); }

private:
    using Clock = std::chrono::steady_clock;

    struct Task
    {
        uint64_t SessionGeneration{};
        bool SessionScoped{false};
        Clock::time_point EnqueuedAt{};
        std::function<void()> Functor;
    };

    static uint64_t ElapsedUs(Clock::time_point aStart, Clock::time_point aEnd) noexcept
    {
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(aEnd - aStart).count());
    }

    void ReleasePending(size_t aCount) noexcept
    {
        if (aCount != 0)
            m_pending.fetch_sub(aCount, std::memory_order_relaxed);
    }

    void ReleaseDiscarded(std::deque<Task>& aDiscarded) noexcept
    {
        const size_t cCount = aDiscarded.size();
        aDiscarded.clear(); // Capture destructors may reenter the queue.
        ReleasePending(cCount);
    }

    size_t m_maxPending;
    mutable std::mutex m_mutex;
    std::deque<Task> m_tasks;
    // Includes the current batch and tasks whose captures are still being destroyed.
    std::atomic<size_t> m_pending{0};
    bool m_draining{false};
    std::atomic<uint64_t> m_sessionGeneration{1};
    std::atomic<bool> m_closed{false};
    std::atomic<uint64_t> m_droppedOverflow{0};
    std::atomic<size_t> m_peakPending{0};
};
