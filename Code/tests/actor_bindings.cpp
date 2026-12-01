// Deterministic lifecycle simulation: stale bindings, repeated assignment, reconnection, ownership change, readiness.
#include <catch2/catch.hpp>

#include <ActorBindings.h>

using namespace ActorBindings;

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
