#pragma once

#include <Messages/InventoryTransfer.h>
#include <chrono>
#include <deque>
#include <optional>

// A client has one unresolved paired transfer at a time. Its immutable outcome
// survives a local send refusal and repeated requests for the connection lifetime.
class InventoryTransferSession
{
public:
    using Clock = std::chrono::steady_clock;
    static constexpr size_t kObservationCapacity = 16;
    static constexpr auto kObservationRetention = std::chrono::seconds(45);

    [[nodiscard]] bool HasObservationCapacity() const noexcept
    {
        return m_observations.size() < kObservationCapacity;
    }

    void QueueObservation(NotifyInventoryTransferObservation&& aMessage, Clock::time_point aNow)
    {
        m_observations.push_back({std::move(aMessage), aNow + kObservationRetention});
    }

    // Send at most one observation per update per player. A local transport refusal
    // keeps the head eligible until reconnect is needed to obtain a fresh snapshot.
    template<class TSend>
    [[nodiscard]] bool PublishObservation(Clock::time_point aNow, TSend&& aSend)
    {
        if (m_observations.empty())
            return true;
        if (aNow >= m_observations.front().Deadline)
            return false;
        if (aSend(m_observations.front().Message))
            m_observations.pop_front();
        return true;
    }

    [[nodiscard]] bool HasOutcome(uint64_t aOperationId) const noexcept
    {
        return m_outcome && m_outcome->Request.Transfer.OperationId == aOperationId;
    }

    [[nodiscard]] const NotifyInventoryTransferResult* Find(const RequestInventoryTransfer& acRequest) const noexcept
    {
        if (!HasOutcome(acRequest.Transfer.OperationId))
            return nullptr;

        if (!m_outcome->Request.SameIntent(acRequest))
            return nullptr;

        return &m_outcome->Response;
    }

    [[nodiscard]] bool IsAwaitingApplication() const noexcept
    {
        return m_outcome && !m_outcome->Applied;
    }

    [[nodiscard]] bool MarkApplied(const InventoryTransfer::Identity& acTransfer) noexcept
    {
        if (!m_outcome || m_outcome->Response.Transfer != acTransfer)
            return false;

        m_outcome->Applied = true;
        return true;
    }

    void Store(RequestInventoryTransfer&& aRequest, const NotifyInventoryTransferResult& acResponse) noexcept
    {
        m_outcome.emplace(Outcome{std::move(aRequest), acResponse});
    }

private:
    struct Outcome
    {
        RequestInventoryTransfer Request;
        NotifyInventoryTransferResult Response;
        bool Applied{};
    };

    struct Observation
    {
        NotifyInventoryTransferObservation Message;
        Clock::time_point Deadline;
    };

    std::optional<Outcome> m_outcome;
    std::deque<Observation> m_observations;
};
