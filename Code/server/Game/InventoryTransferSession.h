#pragma once

#include <Messages/InventoryTransfer.h>
#include <optional>

// A client has one unresolved paired transfer at a time. Its immutable outcome
// survives a local send refusal and repeated requests for the connection lifetime.
class InventoryTransferSession
{
public:
    [[nodiscard]] bool HasOutcome(uint64_t aOperationId) const noexcept
    {
        return m_outcome && m_outcome->Request.Transfer.OperationId == aOperationId;
    }

    [[nodiscard]] const NotifyInventoryTransferResult* Find(const RequestInventoryTransfer& acRequest) const noexcept
    {
        if (!HasOutcome(acRequest.Transfer.OperationId))
            return nullptr;

        const auto& request = m_outcome->Request;
        if (request.Transfer != acRequest.Transfer || request.Quantity != acRequest.Quantity ||
            !request.Stack.CanBeMerged(acRequest.Stack))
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

    std::optional<Outcome> m_outcome;
};
