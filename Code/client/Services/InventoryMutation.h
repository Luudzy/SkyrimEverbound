#pragma once

#include "../Events/InventoryChangeEvent.h"
#include "../Events/InventoryTransferEvent.h"
#include "../Components/InventoryBindingState.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>

struct RunnerService;

namespace InventoryMutation
{
class Tracker
{
    struct Form
    {
        std::atomic<uint32_t> InProgress{};
        uint64_t LatestOperation{};
        uint64_t UnsentOperation{};
    };

public:
    // How long a capture waits for an inventory replacement of the same form. A native caller can hold an engine lock
    // across the hook that the replacement also needs; after this bound the capture proceeds, and its newer stamp keeps
    // the replacement from being acknowledged.
    static constexpr std::chrono::milliseconds kDefaultFenceWait{250};

    explicit Tracker(std::chrono::milliseconds aFenceWait = kDefaultFenceWait) noexcept
        : m_fenceWait(aFenceWait)
    {
    }

    class Capture
    {
    public:
        Capture() = default;
        ~Capture()
        {
            if (m_pForm)
                m_pForm->InProgress.fetch_sub(1, std::memory_order_release);
            if (m_pUncapturedTracker)
                m_pUncapturedTracker->EndUncaptured(m_uncapturedForm);
        }
        Capture(const Capture&) = delete;
        Capture& operator=(const Capture&) = delete;

    private:
        friend class Tracker;
        std::shared_ptr<Form> m_pForm;
        // A native edit that carries no stamp (no ownership token, stale session, empty count) is still in flight
        // until this capture is destroyed after the native call; the form stays uncovered meanwhile.
        Tracker* m_pUncapturedTracker{};
        uint32_t m_uncapturedForm{};
    };

    // Durations are in microseconds; percentiles are the upper bound of a power-of-two bucket.
    struct FenceStats
    {
        uint64_t Holds{};
        uint64_t MaxHoldUs{};
        uint64_t P99HoldUs{};
        // Cumulative time the update thread held a fence (the native replacement runs inside it).
        uint64_t TotalHoldUs{};
        uint64_t Waits{};
        uint64_t MaxWaitUs{};
        uint64_t P99WaitUs{};
        // Cumulative time producer threads spent blocked on the fence; the update thread never waits on it.
        uint64_t TotalWaitUs{};
        uint64_t Timeouts{};
    };

    // Held by the update thread across one native inventory replacement and its receipt decision. While it is held, a
    // capture of the fenced form waits (bounded by the fence wait) before its native edit runs, so a local edit cannot
    // land between the coverage check and the replacement.
    class Fence
    {
    public:
        Fence() = default;
        ~Fence() { Release(); }
        Fence(Fence&& aRhs) noexcept
            : m_pTracker(std::exchange(aRhs.m_pTracker, nullptr))
        {
        }
        Fence(const Fence&) = delete;
        Fence& operator=(const Fence&) = delete;
        Fence& operator=(Fence&&) = delete;

        explicit operator bool() const noexcept { return m_pTracker != nullptr; }

        // True when an edit of the fenced form stopped waiting and may have overlapped the replacement.
        [[nodiscard]] bool Breached() const noexcept
        {
            if (!m_pTracker)
                return true;
            std::scoped_lock lock(m_pTracker->m_mutex);
            return m_pTracker->m_fenceBreached;
        }

        void Release() noexcept
        {
            if (!m_pTracker)
                return;
            {
                std::scoped_lock lock(m_pTracker->m_mutex);
                m_pTracker->m_fenceHeld = false;
                m_pTracker->m_holds.Record(std::chrono::steady_clock::now() - m_pTracker->m_fenceAcquiredAt);
            }
            m_pTracker->m_fenceReleased.notify_all();
            m_pTracker = nullptr;
        }

    private:
        friend class Tracker;
        Tracker* m_pTracker{};
    };

    // Succeeds only when Covers() holds for the same arguments and no other fence is held. Never waits.
    [[nodiscard]] Fence TryFence(uint64_t aSession, uint32_t aFormId, uint64_t aOperationId, uint64_t aBindingBirth) noexcept
    {
        std::scoped_lock lock(m_mutex);
        Fence fence;
        if (m_fenceHeld || !CoversLocked(aSession, aFormId, aOperationId, aBindingBirth))
            return fence;
        m_fenceHeld = true;
        m_fenceBreached = false;
        m_fencedForm = aFormId;
        m_fenceOwner = std::this_thread::get_id();
        m_fenceAcquiredAt = std::chrono::steady_clock::now();
        fence.m_pTracker = this;
        return fence;
    }

    // Called by inventory hooks before a native edit of aFormId that is not captured (no ownership token). Waits like
    // a capture, then keeps the form uncovered until aCapture is destroyed after the native call, so no replacement
    // can start while the edit runs.
    void AwaitFence(Capture& aCapture, uint32_t aFormId) noexcept
    {
        std::unique_lock lock(m_mutex);
        AwaitFenceLocked(lock, aFormId);
        MarkUncapturedLocked(aCapture, aFormId);
    }

    [[nodiscard]] FenceStats GetFenceStats() const noexcept
    {
        std::scoped_lock lock(m_mutex);
        FenceStats stats;
        stats.Holds = m_holds.Count;
        stats.MaxHoldUs = m_holds.MaxUs;
        stats.P99HoldUs = m_holds.Percentile(99);
        stats.TotalHoldUs = m_holds.TotalUs;
        stats.Waits = m_waits.Count;
        stats.MaxWaitUs = m_waits.MaxUs;
        stats.P99WaitUs = m_waits.Percentile(99);
        stats.TotalWaitUs = m_waits.TotalUs;
        stats.Timeouts = m_fenceTimeouts;
        return stats;
    }

    // Producers currently waiting on the fence (tests use it as a handshake).
    [[nodiscard]] uint32_t FenceWaiters() const noexcept
    {
        std::scoped_lock lock(m_mutex);
        return m_fenceWaiters;
    }

    template<class TEnqueue>
    void Begin(Capture& aCapture, uint64_t aSession, InventoryChangeEvent aEvent, TEnqueue&& aEnqueue) noexcept
    {
        std::unique_lock lock(m_mutex);
        AwaitFenceLocked(lock, aEvent.FormId);
        if (aSession < m_session || aEvent.Item.Count == 0)
        {
            // Not stamped, but the native edit still runs: keep it from overlapping a replacement.
            MarkUncapturedLocked(aCapture, aEvent.FormId);
            return;
        }
        if (aSession != m_session)
        {
            m_session = aSession;
            m_forms.clear();
            m_evictedOperation = 0;
            m_evictedUnsentOperation = 0;
            m_overflowed = false;
        }

        auto it = m_forms.find(aEvent.FormId);
        if (it == m_forms.end())
        {
            if (m_forms.size() == 1024)
            {
                const auto oldest = std::find_if(m_forms.begin(), m_forms.end(), [](const auto& acEntry)
                {
                    return acEntry.second->InProgress.load(std::memory_order_acquire) == 0;
                });
                if (oldest == m_forms.end())
                {
                    // Preserve native behavior and block snapshots for untracked forms in this session.
                    m_overflowed = true;
                }
                else
                {
                    m_evictedOperation = std::max(m_evictedOperation, oldest->second->LatestOperation);
                    m_evictedUnsentOperation = std::max(m_evictedUnsentOperation, oldest->second->UnsentOperation);
                    m_forms.erase(oldest);
                }
            }
            if (m_forms.size() < 1024)
                it = m_forms.emplace(aEvent.FormId, std::make_shared<Form>()).first;
        }

        aEvent.OperationId = NextStamp();
        if (it != m_forms.end())
        {
            aCapture.m_pForm = it->second;
            aCapture.m_pForm->LatestOperation = aEvent.OperationId;
            aCapture.m_pForm->InProgress.fetch_add(1, std::memory_order_relaxed);
        }

        // Keep stamp allocation and FIFO admission in the same critical section.
        const uint64_t cOperation = aEvent.OperationId;
        if (!aEnqueue(std::move(aEvent)) && aCapture.m_pForm)
            aCapture.m_pForm->UnsentOperation = cOperation;
    }

    template<class TEnqueue>
    void BeginTransfer(Capture& aSrcCapture, Capture& aDstCapture, uint64_t aSession, InventoryTransferEvent aEvent, TEnqueue&& aEnqueue) noexcept
    {
        std::unique_lock lock(m_mutex);
        const uint32_t cFirst = std::min(aEvent.SourceFormId, aEvent.DestFormId);
        const uint32_t cSecond = std::max(aEvent.SourceFormId, aEvent.DestFormId);
        AwaitFenceLocked(lock, cFirst);
        if (cSecond != cFirst)
            AwaitFenceLocked(lock, cSecond);

        if (aSession < m_session || aEvent.Quantity == 0)
        {
            MarkUncapturedLocked(aSrcCapture, aEvent.SourceFormId);
            MarkUncapturedLocked(aDstCapture, aEvent.DestFormId);
            return;
        }
        if (aSession != m_session)
        {
            m_session = aSession;
            m_forms.clear();
            m_evictedOperation = 0;
            m_evictedUnsentOperation = 0;
            m_overflowed = false;
        }

        const auto ensureForm = [this](uint32_t aFormId) -> std::shared_ptr<Form>
        {
            auto it = m_forms.find(aFormId);
            if (it == m_forms.end())
            {
                if (m_forms.size() == 1024)
                {
                    const auto oldest = std::find_if(m_forms.begin(), m_forms.end(), [](const auto& acEntry)
                    {
                        return acEntry.second->InProgress.load(std::memory_order_acquire) == 0;
                    });
                    if (oldest == m_forms.end())
                    {
                        m_overflowed = true;
                    }
                    else
                    {
                        m_evictedOperation = std::max(m_evictedOperation, oldest->second->LatestOperation);
                        m_evictedUnsentOperation = std::max(m_evictedUnsentOperation, oldest->second->UnsentOperation);
                        m_forms.erase(oldest);
                    }
                }
                if (m_forms.size() < 1024)
                    it = m_forms.emplace(aFormId, std::make_shared<Form>()).first;
            }
            return it != m_forms.end() ? it->second : nullptr;
        };

        aEvent.OperationId = NextStamp();
        const uint64_t cOperation = aEvent.OperationId;
        if (auto pSrc = ensureForm(aEvent.SourceFormId))
        {
            aSrcCapture.m_pForm = pSrc;
            pSrc->LatestOperation = cOperation;
            pSrc->InProgress.fetch_add(1, std::memory_order_relaxed);
        }
        if (auto pDst = ensureForm(aEvent.DestFormId))
        {
            aDstCapture.m_pForm = pDst;
            pDst->LatestOperation = cOperation;
            pDst->InProgress.fetch_add(1, std::memory_order_relaxed);
        }

        if (!aEnqueue(std::move(aEvent)))
        {
            if (aSrcCapture.m_pForm)
                aSrcCapture.m_pForm->UnsentOperation = cOperation;
            if (aDstCapture.m_pForm)
                aDstCapture.m_pForm->UnsentOperation = cOperation;
        }
    }

    [[nodiscard]] bool Covers(uint64_t aSession, uint32_t aFormId, uint64_t aOperationId, uint64_t aBindingBirth = 0) const noexcept
    {
        std::scoped_lock lock(m_mutex);
        return CoversLocked(aSession, aFormId, aOperationId, aBindingBirth);
    }

private:
    struct DurationHistogram
    {
        // Bucket i counts durations below 2^i microseconds (the last bucket is open-ended).
        std::array<uint64_t, 32> Buckets{};
        uint64_t Count{};
        uint64_t MaxUs{};
        uint64_t TotalUs{};

        void Record(std::chrono::steady_clock::duration aDuration) noexcept
        {
            const auto cMicros = std::chrono::duration_cast<std::chrono::microseconds>(aDuration).count();
            const uint64_t cUs = cMicros > 0 ? static_cast<uint64_t>(cMicros) : 0;
            size_t bucket = 0;
            while (bucket + 1 < Buckets.size() && (uint64_t{1} << bucket) <= cUs)
                ++bucket;
            ++Buckets[bucket];
            ++Count;
            MaxUs = std::max(MaxUs, cUs);
            TotalUs += cUs;
        }

        [[nodiscard]] uint64_t Percentile(uint32_t aPercent) const noexcept
        {
            if (Count == 0)
                return 0;
            const uint64_t cRank = (Count * aPercent + 99) / 100;
            uint64_t seen = 0;
            for (size_t i = 0; i < Buckets.size(); ++i)
            {
                seen += Buckets[i];
                if (seen >= cRank)
                    return std::min(MaxUs, uint64_t{1} << i);
            }
            return MaxUs;
        }
    };

    void AwaitFenceLocked(std::unique_lock<std::mutex>& aLock, uint32_t aFormId) noexcept
    {
        if (!m_fenceHeld || m_fencedForm != aFormId || m_fenceOwner == std::this_thread::get_id())
            return;
        const auto cStart = std::chrono::steady_clock::now();
        ++m_fenceWaiters;
        const bool cReleased =
            m_fenceReleased.wait_for(aLock, m_fenceWait, [this, aFormId] { return !m_fenceHeld || m_fencedForm != aFormId; });
        --m_fenceWaiters;
        m_waits.Record(std::chrono::steady_clock::now() - cStart);
        if (!cReleased)
        {
            ++m_fenceTimeouts;
            m_fenceBreached = true;
        }
    }

    void MarkUncapturedLocked(Capture& aCapture, uint32_t aFormId) noexcept
    {
        if (aCapture.m_pForm || aCapture.m_pUncapturedTracker)
            return;
        ++m_uncaptured[aFormId];
        aCapture.m_pUncapturedTracker = this;
        aCapture.m_uncapturedForm = aFormId;
    }

    void EndUncaptured(uint32_t aFormId) noexcept
    {
        std::scoped_lock lock(m_mutex);
        const auto it = m_uncaptured.find(aFormId);
        if (it != m_uncaptured.end() && --it->second == 0)
            m_uncaptured.erase(it);
    }

    [[nodiscard]] bool CoversLocked(uint64_t aSession, uint32_t aFormId, uint64_t aOperationId, uint64_t aBindingBirth) const noexcept
    {
        // An unstamped native edit of this form is running: nothing can be acknowledged or replaced until it ends.
        if (m_uncaptured.find(aFormId) != m_uncaptured.end())
            return false;
        if (aSession < m_session)
            return false;
        if (aSession > m_session)
            return true;
        if (m_overflowed || m_evictedUnsentOperation > aBindingBirth)
            return false;
        const auto it = m_forms.find(aFormId);
        if (it == m_forms.end())
            return m_evictedOperation <= aOperationId;
        return it->second->InProgress.load(std::memory_order_acquire) == 0 &&
            it->second->LatestOperation <= aOperationId && it->second->UnsentOperation <= aBindingBirth;
    }

    mutable std::mutex m_mutex;
    std::condition_variable m_fenceReleased;
    std::unordered_map<uint32_t, std::shared_ptr<Form>> m_forms;
    uint64_t m_session{};
    uint64_t m_evictedOperation{};
    uint64_t m_evictedUnsentOperation{};
    bool m_overflowed{};
    std::unordered_map<uint32_t, uint32_t> m_uncaptured;
    bool m_fenceHeld{};
    bool m_fenceBreached{};
    uint32_t m_fencedForm{};
    uint32_t m_fenceWaiters{};
    std::thread::id m_fenceOwner{};
    std::chrono::steady_clock::time_point m_fenceAcquiredAt{};
    uint64_t m_fenceTimeouts{};
    DurationHistogram m_holds;
    DurationHistogram m_waits;
    std::chrono::milliseconds m_fenceWait;
};

// Engine worker threads can still run inventory hooks while the CRT tears down statics; the tracker is therefore never
// destroyed.
inline Tracker& g_tracker = *new Tracker();

void Queue(Tracker::Capture& aCapture, RunnerService& aRunner, uint64_t aSession, InventoryChangeEvent aEvent) noexcept;
void QueueTransfer(Tracker::Capture& aSrcCapture, Tracker::Capture& aDstCapture, RunnerService& aRunner, uint64_t aSession, InventoryTransferEvent aEvent) noexcept;
} // namespace InventoryMutation
