#include <catch2/catch.hpp>
#include <entt/entt.hpp>

#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/Stl.hpp>

#define TP_INTERNAL_COMPONENTS_GUARD
#include "../client/Components/LocalComponent.h"
#include "../client/Components/ObjectComponent.h"
#include "../server/Components/InventoryComponent.h"
#undef TP_INTERNAL_COMPONENTS_GUARD

TEST_CASE("Inventory snapshot revision survives population and repeated corrections on other bindings", "[inventory.revision]")
{
    entt::registry world;
    const auto actor = world.create();
    const auto container = world.create();
    world.emplace<LocalComponent>(actor, 1u, 1u).ConvergenceRevision.Record(8);
    world.emplace<ObjectComponent>(container, 2u).ConvergenceRevision.Record(5);

    for (uint32_t id = 3; id < 2053; ++id)
    {
        const auto other = world.create();
        world.emplace<ObjectComponent>(other, id).ConvergenceRevision.Record(1);
    }

    auto& actorRevision = world.get<LocalComponent>(actor).ConvergenceRevision;
    auto& containerRevision = world.get<ObjectComponent>(container).ConvergenceRevision;
    CHECK_FALSE(actorRevision.Accepts(7));
    CHECK_FALSE(containerRevision.Accepts(4));
    CHECK(actorRevision.Accepts(8));
    CHECK(containerRevision.Accepts(5));
    CHECK_FALSE(containerRevision.Accepts(0));

    actorRevision.Record(10);
    actorRevision.Record(9);
    CHECK_FALSE(actorRevision.Accepts(9));
    CHECK_FALSE(containerRevision.Accepts(4));
}

TEST_CASE("Inventory snapshot revision follows the owning component lifetime", "[inventory.revision]")
{
    entt::registry world;
    const auto actor = world.create();
    const auto container = world.create();
    world.emplace<LocalComponent>(actor, 1u, 1u).ConvergenceRevision.Record(8);
    world.emplace<ObjectComponent>(container, 2u).ConvergenceRevision.Record(5);

    auto& newOwner = world.emplace_or_replace<LocalComponent>(actor, 1u, 2u);
    CHECK(newOwner.ConvergenceRevision.Accepts(1));
    CHECK_FALSE(world.get<ObjectComponent>(container).ConvergenceRevision.Accepts(4));

    world.get<ObjectComponent>(container) = ObjectComponent(3u);
    CHECK(world.get<ObjectComponent>(container).ConvergenceRevision.Accepts(1));
    newOwner.ConvergenceRevision.Record(6);
    world.destroy(actor);
    auto& newActor = world.emplace<LocalComponent>(world.create(), 4u, 1u);
    CHECK(newActor.ConvergenceRevision.Accepts(1));
}

TEST_CASE("Contested inventory transfers debit and credit one canonical quantity", "[inventory.transfer]")
{
    InventoryComponent container;
    InventoryComponent firstPlayer;
    InventoryComponent secondPlayer;
    Inventory::Entry ruby{};
    ruby.BaseId = GameId{0, 0x63B44};
    ruby.Count = 1;
    REQUIRE(container.ApplyDelta(ruby) == 1);

    REQUIRE(container.TransferTo(firstPlayer, ruby) == 1);
    CHECK(container.TransferTo(secondPlayer, ruby) == 0);
    CHECK(container.GetContent().Entries.empty());
    REQUIRE(firstPlayer.GetContent().Entries.size() == 1);
    CHECK(firstPlayer.GetContent().Entries.front() == ruby);
    CHECK(secondPlayer.GetContent().Entries.empty());
    CHECK(container.GetRevision() == 2);
    CHECK(firstPlayer.GetRevision() == 1);
    CHECK(secondPlayer.GetRevision() == 0);
}

TEST_CASE("Inventory transfer respects metadata, capacity, and unchanged revisions", "[inventory.transfer]")
{
    constexpr int32_t cMax = std::numeric_limits<int32_t>::max();
    InventoryComponent source;
    InventoryComponent destination;
    Inventory::Entry charged{};
    charged.BaseId = GameId{0, 0x1397E};
    charged.ExtraCharge = 40.0f;
    charged.Count = 2;

    Inventory before;
    before.Entries.push_back(charged);
    before.Entries.push_back(charged);
    Inventory::Entry different = charged;
    different.ExtraCharge = 20.0f;
    before.Entries.push_back(different);
    source.Replace(before);

    Inventory::Entry almostFull = charged;
    almostFull.Count = cMax - 3;
    REQUIRE(destination.ApplyDelta(almostFull) == cMax - 3);

    Inventory::Entry requested = charged;
    requested.Count = 5;
    CHECK(source.TransferTo(destination, requested) == 3);
    REQUIRE(source.GetContent().Entries.size() == 2);
    CHECK(source.GetContent().Entries.front().Count == 1);
    CHECK(source.GetContent().Entries.back() == different);
    REQUIRE(destination.GetContent().Entries.size() == 1);
    CHECK(destination.GetContent().Entries.front().Count == cMax);
    CHECK(static_cast<int64_t>(destination.GetContent().Entries.front().Count) + source.GetContent().Entries.front().Count ==
          static_cast<int64_t>(cMax) + 1);

    CHECK(source.TransferTo(destination, charged) == 0);
    CHECK(destination.TransferTo(destination, charged) == 0);
    CHECK(source.GetRevision() == 2);
    CHECK(destination.GetRevision() == 2);
}

TEST_CASE("Inventory transfer requires an ordinary matching canonical stack", "[inventory.transfer]")
{
    InventoryComponent source;
    InventoryComponent destination;
    Inventory::Entry protectedItem{};
    protectedItem.BaseId = GameId{0, 0x63B44};
    protectedItem.Count = 1;
    protectedItem.IsQuestItem = true;
    REQUIRE(source.ApplyDelta(protectedItem) == 1);

    Inventory::Entry ordinary = protectedItem;
    ordinary.IsQuestItem = false;
    CHECK(source.TransferTo(destination, protectedItem) == 0);
    CHECK(source.TransferTo(destination, ordinary) == 0);
    REQUIRE(source.GetContent().Entries.size() == 1);
    CHECK(source.GetContent().Entries.front() == protectedItem);
    CHECK(source.GetRevision() == 1);
    CHECK(destination.GetRevision() == 0);
}


TEST_CASE("Out-of-range aggregate stack counts leave both transfer endpoints untouched", "[inventory.transfer]")
{
    Inventory::Entry stack{};
    stack.BaseId = GameId(0, 0x63B44);
    stack.Count = std::numeric_limits<int32_t>::max();

    Inventory invalid;
    invalid.Entries.push_back(stack);
    stack.Count = 1;
    invalid.Entries.push_back(stack);
    InventoryComponent oversized;
    InventoryComponent regular;
    oversized.Replace(invalid);
    REQUIRE(regular.ApplyDelta(stack) == 1);

    CHECK_FALSE(oversized.CountStack(stack));
    CHECK(oversized.TransferTo(regular, stack) == 0);
    CHECK(regular.TransferTo(oversized, stack) == 0);
    CHECK(oversized.GetContent() == invalid);
    CHECK(regular.CountStack(stack) == 1);
    CHECK(oversized.GetRevision() == 1);
    CHECK(regular.GetRevision() == 1);
}
