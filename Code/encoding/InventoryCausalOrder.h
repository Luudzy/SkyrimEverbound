#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>

namespace InventoryCausalOrder
{
enum class ChangeAdmission
{
    Send,
    // Captured before the binding it targets was created (a stale binding or an older session).
    Stale,
    // No operation id: the producer bypassed InventoryMutation. An invariant violation, never sent.
    Unstamped
};

// Decides whether a local inventory change may be sent for a binding born at aBindingBirth.
[[nodiscard]] constexpr ChangeAdmission AdmitLocalChange(uint64_t aOperationId, uint64_t aBindingBirth) noexcept
{
    if (aOperationId == 0)
        return ChangeAdmission::Unstamped;
    return aOperationId <= aBindingBirth ? ChangeAdmission::Stale : ChangeAdmission::Send;
}

// Client side. The server keeps one inventory operation high-water mark per player (Player::RegisterOperation rejects
// any id at or below the last accepted one), so a request the transport refused can only be resent while no later
// request has been admitted. Once a send is refused, every later inventory request queues behind it and the queue
// drains in operation order. A request leaves the queue only once the transport admitted it, so nothing is sent twice;
// the server's high-water mark rejects a duplicate anyway.
template<class TRequest, class TBinding>
class OrderedOutbox
{
public:
    static constexpr size_t kCapacity = 256;

    enum class Submission
    {
        Sent,
        Queued,
        // The queue is full: the request is lost and its binding must stop acknowledging corrections.
        Overflow
    };

    struct Entry
    {
        TRequest Request;
        TBinding Binding;
    };

    enum class SendDisposition
    {
        Admitted,
        RetryLater,
        Unrepresentable
    };

    // aSend(const TRequest&) returns true when the transport admitted the request.
    template<class TSend>
    Submission Submit(TRequest aRequest, TBinding aBinding, TSend&& aSend)
    {
        if (m_entries.empty() && aSend(static_cast<const TRequest&>(aRequest)))
            return Submission::Sent;
        if (m_entries.size() >= kCapacity)
            return Submission::Overflow;
        m_entries.push_back({std::move(aRequest), std::move(aBinding)});
        return Submission::Queued;
    }

    // Always appends to the tail without attempting an immediate send (used when a paired transfer
    // or cross-session recovery holds the causal head).
    Submission Enqueue(TRequest aRequest, TBinding aBinding)
    {
        if (m_entries.size() >= kCapacity)
            return Submission::Overflow;
        m_entries.push_back({std::move(aRequest), std::move(aBinding)});
        return Submission::Queued;
    }

    // Sends queued requests in order, stopping on transient transport refusal (RetryLater),
    // discarding replaced bindings, and unblocking permanently unrepresentable heads (Astra I3)
    // via aUnrepresentable so unrelated targets are never wedged up to kCapacity.
    template<class TValid, class TSend, class TAdmitted, class TDiscarded, class TUnrepresentable>
    size_t FlushWithDisposition(TValid&& aValid, TSend&& aSend, TAdmitted&& aAdmitted, TDiscarded&& aDiscarded,
                                TUnrepresentable&& aUnrepresentable)
    {
        size_t sent = 0;
        while (!m_entries.empty())
        {
            Entry& front = m_entries.front();
            if (!aValid(static_cast<const TBinding&>(front.Binding)))
            {
                aDiscarded(static_cast<const Entry&>(front));
                m_entries.pop_front();
                continue;
            }
            const SendDisposition cDisposition = aSend(static_cast<const TRequest&>(front.Request));
            if (cDisposition == SendDisposition::RetryLater)
                break;
            if (cDisposition == SendDisposition::Unrepresentable)
            {
                aUnrepresentable(static_cast<const Entry&>(front));
                m_entries.pop_front();
                continue;
            }
            aAdmitted(static_cast<const Entry&>(front));
            m_entries.pop_front();
            ++sent;
        }
        return sent;
    }

    // Sends queued requests in order and stops at the first refusal. aValid(const TBinding&) false discards an entry
    // whose binding was replaced (the server would reject its epoch); later entries still go.
    template<class TValid, class TSend, class TAdmitted, class TDiscarded>
    size_t Flush(TValid&& aValid, TSend&& aSend, TAdmitted&& aAdmitted, TDiscarded&& aDiscarded)
    {
        return FlushWithDisposition(
            std::forward<TValid>(aValid),
            [&aSend](const TRequest& acRequest)
            {
                return aSend(acRequest) ? SendDisposition::Admitted : SendDisposition::RetryLater;
            },
            std::forward<TAdmitted>(aAdmitted), std::forward<TDiscarded>(aDiscarded),
            [](const Entry&) {});
    }

    // The session ended: queued requests can no longer be delivered.
    template<class TDiscarded>
    void Clear(TDiscarded&& aDiscarded)
    {
        for (const Entry& entry : m_entries)
            aDiscarded(entry);
        m_entries.clear();
    }

    [[nodiscard]] const std::deque<Entry>& Entries() const noexcept { return m_entries; }
    [[nodiscard]] bool Empty() const noexcept { return m_entries.empty(); }
    [[nodiscard]] size_t Size() const noexcept { return m_entries.size(); }

private:
    std::deque<Entry> m_entries;
};

struct Target
{
    uint32_t ServerId{};
    uint32_t Epoch{};

    bool operator==(const Target&) const noexcept = default;
};

// Owned by the authenticated Player. A reliable transport send does not prove native application.
class PendingCorrections
{
public:
    using Clock = std::chrono::steady_clock;
    static constexpr size_t kCapacity = 32;
    static constexpr uint8_t kMaxAttempts = 4;
    static constexpr auto kRetention = std::chrono::seconds(45);
    static constexpr auto kSendInterval = std::chrono::milliseconds(250);
    // Space retries so a temporarily unready client can apply a correction. A full round takes eight seconds.
    static constexpr auto kRetryInterval = std::chrono::seconds(8);

    enum class DropReason
    {
        Expired,
        Reclaimed
    };

    template<class TInventory>
    struct Resolution
    {
        static Resolution Missing() noexcept { return {}; }
        static Resolution TemporarilyUnavailable() noexcept { return {nullptr, true}; }
        static Resolution Ready(const TInventory& acInventory) noexcept { return {&acInventory, false}; }

        const TInventory* Inventory{};
        bool Retain{};
    };

    struct Entry
    {
        Target Binding;
        uint64_t OperationId{};
        uint8_t Attempts{};
        Clock::time_point Expires;
        Clock::time_point NextAttempt;
        uint64_t LastAdmittedRevision{};
    };

    template<class TDrop>
    bool Track(Target aBinding, uint64_t aOperationId, bool aClamped, Clock::time_point aNow, TDrop&& aDrop) noexcept
    {
        PruneExpired(aNow, aDrop);
        const auto it = Find(aBinding);
        if (it != m_entries.end())
        {
            // Only a newly accepted operation can start a fresh attempt budget.
            if (aOperationId > it->OperationId)
            {
                it->OperationId = aOperationId;
                it->Attempts = 0;
                it->LastAdmittedRevision = 0;
                it->Expires = aNow + kRetention;
                it->NextAttempt = aNow;
            }
            return true;
        }
        if (!aClamped)
            return true;
        if (m_entries.size() == kCapacity)
        {
            const auto exhausted = std::find_if(m_entries.begin(), m_entries.end(),
                                               [](const Entry& acEntry) { return acEntry.Attempts == kMaxAttempts; });
            if (exhausted == m_entries.end())
                return false;
            aDrop(*exhausted, DropReason::Reclaimed);
            m_entries.erase(exhausted);
        }
        m_entries.push_back({aBinding, aOperationId, 0, aNow + kRetention, aNow});
        return true;
    }

    void Confirm(Target aBinding, uint64_t aOperationId, uint64_t aRevision = 0) noexcept
    {
        const auto it = Find(aBinding);
        if (it != m_entries.end() && it->Attempts != 0 && it->OperationId == aOperationId &&
            (aRevision == 0 || aRevision == it->LastAdmittedRevision))
            m_entries.erase(it);
    }

    template<class TResolve, class TSend, class TDrop>
    void Update(Clock::time_point aNow, TResolve&& aResolve, TSend&& aSend, TDrop&& aDrop) noexcept
    {
        PruneExpired(aNow, aDrop);
        if (aNow < m_nextSend)
            return;
        for (auto it = m_entries.begin(); it != m_entries.end();)
        {
            if (it->Attempts == kMaxAttempts || aNow < it->NextAttempt)
            {
                ++it;
                continue;
            }
            const auto resolution = aResolve(it->Binding);
            if (!resolution.Inventory)
            {
                if (resolution.Retain)
                    ++it;
                else
                    it = m_entries.erase(it);
                continue;
            }

            auto entry = *it;
            m_entries.erase(it);
            entry.NextAttempt = aNow + kRetryInterval;
            // The sender returns the admitted snapshot revision, or zero for a local refusal.
            const uint64_t cRevision = aSend(entry, *resolution.Inventory);
            const bool cSubmitted = cRevision != 0;
            if (cSubmitted)
            {
                ++entry.Attempts;
                entry.LastAdmittedRevision = cRevision;
            }
            if (entry.OperationId != 0 || !cSubmitted)
                m_entries.push_back(entry);
            m_nextSend = aNow + kSendInterval;
            return;
        }
    }

private:
    template<class TDrop>
    void PruneExpired(Clock::time_point aNow, TDrop& aDrop) noexcept
    {
        std::erase_if(m_entries, [&](const Entry& acEntry)
        {
            if (aNow < acEntry.Expires)
                return false;
            aDrop(acEntry, DropReason::Expired);
            return true;
        });
    }

    std::deque<Entry>::iterator Find(Target aBinding) noexcept
    {
        return std::find_if(m_entries.begin(), m_entries.end(),
                            [aBinding](const Entry& acEntry) { return acEntry.Binding == aBinding; });
    }

    std::deque<Entry> m_entries;
    Clock::time_point m_nextSend{};
};
} // namespace InventoryCausalOrder
