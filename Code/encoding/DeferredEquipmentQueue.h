#pragma once

#include <cstddef>
#include <cstdint>
#include <algorithm>

/**
 * Bounded, coalescing queue for equipment changes that arrive before an actor's 3D is ready (STAB-030/032).
 *
 * Equipment is PERSISTENT state, so a full queue must never silently drop the oldest change. A later change of the same
 * item in the same slot (equip, unequip, spell, shout) fully supersedes the earlier one, so the earlier one is replaced
 * (last writer wins) and the queue is bounded by the number of DISTINCT (item, slot, kind) keys, not by message count.
 * Only when more distinct keys than the limit are pending does the queue report Overflow: the caller must then drop the
 * queue and obtain an authoritative snapshot instead of pretending nothing was lost.
 *
 * Header-only and engine independent so the policy is unit-tested offline (TPTests, [equipment.queue]).
 */
namespace DeferredEquipmentQueue
{
enum class PushResult : uint8_t
{
    Queued,    // a new key was appended
    Coalesced, // replaced an earlier change of the same key (kept in arrival order, at the back)
    Overflow,  // more distinct keys than allowed; the queue was cleared and the caller must resynchronise
};

template <typename TVector, typename TMessage> inline PushResult Push(TVector& aQueue, const TMessage& aMessage, const size_t aMaxDistinct) noexcept
{
    const auto sameKey = [&aMessage](const TMessage& aOther)
    {
        return aOther.ItemId == aMessage.ItemId && aOther.EquipSlotId == aMessage.EquipSlotId && aOther.IsSpell == aMessage.IsSpell && aOther.IsShout == aMessage.IsShout;
    };

    const auto it = std::find_if(aQueue.begin(), aQueue.end(), sameKey);
    if (it != aQueue.end())
    {
        aQueue.erase(it);
        aQueue.push_back(aMessage);
        return PushResult::Coalesced;
    }

    if (aQueue.size() >= aMaxDistinct)
    {
        aQueue.clear();
        return PushResult::Overflow;
    }

    aQueue.push_back(aMessage);
    return PushResult::Queued;
}
} // namespace DeferredEquipmentQueue
