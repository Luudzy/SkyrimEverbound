#include <catch2/catch.hpp>
#include <entt/entt.hpp>

#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/Stl.hpp>

#define TP_INTERNAL_COMPONENTS_GUARD
#include "../client/Components/LocalComponent.h"
#include "../client/Components/ObjectComponent.h"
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
