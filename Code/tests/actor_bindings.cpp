// Deterministic lifecycle simulation: stale bindings, repeated assignment, reconnection, ownership change, readiness.
#include <catch2/catch.hpp>

#include <ActorBindings.h>
#include "../client/EngineBridge/ActorBindingSync.h"

using namespace ActorBindings;

namespace
{
struct TestFormIdComponent
{
    uint32_t Id = 0;
};

struct TestLocalComponent
{
    uint32_t Id = 0;
    uint32_t OwnershipEpoch = 0;
};

struct TestRemoteComponent
{
    uint32_t Id = 0;
    uint32_t CachedRefId = 0;
    uint32_t OwnershipEpoch = 0;
};

using TestSync = EngineBridge::EcsBindingSync<TestFormIdComponent, TestLocalComponent, TestRemoteComponent>;
} // namespace

TEST_CASE("bindings: a captured ticket validates while nothing changed", "[actor.bindings]")
{
    Registry registry;
    registry.Bind(0x200028, 0x5A6CA, 1);
    registry.SetReady(0x200028, kHas3D | kAnimationGraph);

    const auto ticket = registry.Capture(0x200028);
    REQUIRE(ticket.has_value());
    CHECK(registry.Validate(*ticket, Operation::ForceAction) == Verdict::Ok);
    CHECK(registry.Validate(*ticket, Operation::MoveTo) == Verdict::Ok);
}

TEST_CASE("bindings: repeated assignment of the same entity makes older tickets stale", "[actor.bindings]")
{
    Registry registry;
    const uint32_t first = registry.Bind(7, 0x100, 1);
    const auto oldTicket = registry.Capture(7);
    const uint32_t second = registry.Bind(7, 0x100, 1); // same entity, same form, assigned again
    CHECK(second != first);
    CHECK(registry.Validate(*oldTicket, Operation::MoveTo) == Verdict::StaleBinding);
    CHECK(registry.Validate(*registry.Capture(7), Operation::MoveTo) == Verdict::Ok);
}

TEST_CASE("bindings: local reference reuse for another entity never revives an old ticket", "[actor.bindings]")
{
    Registry registry;
    registry.Bind(1, 0xFF000D14, 1);
    const auto ticket = registry.Capture(1);
    registry.Invalidate(1);                 // the actor was removed
    registry.Bind(2, 0xFF000D14, 1);        // the engine reused the same local form id for a different entity
    CHECK(registry.Validate(*ticket, Operation::Kill) == Verdict::UnknownEntity);
    CHECK(registry.Capture(1) == std::nullopt);
}

TEST_CASE("bindings: an ownership change voids tickets of the old epoch only", "[actor.bindings]")
{
    Registry registry;
    registry.Bind(9, 0x300, 1);
    const auto old = registry.Capture(9);
    REQUIRE(registry.ChangeEpoch(9, 2));
    CHECK_FALSE(registry.ChangeEpoch(9, 2)); // not a change
    CHECK(registry.Validate(*old, Operation::SetInventory) == Verdict::StaleEpoch);
    CHECK(registry.Validate(*registry.Capture(9), Operation::SetInventory) == Verdict::Ok);
}

TEST_CASE("bindings: reconnection voids every binding and every ticket", "[actor.bindings]")
{
    Registry registry;
    registry.Bind(3, 0x1, 1);
    registry.Bind(4, 0x2, 1);
    const auto a = registry.Capture(3);
    registry.Reconnect();
    CHECK(registry.Size() == 0);
    CHECK(registry.Validate(*a, Operation::MoveTo) == Verdict::StaleSession);

    // The same server ids may come back in the new session: the old ticket still must not match.
    registry.Bind(3, 0x1, 1);
    CHECK(registry.Validate(*a, Operation::MoveTo) == Verdict::StaleSession);
}

TEST_CASE("bindings: operations state their own prerequisites", "[actor.bindings]")
{
    Registry registry;
    registry.Bind(5, 0x5, 1);
    auto ticket = *registry.Capture(5);

    CHECK(registry.Validate(ticket, Operation::MoveTo) == Verdict::Ok);
    CHECK(registry.Validate(ticket, Operation::ForceAction) == Verdict::NotReady);
    CHECK(registry.MissingFor(5, Operation::ForceAction) == (kHas3D | kAnimationGraph));

    registry.SetReady(5, kHas3D);
    CHECK(registry.MissingFor(5, Operation::ForceAction) == kAnimationGraph);
    registry.SetReady(5, kAnimationGraph);
    CHECK(registry.Validate(ticket, Operation::ForceAction) == Verdict::Ok);

    // 3D unloaded again (cell detach): the same ticket now fails the readiness gate, without being stale.
    registry.SetReady(5, kHas3D, false);
    CHECK(registry.Validate(ticket, Operation::ForceAction) == Verdict::NotReady);
}

TEST_CASE("bindings: a corpse takes no actions and cannot be resurrected through the action path", "[actor.bindings]")
{
    Registry registry;
    registry.Bind(6, 0x6, 1);
    registry.SetReady(6, kHas3D | kAnimationGraph);
    registry.SetDead(6, true);
    const auto ticket = *registry.Capture(6);

    CHECK(registry.Validate(ticket, Operation::ForceAction) == Verdict::DeadActor);
    CHECK(registry.Validate(ticket, Operation::Resurrect) == Verdict::DeadActor);
    CHECK(registry.Validate(ticket, Operation::SetInventory) == Verdict::Ok); // loot state still applies to a corpse
}

TEST_CASE("bindings: revalidation after a reentrant native call catches destruction", "[actor.bindings]")
{
    Registry registry;
    registry.Bind(8, 0x8, 1);
    registry.SetReady(8, kHas3D | kAnimationGraph);
    const auto ticket = *registry.Capture(8);

    REQUIRE(registry.Validate(ticket, Operation::ForceAction) == Verdict::Ok); // before the native call
    registry.Invalidate(8);                                                    // the call re-entered and removed the actor
    CHECK(registry.Validate(ticket, Operation::ForceAction) == Verdict::UnknownEntity); // after the native call
}

TEST_CASE("bindings: SyncBinding preserves generation across epoch updates and mints a new one on form change", "[actor.bindings]")
{
    Registry registry;
    const uint32_t gen1 = registry.SyncBinding(42, 0x100, 1);
    REQUIRE(gen1 > 0);
    CHECK(registry.FormIdFor(42) == std::optional<uint32_t>{0x100});
    CHECK(registry.GenerationFor(42) == gen1);

    const auto ticket1 = *registry.Capture(42);
    // Epoch change for the same form keeps the generation but invalidates old-epoch tickets.
    const uint32_t gen2 = registry.SyncBinding(42, 0x100, 2);
    CHECK(gen2 == gen1);
    CHECK(registry.Validate(ticket1, Operation::ApplyDeathState) == Verdict::StaleEpoch);
    CHECK(registry.Validate(*registry.Capture(42), Operation::ApplyDeathState) == Verdict::Ok);

    // Rebinding to a new local form mints a new generation.
    const uint32_t gen3 = registry.SyncBinding(42, 0x200, 2);
    CHECK(gen3 != gen1);
    CHECK(registry.FormIdFor(42) == std::optional<uint32_t>{0x200});

    // Zero form or zero epoch invalidates the binding.
    CHECK(registry.SyncBinding(42, 0, 2) == 0);
    CHECK(registry.FormIdFor(42) == std::nullopt);
    CHECK(registry.GenerationFor(42) == 0);
}

TEST_CASE("bindings: EcsBindingSync invalidates on EnTT on_destroy before pool erasure", "[actor.bindings]")
{
    entt::registry ecs;
    Registry bindings;
    TestSync sync(ecs, bindings);

    const auto e1 = ecs.create();
    ecs.emplace<TestFormIdComponent>(e1, 0x101u);
    ecs.emplace<TestRemoteComponent>(e1, 10u, 0x101u, 1u);

    const auto ticket1 = bindings.Capture(10u);
    REQUIRE(ticket1.has_value());
    CHECK(bindings.FormIdFor(10u) == std::optional<uint32_t>{0x101u});

    // Removing FormIdComponent fires on_destroy while FormIdComponent is still in its pool.
    ecs.remove<TestFormIdComponent>(e1);
    CHECK(bindings.Capture(10u) == std::nullopt);
    CHECK(bindings.Validate(*ticket1, Operation::ApplyDeathState) == Verdict::UnknownEntity);

    // Re-adding FormIdComponent rebinds with a new generation.
    ecs.emplace<TestFormIdComponent>(e1, 0x101u);
    const auto ticket2 = bindings.Capture(10u);
    REQUIRE(ticket2.has_value());
    CHECK(ticket2->BindingGeneration != ticket1->BindingGeneration);

    // Removing RemoteComponent invalidates immediately during on_destroy.
    ecs.remove<TestRemoteComponent>(e1);
    CHECK(bindings.Capture(10u) == std::nullopt);
    CHECK(bindings.Validate(*ticket2, Operation::ApplyDeathState) == Verdict::UnknownEntity);

    // Destroying an entity with both FormIdComponent and LocalComponent invalidates cleanly.
    ecs.emplace<TestLocalComponent>(e1, 10u, 2u);
    const auto ticket3 = bindings.Capture(10u);
    REQUIRE(ticket3.has_value());
    ecs.destroy(e1);
    CHECK(bindings.Capture(10u) == std::nullopt);
    CHECK(bindings.Validate(*ticket3, Operation::ApplyDeathState) == Verdict::UnknownEntity);
}

TEST_CASE("bindings: EcsBindingSync tracks patch epoch updates, dual-component handoffs, and entity replacement", "[actor.bindings]")
{
    entt::registry ecs;
    Registry bindings;
    TestSync sync(ecs, bindings);

    const auto e1 = ecs.create();
    ecs.emplace<TestFormIdComponent>(e1, 0x200u);
    ecs.emplace<TestRemoteComponent>(e1, 20u, 0x200u, 1u);

    const auto epoch1Ticket = bindings.Capture(20u);
    REQUIRE(epoch1Ticket.has_value());

    // Patching RemoteComponent::OwnershipEpoch triggers on_update and invalidates old-epoch tickets.
    ecs.patch<TestRemoteComponent>(e1, [](TestRemoteComponent& aRemote) { aRemote.OwnershipEpoch = 2u; });
    CHECK(bindings.Validate(*epoch1Ticket, Operation::ApplyDeathState) == Verdict::StaleEpoch);
    const auto epoch2Ticket = bindings.Capture(20u);
    REQUIRE(epoch2Ticket.has_value());
    CHECK(epoch2Ticket->OwnershipEpoch == 2u);
    CHECK(epoch2Ticket->BindingGeneration == epoch1Ticket->BindingGeneration);

    // Transiently holding Local + Remote, then removing Local falls back to Remote epoch instead of staying on Local.
    ecs.emplace<TestLocalComponent>(e1, 20u, 3u);
    CHECK(bindings.Capture(20u)->OwnershipEpoch == 3u);
    ecs.remove<TestLocalComponent>(e1);
    REQUIRE(bindings.Capture(20u).has_value());
    CHECK(bindings.Capture(20u)->OwnershipEpoch == 2u);

    // A newer entity taking over ServerId 20 is NOT invalidated when stale entity e1 is destroyed later.
    const auto e2 = ecs.create();
    ecs.emplace<TestFormIdComponent>(e2, 0x205u);
    ecs.emplace<TestRemoteComponent>(e2, 20u, 0x205u, 4u);
    const auto e2Ticket = bindings.Capture(20u);
    REQUIRE(e2Ticket.has_value());
    CHECK(bindings.FormIdFor(20u) == std::optional<uint32_t>{0x205u});

    ecs.destroy(e1);
    CHECK(bindings.Validate(*e2Ticket, Operation::ApplyDeathState) == Verdict::Ok);
    CHECK(bindings.FormIdFor(20u) == std::optional<uint32_t>{0x205u});

    // Session reset voids all tickets and clears bindings.
    sync.ResetSession();
    CHECK(bindings.Size() == 0);
    CHECK(bindings.Validate(*e2Ticket, Operation::ApplyDeathState) == Verdict::StaleSession);
}

TEST_CASE("EngineBridge dual-entity mount and reentrant MoveTo/SetInventory tickets detect mid-call invalidation", "[actor.bindings]")
{
    entt::registry ecs;
    Registry bindings;
    EngineBridge::EcsBindingSync<TestFormIdComponent, TestLocalComponent, TestRemoteComponent> sync(ecs, bindings);

    const auto rider = ecs.create();
    ecs.emplace<TestFormIdComponent>(rider, 0x301u);
    ecs.emplace<TestRemoteComponent>(rider, 301u, 0x301u, 2u);

    const auto mount = ecs.create();
    ecs.emplace<TestFormIdComponent>(mount, 0x302u);
    ecs.emplace<TestRemoteComponent>(mount, 302u, 0x302u, 1u);

    const auto riderTicket = bindings.Capture(301u);
    const auto mountTicket = bindings.Capture(302u);
    REQUIRE(riderTicket.has_value());
    REQUIRE(mountTicket.has_value());
    CHECK(bindings.Validate(*riderTicket, Operation::MoveTo) == Verdict::Ok);
    CHECK(bindings.Validate(*mountTicket, Operation::MoveTo) == Verdict::Ok);

    // Simulated reentrant mount despawn during InitiateMountPackage: mount ticket becomes UnknownEntity while rider remains Ok.
    ecs.destroy(mount);
    CHECK(bindings.Validate(*riderTicket, Operation::MoveTo) == Verdict::Ok);
    CHECK(bindings.Validate(*mountTicket, Operation::MoveTo) == Verdict::UnknownEntity);

    // Simulated reentrant ownership epoch change during SetInventory/Equip loop voids subsequent iterations.
    const auto equipTicket = bindings.Capture(301u);
    REQUIRE(equipTicket.has_value());
    CHECK(bindings.Validate(*equipTicket, Operation::SetInventory) == Verdict::Ok);
    ecs.patch<TestRemoteComponent>(rider, [](auto& r) { r.OwnershipEpoch = 3u; });
    CHECK(bindings.Validate(*equipTicket, Operation::SetInventory) == Verdict::StaleEpoch);
}
