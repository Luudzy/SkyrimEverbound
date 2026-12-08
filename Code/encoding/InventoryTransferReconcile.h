#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>

namespace InventoryTransferReconcile
{
// Computes the additive compensation delta to apply to the local player's own inventory
// when a paired transfer's authoritative granted quantity is less than what was captured locally.
// Applying a delta (rather than a full snapshot replace) preserves subsequent local mutations
// (pickups, potion consumption, equipment changes, queued transfers).
[[nodiscard]] constexpr int32_t ComputePlayerCompensationDelta(
    uint32_t aCapturedQuantity, uint32_t aAppliedQuantity, bool aIsWithdraw) noexcept
{
    if (aAppliedQuantity >= aCapturedQuantity)
        return 0;
    const uint32_t cDeficit = aCapturedQuantity - aAppliedQuantity;
    const uint32_t cClamped = std::min<uint32_t>(cDeficit, static_cast<uint32_t>(std::numeric_limits<int32_t>::max()));
    const int32_t cMagnitude = static_cast<int32_t>(cClamped);
    // Denied withdraw means player received cMagnitude extra units optimistically -> remove them (-).
    // Denied deposit means player lost cMagnitude units optimistically -> restore them (+).
    return aIsWithdraw ? -cMagnitude : cMagnitude;
}

// Computes the exact delta needed on a shared endpoint (chest or corpse) so its local stack count
// converges to (authoritativeCount + pendingLocalDelta), never blindly reverting concurrent peers'
// effects and never clobbering still-queued subsequent local mutations.
[[nodiscard]] constexpr int32_t ComputeSharedReconciliationDelta(
    int64_t aCurrentLocalCount, uint32_t aAuthoritativeCount, int64_t aPendingLocalDelta) noexcept
{
    const int64_t cExpected = std::max<int64_t>(0, static_cast<int64_t>(aAuthoritativeCount) + aPendingLocalDelta);
    const int64_t cDelta = cExpected - std::max<int64_t>(0, aCurrentLocalCount);
    const int64_t cMin = -static_cast<int64_t>(std::numeric_limits<int32_t>::max());
    const int64_t cMax = static_cast<int64_t>(std::numeric_limits<int32_t>::max());
    return static_cast<int32_t>(std::clamp(cDelta, cMin, cMax));
}
} // namespace InventoryTransferReconcile
