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
    };

    explicit DeferredTaskQueue(const size_t aMaxPending = kDefaultMaxPending) noexcept
        : m_maxPending(aMaxPending > 0 ? aMaxPending : 1)
    {
    }

    bool Enqueue(std::function<void()> aFunctor, const bool aSessionScoped = false) noexcept
    {
        if (!aFunctor)
            return false;

        std::function<void()> rejected;
        {
            const std::lock_guard lock(m_mutex);
            if (m_closed.load(std::memory_order_acquire))
            {
                rejected = std::move(aFunctor);
            }
            else if (m_tasks.size() >= m_maxPending)
            {
                m_droppedOverflow.fetch_add(1, std::memory_order_relaxed);
                rejected = std::move(aFunctor);
            }
            else
            {
                const uint64_t cSession = m_sessionGeneration.load(std::memory_order_acquire);
                m_tasks.push_back(Task{cSession, aSessionScoped, std::move(aFunctor)});
                const size_t cDepth = m_tasks.size();
                size_t peak = m_peakPending.load(std::memory_order_relaxed);
                while (cDepth > peak && !m_peakPending.compare_exchange_weak(peak, cDepth, std::memory_order_relaxed))
                {
                }
                return true;
            }
        }
        // Destroy rejected functor outside the lock so destructor side effects cannot deadlock.
        rejected = nullptr;
        return false;
    }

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
    }

    /**
     * @brief Drains queued tasks with optional count and wall-clock microsecond budgets.
     *
     * At least one eligible task always runs per non-empty Drain() call to guarantee forward progress.
     * Any tasks left unexecuted because of aMaxTasks or aTimeBudgetUs remain in strict FIFO order for
     * the next Drain(), while Shutdown() or CancelSession() cancels them cleanly.
     */
    DrainResult Drain(const size_t aMaxTasks = 0, const uint64_t aTimeBudgetUs = 0) noexcept
    {
        std::deque<Task> batch;
        bool moreRemainingInQueue = false;
        {
            const std::lock_guard lock(m_mutex);
            if (m_closed.load(std::memory_order_acquire) || m_tasks.empty())
                return {};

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
                moreRemainingInQueue = !m_tasks.empty();
            }
        }

        const auto cStart = aTimeBudgetUs > 0 ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        DrainResult result{};
        if (moreRemainingInQueue)
            result.HitBudget = true;

        size_t index = 0;
        const size_t cBatchSize = batch.size();
        for (; index < cBatchSize; ++index)
        {
            auto& task = batch[index];
            if (m_closed.load(std::memory_order_acquire))
            {
                ++result.Cancelled;
                task.Functor = nullptr;
                continue;
            }

            if (task.SessionScoped && task.SessionGeneration != m_sessionGeneration.load(std::memory_order_acquire))
            {
                ++result.Cancelled;
                task.Functor = nullptr;
                continue;
            }

            if (aTimeBudgetUs > 0 && result.Executed > 0)
            {
                const auto cElapsedUs = static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - cStart).count());
                if (cElapsedUs >= aTimeBudgetUs)
                {
                    result.HitBudget = true;
                    break;
                }
            }

            auto functor = std::move(task.Functor);
            task.Functor = nullptr;
            functor();
            functor = nullptr;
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
                const size_t cDepth = m_tasks.size();
                size_t peak = m_peakPending.load(std::memory_order_relaxed);
                while (cDepth > peak && !m_peakPending.compare_exchange_weak(peak, cDepth, std::memory_order_relaxed))
                {
                }
            }
        }

        if (index < cBatchSize || moreRemainingInQueue)
        {
            const std::lock_guard lock(m_mutex);
            result.Deferred = m_tasks.size();
        }
        return result;
    }

    [[nodiscard]] size_t PendingSize() const noexcept
    {
        const std::lock_guard lock(m_mutex);
        return m_tasks.size();
    }

    [[nodiscard]] size_t Capacity() const noexcept { return m_maxPending; }
    [[nodiscard]] size_t PeakPending() const noexcept { return m_peakPending.load(std::memory_order_relaxed); }
    [[nodiscard]] uint64_t DroppedOverflow() const noexcept { return m_droppedOverflow.load(std::memory_order_relaxed); }
    [[nodiscard]] uint64_t GetSessionGeneration() const noexcept { return m_sessionGeneration.load(std::memory_order_acquire); }
    [[nodiscard]] bool IsClosed() const noexcept { return m_closed.load(std::memory_order_acquire); }

private:
    struct Task
    {
        uint64_t SessionGeneration{};
        bool SessionScoped{false};
        std::function<void()> Functor;
    };

    size_t m_maxPending;
    mutable std::mutex m_mutex;
    std::deque<Task> m_tasks;
    std::atomic<uint64_t> m_sessionGeneration{1};
    std::atomic<bool> m_closed{false};
    std::atomic<uint64_t> m_droppedOverflow{0};
    std::atomic<size_t> m_peakPending{0};
};
