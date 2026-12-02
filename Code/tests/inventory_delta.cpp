// STAB-032: the client folds inventory deltas that arrive before an actor's 3D is ready into the pending spawn
// snapshot (WaitingFor3D). These checks pin the fold semantics (Inventory::AddOrRemoveEntry) and the copy of the
// queued equipment messages, offline, without the game.
#include <TiltedCore/Stl.hpp>
#include <TiltedCore/Allocator.hpp>
#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/Serialization.hpp>

#include <catch2/catch.hpp>

#include <limits>

#include <Structs/Inventory.h>
#include <Messages/NotifyEquipmentChanges.h>

using namespace TiltedPhoques;

namespace
{
Inventory::Entry MakeEntry(uint32_t aBaseId, int32_t aCount, bool aWorn = false)
{
    Inventory::Entry entry{};
    entry.BaseId = GameId{0, aBaseId};
    entry.Count = aCount;
    entry.ExtraWorn = aWorn;
    return entry;
}

int32_t CountOf(const Inventory& aInventory, uint32_t aBaseId)
{
    int32_t total = 0;
    for (const auto& entry : aInventory.Entries)
    {
        if (entry.BaseId == GameId{0, aBaseId})
            total += entry.Count;
    }
    return total;
}
} // namespace

TEST_CASE("inventory.delta.fold: removal of the only weapon empties the stack", "[inventory.delta]")
{
    Inventory snapshot;
    snapshot.AddOrRemoveEntry(MakeEntry(0x1000, 1));
    snapshot.AddOrRemoveEntry(MakeEntry(0x1000, -1));
    REQUIRE(CountOf(snapshot, 0x1000) == 0);
    REQUIRE(snapshot.Entries.empty());
}

TEST_CASE("inventory.delta.fold: later additions stack and are not lost to the snapshot", "[inventory.delta]")
{
    Inventory snapshot;
    snapshot.AddOrRemoveEntry(MakeEntry(0x2000, 2));
    snapshot.AddOrRemoveEntry(MakeEntry(0x2000, 3));
    snapshot.AddOrRemoveEntry(MakeEntry(0x3000, 1));
    REQUIRE(CountOf(snapshot, 0x2000) == 5);
    REQUIRE(CountOf(snapshot, 0x3000) == 1);
}

TEST_CASE("inventory.delta.fold: conservation across an add and a remove of the same stack", "[inventory.delta]")
{
    Inventory snapshot;
    snapshot.AddOrRemoveEntry(MakeEntry(0x4000, 10));
    snapshot.AddOrRemoveEntry(MakeEntry(0x4000, -4));
    snapshot.AddOrRemoveEntry(MakeEntry(0x4000, 4));
    REQUIRE(CountOf(snapshot, 0x4000) == 10);
}

TEST_CASE("inventory.delta.fold: a removal that reaches zero never leaves a negative stack", "[inventory.delta]")
{
    Inventory snapshot;
    snapshot.AddOrRemoveEntry(MakeEntry(0x5000, 1));
    snapshot.AddOrRemoveEntry(MakeEntry(0x5000, -1));
    for (const auto& entry : snapshot.Entries)
        REQUIRE(entry.Count > 0);
}

TEST_CASE("equipment.deferred: a queued NotifyEquipmentChanges keeps every field when copied", "[inventory.delta]")
{
    NotifyEquipmentChanges original;
    original.ServerId = 0x300046;
    original.OwnershipEpoch = 2;
    original.ItemId = GameId{0, 0x214E0};
    original.EquipSlotId = GameId{0, 0x13F42};
    original.Count = 1;
    original.Unequip = false;

    Vector<NotifyEquipmentChanges> queue;
    queue.push_back(original);
    NotifyEquipmentChanges replayed = queue.front();

    REQUIRE(replayed == original);
    REQUIRE(replayed.OwnershipEpoch == 2);
    REQUIRE(replayed.ServerId == 0x300046);
}

TEST_CASE("inventory.delta.fold: count arithmetic stays within the snapshot representation", "[inventory.delta]")
{
    constexpr int32_t cMax = std::numeric_limits<int32_t>::max();
    constexpr int32_t cMin = std::numeric_limits<int32_t>::min();
    Inventory snapshot;

    snapshot.AddOrRemoveEntry(MakeEntry(0x6000, cMax));
    snapshot.AddOrRemoveEntry(MakeEntry(0x6000, 1));
    REQUIRE(snapshot.Entries.size() == 1);
    REQUIRE(snapshot.Entries.front().Count == cMax);

    snapshot.AddOrRemoveEntry(MakeEntry(0x6000, cMin));
    REQUIRE(snapshot.Entries.empty());
}

TEST_CASE("inventory.delta.fold: a zero delta leaves the snapshot unchanged", "[inventory.delta]")
{
    Inventory snapshot;
    snapshot.AddOrRemoveEntry(MakeEntry(0x7000, 5));
    snapshot.AddOrRemoveEntry(MakeEntry(0x7000, 0));
    snapshot.AddOrRemoveEntry(MakeEntry(0x7001, 0));

    REQUIRE(snapshot.Entries.size() == 1);
    REQUIRE(snapshot.Entries.front().Count == 5);
}

TEST_CASE("inventory equipment: same-base variants keep their own worn hand", "[inventory.delta]")
{
    Inventory snapshot;
    auto plain = MakeEntry(0x8000, 1);
    auto tempered = plain;
    tempered.ExtraHealth = 1.25f;
    snapshot.Entries = {plain, tempered};

    Inventory equipment;
    plain.ExtraWornLeft = true;
    tempered.ExtraWorn = true;
    equipment.Entries = {tempered, plain};

    snapshot.UpdateEquipment(equipment);

    REQUIRE(snapshot.Entries[0].ExtraWornLeft);
    REQUIRE_FALSE(snapshot.Entries[0].ExtraWorn);
    REQUIRE(snapshot.Entries[1].ExtraWorn);
    REQUIRE_FALSE(snapshot.Entries[1].ExtraWornLeft);
    REQUIRE(snapshot.Entries[0].Count == 1);
    REQUIRE(snapshot.Entries[1].Count == 1);
}

TEST_CASE("Inventory recovery compares stack multiplicity and equipped magic", "[inventory.snapshot]")
{
    Inventory snapshot;
    auto weapon = MakeEntry(0x100, 1, true);
    weapon.EnchantData.IsWeapon = true;
    weapon.EnchantData.Effects.push_back({12.5f, 0, 10, 2.0f, GameId{0, 0x101}});
    const auto potions = MakeEntry(0x200, 3);
    snapshot.Entries = {weapon, potions, potions};
    snapshot.CurrentMagicEquipment.LeftHandSpell = GameId{0, 0x300};

    Inventory observed = snapshot;
    observed.Entries = {potions, weapon, potions};
    CHECK(observed.MatchesSnapshot(snapshot));

    observed.Entries.back() = weapon;
    CHECK_FALSE(observed.MatchesSnapshot(snapshot));
    observed.Entries.back() = potions;

    observed.Entries[1].EnchantData.Effects.front().Magnitude = 20.0f;
    CHECK_FALSE(observed.MatchesSnapshot(snapshot));
    observed.Entries[1] = weapon;

    observed.CurrentMagicEquipment.LeftHandSpell = {};
    CHECK_FALSE(observed.MatchesSnapshot(snapshot));
}


TEST_CASE("Inventory deltas keep distinct enchantment effects in separate stacks", "[inventory.delta]")
{
    auto first = MakeEntry(0x9000, 2);
    first.ExtraEnchantId = GameId{0, 0x9001};
    first.EnchantData.IsWeapon = true;
    first.EnchantData.Effects.push_back({12.f, 0, 10, 2.f, GameId{0, 0x9002}});
    auto other = first;
    other.Count = 3;
    other.EnchantData.Effects.front().Magnitude = 20.f;

    Inventory inventory;
    inventory.AddOrRemoveEntry(first);
    inventory.AddOrRemoveEntry(other);
    REQUIRE(inventory.Entries.size() == 2);

    other.Count = -2;
    inventory.AddOrRemoveEntry(other);
    REQUIRE(inventory.Entries.size() == 2);
    CHECK(inventory.Entries[0] == first);
    CHECK(inventory.Entries[1].Count == 1);
    CHECK(inventory.Entries[1].EnchantData.Effects.front().Magnitude == 20.f);
}


TEST_CASE("Inventory reports the applied delta across split or saturated stacks", "[inventory.delta]")
{
    Inventory inventory;
    auto item = MakeEntry(0x9000, 2);
    inventory.Entries = {item, MakeEntry(0x9001, 4), item};
    item.Count = std::numeric_limits<int32_t>::min();
    CHECK(inventory.AddOrRemoveEntry(item) == -4);
    CHECK(inventory.AddOrRemoveEntry(item) == 0);
    REQUIRE(inventory.Entries.size() == 1);
    CHECK(inventory.Entries.front().BaseId == GameId(0, 0x9001));

    item = inventory.Entries.front();
    item.Count = std::numeric_limits<int32_t>::max();
    CHECK(inventory.AddOrRemoveEntry(item) == item.Count - 4);
    CHECK(inventory.AddOrRemoveEntry(item) == 0);
    CHECK(inventory.Entries.front().Count == item.Count);
}

TEST_CASE("Inventory::GetEntryCountById sums split stacks and saturates safely", "[inventory.delta]")
{
    Inventory inventory;
    auto gold = GameId{0, 0xFu};
    auto plain = MakeEntry(0xFu, 40);
    auto second = MakeEntry(0xFu, 60);
    auto zero = MakeEntry(0xFu, 0);
    auto neg = MakeEntry(0xFu, -5);
    inventory.Entries = {plain, zero, neg, second, MakeEntry(0x100u, 7)};
    CHECK(inventory.GetEntryCountById(gold) == 100);

    inventory.Entries.push_back(MakeEntry(0xFu, std::numeric_limits<int32_t>::max()));
    CHECK(inventory.GetEntryCountById(gold) == std::numeric_limits<int32_t>::max());
}

TEST_CASE("Inventory::MatchesSnapshot compares coalesced semantic stacks while preserving extras", "[inventory.snapshot]")
{
    Inventory server;
    auto swordA = MakeEntry(0x100, 1);
    swordA.ExtraHealth = 1.5f;
    auto swordB = MakeEntry(0x100, 1);
    swordB.ExtraHealth = 1.25f;
    server.Entries = {MakeEntry(0xF, 5), swordA, swordB};

    Inventory clientSplit;
    clientSplit.Entries = {swordB, MakeEntry(0xF, 2), MakeEntry(0xF, 0), swordA, MakeEntry(0xF, 3)};
    CHECK(clientSplit.MatchesSnapshot(server));

    // Different total count fails even if stack count matches.
    clientSplit.Entries.back().Count = 4;
    CHECK_FALSE(clientSplit.MatchesSnapshot(server));
    clientSplit.Entries.back().Count = 3;

    // Distinct mutable extra data (tempering/charge/enchantment) cannot merge across stacks.
    clientSplit.Entries[0].ExtraHealth = 1.5f;
    CHECK_FALSE(clientSplit.MatchesSnapshot(server));
}

TEST_CASE("Inventory::AddOrRemoveEntry saturates additions against aggregate count across split stacks", "[inventory.delta]")
{
    Inventory inventory;
    const int32_t cMax = std::numeric_limits<int32_t>::max();
    inventory.Entries = {MakeEntry(0xF, cMax - 10), MakeEntry(0xF, 6)};

    // Only 4 more fit across the split stacks before reaching INT32_MAX aggregate.
    CHECK(inventory.AddOrRemoveEntry(MakeEntry(0xF, 20)) == 4);
    CHECK(inventory.AddOrRemoveEntry(MakeEntry(0xF, 1)) == 0);
    GameId gold{0, 0xFu};
    CHECK(inventory.GetEntryCountById(gold) == cMax);
}
