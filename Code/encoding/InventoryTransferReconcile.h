#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

#include <Structs/Inventory.h>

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

// Cross-session recovery runs after CharacterService::OnConnected already uploaded the pre-compensation
// local player inventory to the new server session, so any non-zero local compensation delta MUST also
// be synchronized to the new server session to avoid permanent client/server divergence (ADR17-F1).
[[nodiscard]] constexpr bool ShouldSyncPlayerCompensationToNewSession(
    bool aIsCrossSessionRecovery, int32_t aPlayerCompensationDelta) noexcept
{
    return aIsCrossSessionRecovery && aPlayerCompensationDelta != 0;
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

// Accumulates nested AddObjectToContainer observations during a batch RemoveItem (apExtraList == nullptr)
// without collapsing heterogeneous stacks (e.g. plain + enchanted) into a single homogeneous transfer (ADR17-F4).
inline void RecordNestedTransferBucket(std::vector<Inventory::Entry>& aBuckets, const Inventory::Entry& acObserved)
{
    if (acObserved.Count <= 0)
        return;
    for (auto& existing : aBuckets)
    {
        if (existing.CanBeMerged(acObserved))
        {
            const int64_t cSum = static_cast<int64_t>(existing.Count) + static_cast<int64_t>(acObserved.Count);
            existing.Count = static_cast<int32_t>(std::min<int64_t>(cSum, std::numeric_limits<int32_t>::max()));
            return;
        }
    }
    aBuckets.push_back(acObserved);
}
} // namespace InventoryTransferReconcile
