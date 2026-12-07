#pragma once

#include <atomic>
#include <cstdint>

namespace InventoryMutation
{
inline uint64_t NextStamp() noexcept
{
    static std::atomic<uint64_t> s_next{1};
    return s_next.fetch_add(1, std::memory_order_relaxed);
}
}

struct InventoryBindingState
{
    uint64_t CreatedAt{InventoryMutation::NextStamp()};
    uint64_t LastSentOperation{};
    uint64_t LastAppliedCorrection{};
    uint64_t LastAppliedCorrectionRevision{};
    // Requests of this binding waiting in the ordered outbox behind a transport refusal. The server has not seen
    // them, so no server state may replace this inventory until they are admitted.
    uint32_t QueuedOperations{};
    // A request of this binding was lost (outbox overflow or session end). Sticky until the binding is recreated by a
    // new assignment or spawn, which re-baselines the inventory; corrections and recovery stay off until then.
    bool SendFailed{};

    [[nodiscard]] bool HasUnsentOperations() const noexcept { return SendFailed || QueuedOperations != 0; }

    [[nodiscard]] bool CanApply(uint64_t aOperationId) const noexcept
    {
        return aOperationId != 0 && LastSentOperation == aOperationId && !HasUnsentOperations();
    }
};
