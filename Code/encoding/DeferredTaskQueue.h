#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <utility>

/**
 * @brief Lock-and-swap deferred task queue with session cancellation and shutdown semantics.
 *
 * TiltedPhoques::TaskQueue::Drain() (TiltedCore v0.2.9) holds its non-recursive std::mutex across every callback
 * invocation, which deadlocks on reentrant enqueue or lock-order inversion with engine worker threads. This queue
 * swaps pending tasks out under lock and executes every callback with no mutex held.
 */
struct DeferredTaskQueue
{
    struct DrainResult
    {
        size_t Executed{};
        size_t Cancelled{};
    };

    bool Enqueue(std::function<void()> aFunctor, const bool aSessionScoped = false) noexcept
    {
        if (!aFunctor)
            return false;

        const std::lock_guard lock(m_mutex);
        if (m_closed.load(std::memory_order_acquire))
            return false;

        const uint64_t cSession = m_sessionGeneration.load(std::memory_order_acquire);
        m_tasks.push_back(Task{cSession, aSessionScoped, std::move(aFunctor)});
        return true;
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

    DrainResult Drain() noexcept
    {
        std::deque<Task> batch;
        {
            const std::lock_guard lock(m_mutex);
            if (m_closed.load(std::memory_order_acquire) || m_tasks.empty())
                return {};
            m_tasks.swap(batch);
        }

        DrainResult result{};
        for (auto& task : batch)
        {
            if (m_closed.load(std::memory_order_acquire))
            {
                ++result.Cancelled;
                continue;
            }

            if (task.SessionScoped && task.SessionGeneration != m_sessionGeneration.load(std::memory_order_acquire))
            {
                ++result.Cancelled;
                continue;
            }

            task.Functor();
            ++result.Executed;
        }
        return result;
    }

    [[nodiscard]] uint64_t GetSessionGeneration() const noexcept { return m_sessionGeneration.load(std::memory_order_acquire); }
    [[nodiscard]] bool IsClosed() const noexcept { return m_closed.load(std::memory_order_acquire); }

private:
    struct Task
    {
        uint64_t SessionGeneration{};
        bool SessionScoped{false};
        std::function<void()> Functor;
    };

    mutable std::mutex m_mutex;
    std::deque<Task> m_tasks;
    std::atomic<uint64_t> m_sessionGeneration{1};
    std::atomic<bool> m_closed{false};
};
