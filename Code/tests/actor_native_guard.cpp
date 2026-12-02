// Deterministic tests for EVB-ENG-06 verified 1.7.104.0 native guard policies (mount, furniture, carriage, dragon, ragdoll).
#include <catch2/catch.hpp>

#include <ActorNativeGuard.h>

using namespace ActorNativeGuard;

TEST_CASE("ActorNativeGuard enforces 1.7.104 InitiateMountPackage readiness preconditions", "[actor.native]")
{
    CHECK(CheckRemoteMountReadiness(false, false, true, true, 0, 0) == MountReadiness::Ready);
    CHECK(CheckRemoteMountReadiness(true, false, true, true, 0, 0) == MountReadiness::DeadActor);
    CHECK(CheckRemoteMountReadiness(false, true, true, true, 0, 0) == MountReadiness::DeadActor);
    CHECK(CheckRemoteMountReadiness(false, false, false, true, 0, 0) == MountReadiness::Missing3D);
    CHECK(CheckRemoteMountReadiness(false, false, true, false, 0, 0) == MountReadiness::Missing3D);
    CHECK(CheckRemoteMountReadiness(false, false, true, true, 3, 0) == MountReadiness::RiderSeated);
    CHECK(CheckRemoteMountReadiness(false, false, true, true, 0, 2) == MountReadiness::RiderKnocked);
}

TEST_CASE("ActorNativeGuard protects seated and carriage actors from small drift and redundant MoveTo ejection", "[actor.native]")
{
    // Standing actors always accept position updates and MoveTo.
    CHECK_FALSE(ShouldSuppressFurnitureDriftPosition(0, false, 16.f));
    CHECK_FALSE(ShouldSkipRemoteMoveToForFurniture(0, true, 16.f));

    // Seated / carriage actors (sitSleepState != 0) suppress small in-cell drift (<= 128u) and redundant MoveTo...
    CHECK(ShouldSuppressFurnitureDriftPosition(3, false, 64.f * 64.f));
    CHECK(ShouldSkipRemoteMoveToForFurniture(3, true, 100.f * 100.f));

    // ...but genuine teleports, cross-cell transitions, or large displacements still apply.
    CHECK_FALSE(ShouldSuppressFurnitureDriftPosition(3, true, 16.f));
    CHECK_FALSE(ShouldSuppressFurnitureDriftPosition(3, false, 200.f * 200.f));
    CHECK_FALSE(ShouldSkipRemoteMoveToForFurniture(3, false, 16.f));
    CHECK_FALSE(ShouldSkipRemoteMoveToForFurniture(3, true, 200.f * 200.f));
}

TEST_CASE("ActorNativeGuard enables extended dragon grid when behavior or 1.7.104 flyState indicates flight", "[actor.native]")
{
    CHECK_FALSE(UseExtendedDragonGrid(false, 0));
    CHECK(UseExtendedDragonGrid(true, 0));
    CHECK(UseExtendedDragonGrid(false, 2)); // kCruising
    CHECK(UseExtendedDragonGrid(true, 4));  // kLanding
}
