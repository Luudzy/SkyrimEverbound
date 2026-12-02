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

TEST_CASE("ActorNativeGuard recovers from stale furniture sitSleepState after sustained drift (EVB-ENG-08)", "[actor.native]")
{
    double driftMs = 0.0;

    // Small marker jitter (< 24u) stays suppressed indefinitely and resets drift accumulator.
    CHECK(ShouldSuppressFurnitureDriftPositionWithRecovery(3, false, 10.f * 10.f, 100.0, driftMs));
    CHECK(driftMs == Approx(0.0));

    // Moderate drift (24u..128u) suppresses brief windows, clamps large frame hitches to 250 ms,
    // and breaks out once sustained drift reaches 1500 ms.
    CHECK(ShouldSuppressFurnitureDriftPositionWithRecovery(3, false, 64.f * 64.f, 1000.0, driftMs));
    CHECK(driftMs == Approx(250.0));

    for (int i = 0; i < 4; ++i)
    {
        CHECK(ShouldSuppressFurnitureDriftPositionWithRecovery(3, false, 64.f * 64.f, 250.0, driftMs));
    }
    CHECK(driftMs == Approx(1250.0));

    // Reaching 1500 ms releases ForcePosition so a replica with a stale seat flag is not frozen forever.
    CHECK_FALSE(ShouldSuppressFurnitureDriftPositionWithRecovery(3, false, 64.f * 64.f, 250.0, driftMs));
    CHECK(driftMs == Approx(1500.0));

    // Returning within marker tolerance (< 24u) or standing up (sitSleepState == 0) resets the accumulator.
    CHECK(ShouldSuppressFurnitureDriftPositionWithRecovery(3, false, 8.f * 8.f, 16.0, driftMs));
    CHECK(driftMs == Approx(0.0));

    CHECK(ShouldSuppressFurnitureDriftPositionWithRecovery(3, false, 64.f * 64.f, 200.0, driftMs));
    CHECK(driftMs == Approx(200.0));
    CHECK_FALSE(ShouldSuppressFurnitureDriftPositionWithRecovery(0, false, 64.f * 64.f, 16.0, driftMs));
    CHECK(driftMs == Approx(0.0));
}

TEST_CASE("ActorNativeGuard enables extended dragon grid when behavior or 1.7.104 flyState indicates flight", "[actor.native]")
{
    CHECK_FALSE(UseExtendedDragonGrid(false, 0));
    CHECK(UseExtendedDragonGrid(true, 0));
    CHECK(UseExtendedDragonGrid(false, 2)); // kCruising
    CHECK(UseExtendedDragonGrid(true, 4));  // kLanding

    CHECK(TeleportDistanceForActor(false, 0) == Approx(1024.f));
    CHECK(TeleportDistanceForActor(true, 0) == Approx(1024.f));
    CHECK(TeleportDistanceForActor(true, 2) == Approx(4096.f));
}

TEST_CASE("ActorNativeGuard suppresses corpse/ragdoll jitter, dead ForceAction replay, and Respawn equipment wipe", "[actor.native]")
{
    // Living grounded actors accept pose updates normally.
    CHECK_FALSE(ShouldSuppressCorpseOrRagdollPose(false, 0, false, 64.f * 64.f));

    // Dead corpses and actively knocked/ragdolled actors suppress <=256u pose jitter, but allow teleports or >256u moves.
    CHECK(ShouldSuppressCorpseOrRagdollPose(true, 0, false, 100.f * 100.f));
    CHECK(ShouldSuppressCorpseOrRagdollPose(false, 2, false, 200.f * 200.f));
    CHECK_FALSE(ShouldSuppressCorpseOrRagdollPose(true, 0, true, 16.f));
    CHECK_FALSE(ShouldSuppressCorpseOrRagdollPose(true, 0, false, 300.f * 300.f));

    // Remote ForceAction discards queued actions on confirmed corpses and defers when 3D/graph is not ready.
    CHECK(CheckRemoteActionReadiness(true, true, true) == RemoteActionDecision::DiscardDead);
    CHECK(CheckRemoteActionReadiness(false, false, true) == RemoteActionDecision::Defer);
    CHECK(CheckRemoteActionReadiness(false, true, false) == RemoteActionDecision::Defer);
    CHECK(CheckRemoteActionReadiness(false, true, true) == RemoteActionDecision::Apply);

    // Death reconciliation orders Respawn BEFORE SetActorInventory for remote actors and Kill AFTER.
    CHECK(GetDeathReconcileOrder(false, false, false) == DeathReconcileOrder::None);
    CHECK(GetDeathReconcileOrder(true, true, false) == DeathReconcileOrder::None);
    CHECK(GetDeathReconcileOrder(false, true, false) == DeathReconcileOrder::KillAfter);
    CHECK(GetDeathReconcileOrder(false, true, true) == DeathReconcileOrder::KillAfter);
    CHECK(GetDeathReconcileOrder(true, false, false) == DeathReconcileOrder::RespawnFirst);
    CHECK(GetDeathReconcileOrder(true, false, true) == DeathReconcileOrder::None);

    // 1.7.104.0 Actor::KillImpl skips Havok ragdoll if Get3D() == nullptr; never draw weapons on corpses.
    CHECK(ShouldDeferKillUntil3D(false));
    CHECK_FALSE(ShouldDeferKillUntil3D(true));
    CHECK(ShouldApplyWeaponDraw(false, false));
    CHECK_FALSE(ShouldApplyWeaponDraw(true, false));
    CHECK_FALSE(ShouldApplyWeaponDraw(false, true));
    CHECK_FALSE(ShouldApplyWeaponDraw(true, true));
}

TEST_CASE("ActorNativeGuard skips redundant same-cell MoveTo, preserves engine flags1, and recovers stuck knockdowns", "[actor.native]")
{
    // Same-cell 3D actor already at target spot (e.g. ceiling ambush Frostbite Spider 3A1E1) skips MoveTo.
    CHECK(ShouldSkipRedundantSameCellMoveTo(true, true, 0, 4.f * 4.f));
    CHECK(ShouldSkipRedundantSameCellMoveTo(true, true, 0, 24.f * 24.f));
    CHECK_FALSE(ShouldSkipRedundantSameCellMoveTo(true, true, 0, 48.f * 48.f));
    CHECK(ShouldSkipRedundantSameCellMoveTo(true, true, 3, 96.f * 96.f));
    CHECK_FALSE(ShouldSkipRedundantSameCellMoveTo(true, true, 3, 200.f * 200.f));
    // Cross-cell or unloaded-3D actors always run MoveTo.
    CHECK_FALSE(ShouldSkipRedundantSameCellMoveTo(false, true, 0, 0.f));
    CHECK_FALSE(ShouldSkipRedundantSameCellMoveTo(true, false, 0, 0.f));

    // Remote action flags1 merge preserves local sitSleepState (bits 14..17) and knockState (bits 25..27)
    // while still syncing locomotion, flyState, lifeState (bleedout), and meleeAttackState.
    const uint32_t cLocalFlags = (3u << 14) | (2u << 25) | 0x00000010u;
    const uint32_t cRemoteFlags = (7u << 14) | (6u << 25) | (8u << 21) | 0x00000080u;
    const uint32_t cMerged = MergeRemoteActionFlags1(cLocalFlags, cRemoteFlags);
    CHECK(((cMerged >> 14) & 0xFu) == 3u);
    CHECK(((cMerged >> 25) & 0x7u) == 2u);
    CHECK(((cMerged >> 21) & 0xFu) == 8u);
    CHECK((cMerged & 0xFFu) == 0x80u);

    // Stuck live knockdown ragdoll recovers after >= 1500 ms sustained drift (>= 24u), or immediately on > 256u / teleport.
    double ragdollDriftMs = 0.0;
    CHECK_FALSE(ShouldRecoverStuckKnockdownRagdoll(true, 3, true, 400.f * 400.f, 250.0, ragdollDriftMs));
    CHECK_FALSE(ShouldRecoverStuckKnockdownRagdoll(false, 0, true, 400.f * 400.f, 250.0, ragdollDriftMs));
    CHECK_FALSE(ShouldRecoverStuckKnockdownRagdoll(false, 2, false, 12.f * 12.f, 250.0, ragdollDriftMs));
    for (int i = 0; i < 5; ++i)
        CHECK_FALSE(ShouldRecoverStuckKnockdownRagdoll(false, 2, false, 64.f * 64.f, 250.0, ragdollDriftMs));
    CHECK(ShouldRecoverStuckKnockdownRagdoll(false, 2, false, 64.f * 64.f, 250.0, ragdollDriftMs));
    CHECK(ragdollDriftMs == 0.0);
    CHECK(ShouldRecoverStuckKnockdownRagdoll(false, 2, false, 300.f * 300.f, 16.0, ragdollDriftMs));
    CHECK(ShouldRecoverStuckKnockdownRagdoll(false, 2, true, 16.f, 16.0, ragdollDriftMs));
}
