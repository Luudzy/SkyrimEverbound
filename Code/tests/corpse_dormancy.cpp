// ADR-0015 bounded corpse dormancy: identity, death state, inventory conservation and resource limits.
#include <catch2/catch.hpp>

#include <CorpseDormancy.h>

using namespace Dormancy;

namespace
{
Inventory::Entry Item(uint32_t aBase, int32_t aCount)
{
    Inventory::Entry entry{};
    entry.BaseId = GameId{0, aBase};
    entry.Count = aCount;
    return entry;
}

Record Corpse(uint32_t aRef, uint32_t aGeneration, uint64_t aRevision, Vector<Inventory::Entry> aLoot = {})
{
    Record record{};
    record.Who = Identity{GameId{0xFFFFFFFFu, aRef}, aGeneration, 0};
    record.LastServerId = 0x200028;
    record.ConfirmedDead = true;
    record.InventoryRevision = aRevision;
    record.Loot.Entries = std::move(aLoot);
    return record;
}

int32_t CountOf(const Record& aRecord, uint32_t aBase)
{
    int32_t total = 0;
    for (const auto& entry : aRecord.Loot.Entries)
        if (entry.BaseId.BaseId == aBase)
            total += entry.Count;
    return total;
}
} // namespace

TEST_CASE("dormancy: disabled by default and nothing is parked while disabled", "[corpse.dormancy]")
{
    Store store;
    CHECK_FALSE(store.Enabled());
    CHECK(store.Park(Corpse(1, 0, 1), 0) == ParkResult::Disabled);
    CHECK(store.Count() == 0);
}

TEST_CASE("dormancy: only a confirmed-dead actor can be parked and activation never returns a living actor", "[corpse.dormancy]")
{
    Store store;
    store.Configure(true);

    auto alive = Corpse(1, 0, 1);
    alive.ConfirmedDead = false;
    CHECK(store.Park(alive, 0) == ParkResult::NotConfirmedDead);
    CHECK(store.Count() == 0);

    REQUIRE(store.Park(Corpse(2, 0, 1), 0) == ParkResult::Parked);
    const auto back = store.Activate(Corpse(2, 0, 1).Who, 10);
    REQUIRE(back.has_value());
    CHECK(back->ConfirmedDead);
}

TEST_CASE("dormancy: canonical identity, generation and death survive park and activation", "[corpse.dormancy]")
{
    Store store;
    store.Configure(true);
    auto dragon = Corpse(0x5A6CA, 1, 7, {Item(0x3ADA4, 3), Item(0x3ADA3, 5)});
    dragon.Who.QuestAliasId = 25;
    dragon.WorldSpace = GameId{0, 0x3C};
    dragon.Cell = GameId{0, 0xD74};
    dragon.X = 1634.f;
    REQUIRE(store.Park(dragon, 100) == ParkResult::Parked);

    // A different generation of the same reference is a different corpse.
    CHECK(store.Find(Identity{dragon.Who.Reference, 0, 25}) == nullptr);

    const auto back = store.Activate(dragon.Who, 200);
    REQUIRE(back.has_value());
    CHECK(back->Who.Reference == dragon.Who.Reference);
    CHECK(back->Who.Generation == 1);
    CHECK(back->Who.QuestAliasId == 25);
    CHECK(back->InventoryRevision == 7);
    CHECK(back->Cell == dragon.Cell);
    CHECK(CountOf(*back, 0x3ADA4) == 3);
    CHECK(store.Count() == 0); // consumed
    CHECK(store.Bytes() == 0);
}

TEST_CASE("dormancy: looted items are never restored", "[corpse.dormancy]")
{
    Store store;
    store.Configure(true);
    auto dragon = Corpse(1, 0, 5, {Item(0x3ADA4, 3), Item(0x3ADA3, 5)});
    REQUIRE(store.Park(dragon, 0) == ParkResult::Parked);

    // The player loots two bones: revision 6.
    REQUIRE(store.ApplyLoot(dragon.Who, 6, {Item(0x3ADA4, -2)}) == LootResult::Applied);
    CHECK(CountOf(*store.Find(dragon.Who), 0x3ADA4) == 1);

    // A delayed snapshot from before the loot must not bring them back.
    CHECK(store.Park(dragon, 10) == ParkResult::StaleRevision);
    CHECK(CountOf(*store.Find(dragon.Who), 0x3ADA4) == 1);

    // An equal revision cannot replace the contents or refresh the expiration.
    dragon.InventoryRevision = 6;
    const uint64_t cBytes = store.Bytes();
    CHECK(store.Park(dragon, 15) == ParkResult::StaleRevision);
    REQUIRE(store.Find(dragon.Who));
    CHECK(CountOf(*store.Find(dragon.Who), 0x3ADA4) == 1);
    CHECK(store.Find(dragon.Who)->ParkedAtMs == 0);
    CHECK(store.Bytes() == cBytes);

    // An older loot update, or an update that adds items, is refused.
    CHECK(store.ApplyLoot(dragon.Who, 6, {Item(0x3ADA4, -1)}) == LootResult::StaleRevision);
    CHECK(store.ApplyLoot(dragon.Who, 7, {Item(0x3ADA4, +4)}) == LootResult::RejectedAdd);
    CHECK(CountOf(*store.Find(dragon.Who), 0x3ADA4) == 1);
    CHECK(store.Find(dragon.Who)->InventoryRevision == 6);

    // A newer, consistent description of the same corpse may replace it.
    auto newer = Corpse(1, 0, 8, {Item(0x3ADA4, 1)});
    CHECK(store.Park(newer, 20) == ParkResult::Replaced);
    CHECK(CountOf(*store.Find(dragon.Who), 0x3ADA3) == 0);
}

TEST_CASE("dormancy: record count is bounded and eviction is oldest-first", "[corpse.dormancy]")
{
    Store store;
    Limits limits;
    limits.MaxRecords = 3;
    store.Configure(true, limits);
    for (uint32_t i = 1; i <= 5; ++i)
        REQUIRE(store.Park(Corpse(i, 0, 1), i * 10) != ParkResult::Disabled);

    CHECK(store.Count() == 3);
    CHECK(store.EvictedTotal() == 2);
    CHECK(store.Find(Corpse(1, 0, 1).Who) == nullptr);
    CHECK(store.Find(Corpse(2, 0, 1).Who) == nullptr);
    CHECK(store.Find(Corpse(5, 0, 1).Who) != nullptr);
}

TEST_CASE("dormancy: total bytes are bounded and an oversized record is refused", "[corpse.dormancy]")
{
    Limits limits;
    limits.MaxBytes = ApproximateBytes(Corpse(1, 0, 1)) * 2 + 8;
    Store store;
    store.Configure(true, limits);

    CHECK(store.Park(Corpse(1, 0, 1), 1) == ParkResult::Parked);
    CHECK(store.Park(Corpse(2, 0, 1), 2) == ParkResult::Parked);
    CHECK(store.Park(Corpse(3, 0, 1), 3) == ParkResult::Parked);
    CHECK(store.Bytes() <= limits.MaxBytes);
    CHECK(store.Count() == 2);

    Vector<Inventory::Entry> huge;
    for (uint32_t i = 0; i < 100; ++i)
        huge.push_back(Item(i + 1, 1));
    CHECK(store.Park(Corpse(9, 0, 1, huge), 4) == ParkResult::TooLarge);
}

TEST_CASE("dormancy: records expire with their lifetime", "[corpse.dormancy]")
{
    Limits limits;
    limits.LifetimeMs = 1000;
    Store store;
    store.Configure(true, limits);
    REQUIRE(store.Park(Corpse(1, 0, 1), 0) == ParkResult::Parked);
    REQUIRE(store.Park(Corpse(2, 0, 1), 900) == ParkResult::Parked);

    CHECK(store.Expire(1001) == 1);
    CHECK(store.Find(Corpse(1, 0, 1).Who) == nullptr);
    CHECK(store.Find(Corpse(2, 0, 1).Who) != nullptr);

    // An expired record is dropped instead of being returned.
    CHECK_FALSE(store.Activate(Corpse(2, 0, 1).Who, 5000).has_value());
    CHECK(store.Count() == 0);
}

TEST_CASE("dormancy: disabling the feature drops everything", "[corpse.dormancy]")
{
    Store store;
    store.Configure(true);
    REQUIRE(store.Park(Corpse(1, 0, 1), 0) == ParkResult::Parked);
    store.Configure(false);
    CHECK(store.Count() == 0);
    CHECK(store.Bytes() == 0);
    CHECK(store.Park(Corpse(1, 0, 1), 0) == ParkResult::Disabled);
}
