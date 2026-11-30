// STAB-030/032: bounded, coalescing queue for equipment received before an actor's 3D is ready.
#include <TiltedCore/Stl.hpp>
#include <TiltedCore/Allocator.hpp>
#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/Serialization.hpp>

#include <catch2/catch.hpp>

#include <DeferredEquipmentQueue.h>
#include <Messages/NotifyEquipmentChanges.h>

using namespace TiltedPhoques;
using DeferredEquipmentQueue::PushResult;

namespace
{
NotifyEquipmentChanges Change(uint32_t aItem, uint32_t aSlot, bool aUnequip, uint32_t aEpoch = 2)
{
    NotifyEquipmentChanges message;
    message.ServerId = 0x300046;
    message.OwnershipEpoch = aEpoch;
    message.ItemId = GameId{0, aItem};
    message.EquipSlotId = GameId{0, aSlot};
    message.Count = 1;
    message.Unequip = aUnequip;
    return message;
}
} // namespace

TEST_CASE("equipment queue: a later change of the same item and slot replaces the earlier one", "[equipment.queue]")
{
    Vector<NotifyEquipmentChanges> queue;
    CHECK(DeferredEquipmentQueue::Push(queue, Change(0x214E0, 0x13F42, false), 64) == PushResult::Queued);
    CHECK(DeferredEquipmentQueue::Push(queue, Change(0x1D4EC, 0x13F43, false), 64) == PushResult::Queued);
    CHECK(DeferredEquipmentQueue::Push(queue, Change(0x214E0, 0x13F42, true), 64) == PushResult::Coalesced);

    REQUIRE(queue.size() == 2);
    // The unequip of the first item is now the last pending operation for that key and keeps arrival order (at the back).
    CHECK(queue.back().ItemId == GameId{0, 0x214E0});
    CHECK(queue.back().Unequip);
    CHECK(queue.front().ItemId == GameId{0, 0x1D4EC});
}

TEST_CASE("equipment queue: a duplicated message is idempotent", "[equipment.queue]")
{
    Vector<NotifyEquipmentChanges> queue;
    for (int i = 0; i < 10; ++i)
        (void)DeferredEquipmentQueue::Push(queue, Change(0x214E0, 0x13F42, false), 64);
    CHECK(queue.size() == 1);
}

TEST_CASE("equipment queue: repeated equip and unequip never grow past the number of distinct keys", "[equipment.queue]")
{
    Vector<NotifyEquipmentChanges> queue;
    for (uint32_t round = 0; round < 1000; ++round)
        (void)DeferredEquipmentQueue::Push(queue, Change(0x214E0 + (round % 5), 0x13F42, (round % 2) != 0), 64);
    CHECK(queue.size() <= 5);
}

TEST_CASE("equipment queue: more distinct changes than the limit overflow and clear instead of dropping the oldest", "[equipment.queue]")
{
    Vector<NotifyEquipmentChanges> queue;
    for (uint32_t i = 0; i < 64; ++i)
        CHECK(DeferredEquipmentQueue::Push(queue, Change(0x1000 + i, 0x13F42, false), 64) == PushResult::Queued);
    REQUIRE(queue.size() == 64);

    // The 65th distinct key does not silently evict the first one: the caller is told to resynchronise.
    CHECK(DeferredEquipmentQueue::Push(queue, Change(0x2000, 0x13F42, false), 64) == PushResult::Overflow);
    CHECK(queue.empty());
}

TEST_CASE("equipment queue: a coalescing change at the limit does not overflow", "[equipment.queue]")
{
    Vector<NotifyEquipmentChanges> queue;
    for (uint32_t i = 0; i < 64; ++i)
        (void)DeferredEquipmentQueue::Push(queue, Change(0x1000 + i, 0x13F42, false), 64);
    CHECK(DeferredEquipmentQueue::Push(queue, Change(0x1000, 0x13F42, true), 64) == PushResult::Coalesced);
    CHECK(queue.size() == 64);
}

TEST_CASE("equipment queue: spells, shouts and items with the same id are different keys", "[equipment.queue]")
{
    Vector<NotifyEquipmentChanges> queue;
    NotifyEquipmentChanges item = Change(0x5000, 0x13F42, false);
    NotifyEquipmentChanges spell = item;
    spell.IsSpell = true;
    NotifyEquipmentChanges shout = item;
    shout.IsShout = true;
    CHECK(DeferredEquipmentQueue::Push(queue, item, 64) == PushResult::Queued);
    CHECK(DeferredEquipmentQueue::Push(queue, spell, 64) == PushResult::Queued);
    CHECK(DeferredEquipmentQueue::Push(queue, shout, 64) == PushResult::Queued);
    CHECK(queue.size() == 3);
}
