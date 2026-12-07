// Deterministic tests for EVB-ENG-06 verified 1.7.104.0 native guard policies (mount, furniture, carriage, dragon, ragdoll).
#include <catch2/catch.hpp>

#include <ActorNativeGuard.h>
#include <ActorBindings.h>
#include "../client/Games/GamePtr.h"

#include <array>
#include <limits>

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
    // while still syncing locomotion, flyState, bleedout lifeState (8), and meleeAttackState.
    const uint32_t cLocalFlags = (3u << 14) | (2u << 25) | 0x00000010u;
    const uint32_t cRemoteFlags = (7u << 14) | (6u << 25) | (8u << 21) | 0x00000080u;
    const uint32_t cMerged = MergeRemoteActionFlags1(cLocalFlags, cRemoteFlags);
    CHECK(((cMerged >> 14) & 0xFu) == 3u);
    CHECK(((cMerged >> 25) & 0x7u) == 2u);
    CHECK(((cMerged >> 21) & 0xFu) == 8u);
    CHECK((cMerged & 0xFFu) == 0x80u);

    // Remote action flags1 merge rejects kDying (1) and kDead (2) lifeState so actions never spoof IsDead() without KillImpl.
    const uint32_t cMergedDying = MergeRemoteActionFlags1(0u, (1u << 21) | 0x00000040u);
    CHECK(((cMergedDying >> 21) & 0xFu) == 0u);
    CHECK((cMergedDying & 0xFFu) == 0x40u);
    const uint32_t cMergedDead = MergeRemoteActionFlags1(0u, (2u << 21) | 0x00000020u);
    CHECK(((cMergedDead >> 21) & 0xFu) == 0u);
    CHECK((cMergedDead & 0xFFu) == 0x20u);

    // Stale furniture ExitFurniture attempts enforce occupiedFurniture check, 2000ms cooldown, and max-2 attempt cap.
    double furnCooldownMs = 0.0;
    uint8_t furnAttempts = 0;
    CHECK_FALSE(ShouldAttemptStaleFurnitureExit(3, false, 16.0, furnCooldownMs, furnAttempts));
    CHECK(ShouldAttemptStaleFurnitureExit(3, true, 16.0, furnCooldownMs, furnAttempts));
    CHECK(furnAttempts == 1);
    // Repeated frames during cooldown must NOT re-trigger ExitFurniture.
    CHECK_FALSE(ShouldAttemptStaleFurnitureExit(3, true, 250.0, furnCooldownMs, furnAttempts));
    for (int i = 0; i < 6; ++i)
        CHECK_FALSE(ShouldAttemptStaleFurnitureExit(3, true, 250.0, furnCooldownMs, furnAttempts));
    CHECK(ShouldAttemptStaleFurnitureExit(3, true, 250.0, furnCooldownMs, furnAttempts));
    CHECK(furnAttempts == 2);
    // After kMaxFurnitureExitAttempts (2), never loop even once cooldown expires.
    for (int i = 0; i < 10; ++i)
        CHECK_FALSE(ShouldAttemptStaleFurnitureExit(3, true, 250.0, furnCooldownMs, furnAttempts));
    // Clearing sitSleepState resets attempts and cooldown.
    CHECK_FALSE(ShouldAttemptStaleFurnitureExit(0, false, 16.0, furnCooldownMs, furnAttempts));
    CHECK(furnAttempts == 0);
    CHECK(furnCooldownMs == 0.0);

    // Stuck live knockdown ragdoll recovers after >= 1500 ms sustained drift (>= 24u), or immediately on > 256u / teleport,
    // and enforces a 2000 ms cooldown so MoveTo can never fire every frame.
    double ragdollDriftMs = 0.0;
    double ragdollCooldownMs = 0.0;
    CHECK_FALSE(ShouldRecoverStuckKnockdownRagdoll(true, 3, true, 400.f * 400.f, 250.0, ragdollDriftMs, ragdollCooldownMs));
    CHECK_FALSE(ShouldRecoverStuckKnockdownRagdoll(false, 0, true, 400.f * 400.f, 250.0, ragdollDriftMs, ragdollCooldownMs));
    CHECK_FALSE(ShouldRecoverStuckKnockdownRagdoll(false, 2, false, 12.f * 12.f, 250.0, ragdollDriftMs, ragdollCooldownMs));
    for (int i = 0; i < 5; ++i)
        CHECK_FALSE(ShouldRecoverStuckKnockdownRagdoll(false, 2, false, 64.f * 64.f, 250.0, ragdollDriftMs, ragdollCooldownMs));
    CHECK(ShouldRecoverStuckKnockdownRagdoll(false, 2, false, 64.f * 64.f, 250.0, ragdollDriftMs, ragdollCooldownMs));
    CHECK(ragdollDriftMs == 0.0);
    // Immediate next frame even with >256u or teleport is blocked by cooldown.
    CHECK_FALSE(ShouldRecoverStuckKnockdownRagdoll(false, 2, false, 300.f * 300.f, 16.0, ragdollDriftMs, ragdollCooldownMs));
    CHECK_FALSE(ShouldRecoverStuckKnockdownRagdoll(false, 2, true, 300.f * 300.f, 250.0, ragdollDriftMs, ragdollCooldownMs));
    // Once cooldown expires, >256u or teleport can trigger recovery again.
    for (int i = 0; i < 7; ++i)
        CHECK_FALSE(ShouldRecoverStuckKnockdownRagdoll(false, 2, true, 300.f * 300.f, 250.0, ragdollDriftMs, ragdollCooldownMs));
    CHECK(ShouldRecoverStuckKnockdownRagdoll(false, 2, false, 300.f * 300.f, 250.0, ragdollDriftMs, ragdollCooldownMs));
    // Clearing knockState resets cooldown.
    CHECK_FALSE(ShouldRecoverStuckKnockdownRagdoll(false, 0, false, 0.f, 16.0, ragdollDriftMs, ragdollCooldownMs));
    CHECK(ragdollCooldownMs == 0.0);
    CHECK(ShouldRecoverStuckKnockdownRagdoll(false, 2, true, 16.f, 16.0, ragdollDriftMs, ragdollCooldownMs));
}

TEST_CASE("ActorNativeGuard enforces #69 loadedCellData, #645 essential zero-HP, and #334 mounted teleport guards", "[actor.native]")
{
    // #69: Non-player MoveTo requires a non-null, loaded target cell (loadedCellData != nullptr);
    // PlayerCharacter (0x14) routes through FastTravel and may target unloaded cells if non-null.
    CHECK_FALSE(CanMoveActorToCell(false, false, false));
    CHECK_FALSE(CanMoveActorToCell(false, true, false));
    CHECK(CanMoveActorToCell(false, true, true));
    CHECK_FALSE(CanMoveActorToCell(true, false, false));
    CHECK(CanMoveActorToCell(true, true, false));
    CHECK(CanMoveActorToCell(true, true, true));

    // #645: Zero-health broadcast must never invoke Kill() on players, essential NPCs, or already-dead actors
    // (owner-side decision since AUD-CMB-01).
    CHECK(ShouldKillRemoteOnZeroHealth(false, false, false, 0.f));
    CHECK(ShouldKillRemoteOnZeroHealth(false, false, false, -25.f));
    CHECK_FALSE(ShouldKillRemoteOnZeroHealth(false, false, false, 1.f));
    CHECK_FALSE(ShouldKillRemoteOnZeroHealth(true, false, false, 0.f));
    CHECK_FALSE(ShouldKillRemoteOnZeroHealth(false, true, false, 0.f));
    CHECK_FALSE(ShouldKillRemoteOnZeroHealth(false, false, true, 0.f));

    // AUD-CMB-01 (supersedes the #645 essential/player clamp): a non-owner never takes any living remote actor to
    // zero before ForceActorValue, ordinary NPCs included. Dead copies keep the value they are given.
    CHECK(RemoteHealthAfterChange(false, 0.f) == 1.f);
    CHECK(RemoteHealthAfterChange(false, -40.f) == 1.f);
    CHECK(RemoteHealthAfterChange(false, -10.f) == 1.f);
    CHECK(RemoteHealthAfterChange(false, 25.f) == 25.f);
    CHECK(RemoteHealthAfterChange(false, 0.5f) == 0.5f);
    CHECK(RemoteHealthAfterChange(true, 0.f) == 0.f);
    CHECK(RemoteHealthAfterChange(true, -10.f) == -10.f);

    // AUD-CMB-01/03: the local player's lethal hit on a living remote actor never runs the native lethal path
    // (no KillImpl, no remote essential bleedout, no forced death animation); everything else keeps the native path.
    CHECK_FALSE(ShouldApplyHitNatively(true, false, true));
    CHECK(ShouldApplyHitNatively(true, false, false));
    CHECK(ShouldApplyHitNatively(true, true, true));
    CHECK(ShouldApplyHitNatively(false, false, true));
    CHECK(ShouldApplyHitNatively(false, false, false));

    // EVB-NAT-06: Deferred spawn worldspace/cell gating allows unloaded exterior cells in the same worldspace
    // while rejecting interior cells and mismatched worldspaces.
    CHECK(ShouldSpawnDeferredRemoteActor(false, 0u, 0x9644u, 0u, true, 0u, 0x9644u, false));
    CHECK_FALSE(ShouldSpawnDeferredRemoteActor(false, 0u, 0x9644u, 0u, true, 0u, 0x9645u, false));
    // Exterior player (0x3C): reject resolved interior cell (worldspace 0) and resolved other worldspace (0x3D).
    CHECK_FALSE(ShouldSpawnDeferredRemoteActor(true, 0x3Cu, 0x9644u, 0u, true, 0u, 0x100u, true));
    CHECK_FALSE(ShouldSpawnDeferredRemoteActor(true, 0x3Cu, 0x9644u, 0u, true, 0x3Du, 0x200u, true));
    // Exterior player (0x3C): reject unloaded cell with known mismatched movement worldspace (0x3D).
    CHECK_FALSE(ShouldSpawnDeferredRemoteActor(true, 0x3Cu, 0x9644u, 0x3Du, false, 0u, 0x300u, true));
    // Exterior player (0x3C): allow unloaded exterior cell when in loaded grid and worldspace matches or is unknown.
    CHECK(ShouldSpawnDeferredRemoteActor(true, 0x3Cu, 0x9644u, 0x3Cu, false, 0u, 0x300u, true));
    CHECK(ShouldSpawnDeferredRemoteActor(true, 0x3Cu, 0x9644u, 0u, false, 0u, 0x300u, true));
    CHECK_FALSE(ShouldSpawnDeferredRemoteActor(true, 0x3Cu, 0x9644u, 0x3Cu, false, 0u, 0x300u, false));

    // #334: Peer teleportation requires a valid unmounted player and resolved target cell.
    CHECK(CanPlayerTeleportToPeer(true, false, true));
    CHECK_FALSE(CanPlayerTeleportToPeer(true, true, true));
    CHECK_FALSE(CanPlayerTeleportToPeer(false, false, true));
    CHECK_FALSE(CanPlayerTeleportToPeer(true, false, false));
}

TEST_CASE("ActorNativeGuard defers a temporary remote spawn whose native actor was lost (BUG-05)", "[actor.native]")
{
    using namespace ActorNativeGuard;
    // A remote player's temporary actor vanished during OnCharacterSpawn: keep the reliable spawn for RunSpawnUpdates.
    CHECK(ShouldDeferLostRemoteSpawn(true, true, false));
    // Static references are rediscovered and request assignment again; nothing to defer.
    CHECK_FALSE(ShouldDeferLostRemoteSpawn(false, true, false));
    // A disconnect or reconnect during the native calls invalidates the spawn.
    CHECK_FALSE(ShouldDeferLostRemoteSpawn(true, false, false));
    // A reentrant spawn already bound this server id: deferring would create a duplicate actor.
    CHECK_FALSE(ShouldDeferLostRemoteSpawn(true, true, true));
}

TEST_CASE("ActorNativeGuard never keeps or reuses a lost temporary spawn's form id (EVB-REV-BUG05-01 F1)", "[actor.native]")
{
    using namespace ActorNativeGuard;
    // 2026-12-05: FF000CF5 was lost by the player spawn and reused by a Noble NPC 2 ms later.
    CHECK(ShouldReleaseLostSpawnCache(0xFF000CF5u, 0xFF000CF5u));
    // The entity already moved on to another actor: leave its binding alone.
    CHECK_FALSE(ShouldReleaseLostSpawnCache(0xFF000D00u, 0xFF000CF5u));
    CHECK_FALSE(ShouldReleaseLostSpawnCache(0u, 0u));
    CHECK(IsTemporaryReferenceId(0xFF000CF5u));
    CHECK_FALSE(IsTemporaryReferenceId(0x0009B0DDu));
}

TEST_CASE("Native spawn provenance survives rediscovery without reviving old operation tickets", "[actor.native][spawn.claim]")
{
    ActorBindings::Registry bindings;
    constexpr uint32_t kServerId = 8;
    constexpr uint32_t kFormId = 0xFF000CF5;
    constexpr uint32_t kEpoch = 4;
    const CachedSpawnReference cCreated{21, kServerId, bindings.Session()};
    CHECK(cCreated.IsCurrent(kServerId, bindings.Session()));
    CHECK_FALSE(cCreated.IsCurrent(kServerId + 1, bindings.Session()));
    CHECK_FALSE((CachedSpawnReference{0, kServerId, bindings.Session()}.IsCurrent(kServerId, bindings.Session())));

    bindings.Bind(kServerId, kFormId, kEpoch);
    const auto cMaterialized = bindings.Capture(kServerId);
    REQUIRE(cMaterialized);
    REQUIRE(bindings.ChangeEpoch(kServerId, kEpoch + 1));
    CHECK(bindings.Validate(*cMaterialized, ActorBindings::Operation::MoveTo) == ActorBindings::Verdict::StaleEpoch);

    bindings.Invalidate(kServerId);
    CHECK(bindings.GenerationFor(kServerId) == 0);
    constexpr std::array<uint32_t, 1> cPending{1};
    const auto cMatches = [&](const uint32_t) { return cCreated.InstanceId == 21 && cCreated.IsCurrent(kServerId, bindings.Session()); };
    CHECK(FindPendingSpawnOwner(0u, cPending, cMatches, [] { return false; }) == 1u);
    bindings.Bind(kServerId, kFormId, kEpoch + 1);
    CHECK(bindings.Validate(*cMaterialized, ActorBindings::Operation::MoveTo) == ActorBindings::Verdict::StaleBinding);

    bindings.Reconnect();
    CHECK(FindPendingSpawnOwner(0u, cPending, cMatches, [] { return false; }) == 0u);
}

TEST_CASE("ActorNativeGuard lets a new spawn refresh a stuck pending remote actor (EVB-REV-BUG05-01 F2)", "[actor.native]")
{
    using namespace ActorNativeGuard;
    // Pending, never created (or out of deferred attempts): the server's next spawn must not be dropped.
    CHECK(ShouldRefreshPendingRemoteSpawn(true, false, false, false));
    // Created and waiting for 3D, or already bound to a form: keep the existing actor (no duplicate).
    CHECK_FALSE(ShouldRefreshPendingRemoteSpawn(true, false, true, false));
    CHECK_FALSE(ShouldRefreshPendingRemoteSpawn(true, true, false, false));
    // Fully spawned remote actors keep the existing "already spawned" behaviour.
    CHECK_FALSE(ShouldRefreshPendingRemoteSpawn(false, true, true, false));
    // N2: a spawn older than the pending entity's ownership epoch never replaces it.
    CHECK_FALSE(ShouldRefreshPendingRemoteSpawn(true, false, false, true));
}

TEST_CASE("A materialized actor takes precedence over every pending spawn claim", "[actor.native][spawn.claim]")
{
    constexpr uint32_t kNoOwner = 0;
    constexpr std::array<uint32_t, 2> cOrder{1, 2};
    constexpr std::array<uint32_t, 2> cReversed{2, 1};
    uint32_t resolutions = 0;
    const auto cResolve = [&](const uint32_t) {
        ++resolutions;
        return true;
    };

    CHECK(FindPendingSpawnOwner(kNoOwner, std::array<uint32_t, 0>{}, cResolve, [] { return true; }) == kNoOwner);
    CHECK(FindPendingSpawnOwner(kNoOwner, std::array<uint32_t, 1>{1}, cResolve, [] { return true; }) == kNoOwner);
    CHECK(FindPendingSpawnOwner(kNoOwner, cOrder, cResolve, [] { return true; }) == kNoOwner);
    CHECK(FindPendingSpawnOwner(kNoOwner, cReversed, cResolve, [] { return true; }) == kNoOwner);
    CHECK(resolutions == 0);

    bool materialized = false;
    const auto cMaterializeDuringResolve = [&](const uint32_t aEntity) {
        if (aEntity != 1)
            return false;
        materialized = true;
        return true;
    };
    CHECK(FindPendingSpawnOwner(kNoOwner, cOrder, cMaterializeDuringResolve, [&] { return materialized; }) == kNoOwner);
}

TEST_CASE("A discovered temporary keeps provenance across adoption and replacement of the remote role", "[actor.native][spawn.claim]")
{
    constexpr uint32_t kTemp = 0xFF000CF5;
    constexpr uint32_t kServerId = 8;
    constexpr uint32_t kSession = 2;
    const auto cAdopted = PreserveTemporarySpawnReference(kTemp, kServerId, kSession, 21, {});
    REQUIRE(cAdopted.IsCurrent(kServerId, kSession));
    CHECK(cAdopted.InstanceId == 21);

    const auto cNewRemoteOwner = PreserveTemporarySpawnReference(kTemp, kServerId, kSession, 21, cAdopted);
    CHECK(cNewRemoteOwner == cAdopted);
    const auto cReturnedFromLocalOwnership = PreserveTemporarySpawnReference(kTemp, kServerId, kSession, 21, {});
    CHECK(cReturnedFromLocalOwnership == cAdopted);
    CHECK_FALSE(PreserveTemporarySpawnReference(kTemp, kServerId, kSession + 1, 0, cAdopted).IsCurrent(kServerId, kSession + 1));
    CHECK_FALSE(PreserveTemporarySpawnReference(0x0009B0DD, kServerId, kSession, 21, cAdopted).IsCurrent(kServerId, kSession));
}

TEST_CASE("Only the original live creation can keep a recycled temporary FormID", "[actor.native][spawn.claim]")
{
    constexpr uint32_t kNoOwner = 0;
    constexpr uint32_t kRecycledForm = 0xFF000CF5;
    constexpr std::array<uint32_t, 2> cOrder{1, 2};
    constexpr std::array<uint32_t, 2> cReversed{2, 1};
    constexpr std::array<CachedSpawnReference, 3> cProofs{{{}, {17, 8, 2}, {21, 9, 2}}};
    const auto cHasOwner = [] { return false; };
    // The original actor disappeared before either pending claimant looked up the FormID.
    uint64_t liveInstanceId = 23;
    bool liveRemote = true;
    const auto cProvesCreation = [&](const uint32_t aEntity) {
        const auto& proof = cProofs[aEntity];
        return IsTemporaryReferenceId(kRecycledForm) && liveRemote && proof.InstanceId == liveInstanceId &&
               proof.IsCurrent(7 + aEntity, 2);
    };

    CHECK(FindPendingSpawnOwner(kNoOwner, std::array<uint32_t, 0>{}, cProvesCreation, cHasOwner) == kNoOwner);
    CHECK(FindPendingSpawnOwner(kNoOwner, cOrder, cProvesCreation, cHasOwner) == kNoOwner);
    CHECK(FindPendingSpawnOwner(kNoOwner, cReversed, cProvesCreation, cHasOwner) == kNoOwner);
    liveInstanceId = 21;
    CHECK(FindPendingSpawnOwner(kNoOwner, std::array<uint32_t, 1>{2}, cProvesCreation, cHasOwner) == 2);
    CHECK(FindPendingSpawnOwner(kNoOwner, cOrder, cProvesCreation, cHasOwner) == 2);
    CHECK(FindPendingSpawnOwner(kNoOwner, cReversed, cProvesCreation, cHasOwner) == 2);
    CHECK(FindPendingSpawnOwner(kNoOwner, cOrder, [](const uint32_t) { return true; }, cHasOwner) == kNoOwner);
    liveRemote = false;
    CHECK(FindPendingSpawnOwner(kNoOwner, cOrder, cProvesCreation, cHasOwner) == kNoOwner);
}

TEST_CASE("ActorNativeGuard restores weapon drawn state on refused forced action and gates remote corpse kill readiness", "[actor.native]")
{
    using namespace ActorNativeGuard;

    // #810 / EVB-REV-BATCH-A-01 F4a: Restore requested stable weapon state when an already-matching draw/sheathe
    // action is refused or unissued (trackedActionResult <= 0); any positive result means an action succeeded.
    CHECK(ShouldRestoreWeaponDrawnAfterForcedCall(true, -2));
    CHECK(ShouldRestoreWeaponDrawnAfterForcedCall(true, -1));
    CHECK(ShouldRestoreWeaponDrawnAfterForcedCall(true, 0));
    CHECK_FALSE(ShouldRestoreWeaponDrawnAfterForcedCall(true, 1));
    CHECK_FALSE(ShouldRestoreWeaponDrawnAfterForcedCall(true, 2));
    CHECK_FALSE(ShouldRestoreWeaponDrawnAfterForcedCall(false, -1));
    CHECK_FALSE(ShouldRestoreWeaponDrawnAfterForcedCall(false, 0));

    // 2c281fea: Defer WaitingFor3D while leveled NPC conform is still in flight.
    CHECK(ShouldDeferWaitingFor3DForLeveledConform(true));
    CHECK_FALSE(ShouldDeferWaitingFor3DForLeveledConform(false));

    // ffdeead1 / 1.7.104.0 KillImpl (37896): physical furniture exit + ragdoll require 3D, High process (0),
    // middleProcess, ready animation graph, and no pending leveled conform.
    CHECK(IsRemoteCorpseReadyToKill(true, true, 0, true, true, false));
    CHECK_FALSE(IsRemoteCorpseReadyToKill(false, true, 0, true, true, false));
    CHECK_FALSE(IsRemoteCorpseReadyToKill(true, false, 0, true, true, false));
    CHECK_FALSE(IsRemoteCorpseReadyToKill(true, true, 1, true, true, false));  // MiddleHigh
    CHECK_FALSE(IsRemoteCorpseReadyToKill(true, true, 2, true, true, false));  // MiddleLow
    CHECK_FALSE(IsRemoteCorpseReadyToKill(true, true, -1, true, true, false)); // Invalid
    CHECK_FALSE(IsRemoteCorpseReadyToKill(true, true, 0, false, true, false));
    CHECK_FALSE(IsRemoteCorpseReadyToKill(true, true, 0, true, false, false));
    CHECK_FALSE(IsRemoteCorpseReadyToKill(true, true, 0, true, true, true));
}

TEST_CASE("ActorNativeGuard bounds WaitingFor3D corpse readiness wait and defers remote reconcile safely (EVB-REV-BATCH-A-01 F1/F3)", "[actor.native]")
{
    using namespace ActorNativeGuard;

    // F1: Loaded corpse with unready process/graph defers, clamps single-frame hitches to 250 ms,
    // ignores invalid deltas, resets when 3D unloads or leveled conform starts, and falls back at 3000 ms.
    double waitedMs = 0.0;
    CHECK(DecideRemoteCorpseKillReadiness(true, true, 1, true, false, false, 5000.0, waitedMs) == RemoteCorpseKillDecision::Defer);
    CHECK(waitedMs == Approx(kRemoteCorpseKillMaxFrameMs));

    CHECK(DecideRemoteCorpseKillReadiness(true, true, 1, true, false, false, -10.0, waitedMs) == RemoteCorpseKillDecision::Defer);
    CHECK(DecideRemoteCorpseKillReadiness(true, true, 1, true, false, false, std::numeric_limits<double>::quiet_NaN(), waitedMs) == RemoteCorpseKillDecision::Defer);
    CHECK(DecideRemoteCorpseKillReadiness(true, true, 1, true, false, false, std::numeric_limits<double>::infinity(), waitedMs) == RemoteCorpseKillDecision::Defer);
    CHECK(waitedMs == Approx(kRemoteCorpseKillMaxFrameMs));

    // Unloading 3D or queuing leveled conform resets the timer so a distant/rebuilding actor does not time out.
    CHECK(DecideRemoteCorpseKillReadiness(false, true, 1, true, false, false, 100.0, waitedMs) == RemoteCorpseKillDecision::Defer);
    CHECK(waitedMs == Approx(0.0));
    CHECK(DecideRemoteCorpseKillReadiness(true, true, 1, true, false, false, 200.0, waitedMs) == RemoteCorpseKillDecision::Defer);
    CHECK(waitedMs == Approx(200.0));
    CHECK(DecideRemoteCorpseKillReadiness(true, true, 0, true, true, true, 200.0, waitedMs) == RemoteCorpseKillDecision::Defer);
    CHECK(waitedMs == Approx(0.0));

    // Becoming ready resets the timer and returns Ready immediately.
    CHECK(DecideRemoteCorpseKillReadiness(true, true, 1, true, false, false, 200.0, waitedMs) == RemoteCorpseKillDecision::Defer);
    CHECK(DecideRemoteCorpseKillReadiness(true, true, 0, true, true, false, 16.0, waitedMs) == RemoteCorpseKillDecision::Ready);
    CHECK(waitedMs == Approx(0.0));

    // Sustained loaded-3D unready state falls back cleanly at kRemoteCorpseKillReadyTimeoutMs (3000 ms).
    for (int i = 0; i < 11; ++i)
        CHECK(DecideRemoteCorpseKillReadiness(true, true, 1, true, false, false, 250.0, waitedMs) == RemoteCorpseKillDecision::Defer);
    CHECK(waitedMs == Approx(2750.0));
    CHECK(DecideRemoteCorpseKillReadiness(true, true, 1, true, false, false, 250.0, waitedMs) == RemoteCorpseKillDecision::FallbackTimeout);
    CHECK(waitedMs == Approx(kRemoteCorpseKillReadyTimeoutMs));

    // F3: ReconcileActorData on remote actors defers into WaitingFor3D when a leveled conform is pending
    // (living or dead) or when a remote corpse lacks 3D or high-process/graph readiness, never for local owners.
    CHECK_FALSE(ShouldDeferRemoteReconcileToWaitingFor3D(true, false, true, false, false, true));
    CHECK(ShouldDeferRemoteReconcileToWaitingFor3D(false, true, false, false, true, true));
    CHECK(ShouldDeferRemoteReconcileToWaitingFor3D(false, true, true, true, true, true));
    CHECK(ShouldDeferRemoteReconcileToWaitingFor3D(false, false, true, false, false, false));
    CHECK(ShouldDeferRemoteReconcileToWaitingFor3D(false, true, true, false, false, false));
    CHECK_FALSE(ShouldDeferRemoteReconcileToWaitingFor3D(false, true, true, false, true, false));
    CHECK_FALSE(ShouldDeferRemoteReconcileToWaitingFor3D(false, true, true, true, false, false));
    CHECK_FALSE(ShouldDeferRemoteReconcileToWaitingFor3D(false, true, false, false, false, false));
}

TEST_CASE("ActorNativeGuard gates LoadCell deferred form init and foreign worldspace/interior remote moves", "[actor.native]")
{
    using namespace ActorNativeGuard;

    // f1554ea6 (verified on SE 1.7.104.0): flush BGSSaveLoadGame::InitDeferredForms only when singleton exists
    // and none of kLoading (1<<1), kInitingForms (1<<3), or kDeferInitForms (1<<4) are set.
    CHECK(ShouldInitDeferredFormsAfterLoadCell(true, 0u));
    CHECK(ShouldInitDeferredFormsAfterLoadCell(true, 1u << 0));
    CHECK(ShouldInitDeferredFormsAfterLoadCell(true, 1u << 2));
    CHECK_FALSE(ShouldInitDeferredFormsAfterLoadCell(false, 0u));
    CHECK_FALSE(ShouldInitDeferredFormsAfterLoadCell(true, kSaveLoadLoadingFlag));
    CHECK_FALSE(ShouldInitDeferredFormsAfterLoadCell(true, kSaveLoadInitingFormsFlag));
    CHECK_FALSE(ShouldInitDeferredFormsAfterLoadCell(true, kSaveLoadDeferInitFormsFlag));
    CHECK_FALSE(ShouldInitDeferredFormsAfterLoadCell(true, kSaveLoadLoadingFlag | kSaveLoadDeferInitFormsFlag));

    // 6edab7bb: skip moving non-player actors to an exterior worldspace the local player isn't in,
    // while allowing same-worldspace moves and local PlayerCharacter (0x14) teleports.
    CHECK(ShouldSkipMoveToOtherWorldSpace(false, true, true, false));
    CHECK(ShouldSkipMoveToOtherWorldSpace(false, true, false, false));
    CHECK_FALSE(ShouldSkipMoveToOtherWorldSpace(false, true, true, true));
    CHECK_FALSE(ShouldSkipMoveToOtherWorldSpace(false, false, true, false));
    CHECK_FALSE(ShouldSkipMoveToOtherWorldSpace(true, true, true, false));
    CHECK_FALSE(ShouldSkipMoveToOtherWorldSpace(true, true, false, false));

    // bbb4c994 / EVB-REV-BATCH-B-01 F1: fail closed on interior assignments whenever the local player has no
    // attached cell, the target interior cell could not be resolved (0), or it differs from the player's cell.
    CHECK(ShouldSkipAssignedRemoteInteriorMove(false, true, 0x165A8u, 0x165A9u));
    CHECK(ShouldSkipAssignedRemoteInteriorMove(false, true, 0u, 0x165A9u));
    CHECK(ShouldSkipAssignedRemoteInteriorMove(false, true, 0u, 0u));
    CHECK(ShouldSkipAssignedRemoteInteriorMove(false, false, 0x165A8u, 0u));
    CHECK(ShouldSkipAssignedRemoteInteriorMove(false, false, 0u, 0u));
    CHECK_FALSE(ShouldSkipAssignedRemoteInteriorMove(false, true, 0x165A9u, 0x165A9u));
    CHECK_FALSE(ShouldSkipAssignedRemoteInteriorMove(true, true, 0x165A8u, 0x165A9u));
    CHECK_FALSE(ShouldSkipAssignedRemoteInteriorMove(true, false, 0x165A8u, 0u));

    // 869aa9ea: quantize HUD health percentage upward to whole [0, 100] so 0 still means dead,
    // fractional combat regen does not redraw every tick, and non-finite/negative/over-100 values are bounded.
    CHECK(QuantizeHealthPercent(0.f) == Approx(0.f));
    CHECK(QuantizeHealthPercent(-5.f) == Approx(0.f));
    CHECK(QuantizeHealthPercent(std::numeric_limits<float>::quiet_NaN()) == Approx(0.f));
    CHECK(QuantizeHealthPercent(std::numeric_limits<float>::infinity()) == Approx(0.f));
    CHECK(QuantizeHealthPercent(-std::numeric_limits<float>::infinity()) == Approx(0.f));
    CHECK(QuantizeHealthPercent(0.01f) == Approx(1.f));
    CHECK(QuantizeHealthPercent(0.4f) == Approx(1.f));
    CHECK(QuantizeHealthPercent(50.f) == Approx(50.f));
    CHECK(QuantizeHealthPercent(99.01f) == Approx(100.f));
    CHECK(QuantizeHealthPercent(100.f) == Approx(100.f));
    CHECK(QuantizeHealthPercent(135.f) == Approx(100.f));

    // QA-DEF-02: weapon drawn cache advances only when transport admits DrawWeaponRequest.
    CHECK(NextAdmittedWeaponDrawnState(false, true, true));
    CHECK_FALSE(NextAdmittedWeaponDrawnState(false, true, false));
    CHECK_FALSE(NextAdmittedWeaponDrawnState(true, false, true));
    CHECK(NextAdmittedWeaponDrawnState(true, false, false));

    // QA-DEF-03: retry refused DeclineGrant while entity is destroyed or still non-owner at <= declined epoch;
    // stop once the server advances past declined epoch or the client locally owns that exact epoch.
    CHECK(ShouldRetryPendingOwnershipDecline(false, false, 0u, 3u));
    CHECK(ShouldRetryPendingOwnershipDecline(true, false, 3u, 3u));
    CHECK(ShouldRetryPendingOwnershipDecline(true, false, 2u, 3u));
    CHECK(ShouldRetryPendingOwnershipDecline(true, true, 2u, 3u));
    CHECK_FALSE(ShouldRetryPendingOwnershipDecline(true, true, 3u, 3u));
    CHECK_FALSE(ShouldRetryPendingOwnershipDecline(true, false, 4u, 3u));
    CHECK_FALSE(ShouldRetryPendingOwnershipDecline(true, true, 4u, 3u));
}

TEST_CASE("Temporary references require the exact actor instance even after numeric identity reuse", "[actor.native][spawn.claim]")
{
    constexpr uint64_t cFirst = 21;
    constexpr uint64_t cAfterHandleWrap = (uint64_t{1} << 32) + cFirst;
    CHECK(IsSameNativeInstance(cFirst, cFirst));
    CHECK_FALSE(IsSameNativeInstance(cFirst, cAfterHandleWrap));
    CHECK_FALSE(IsSameNativeInstance(0, 0));
    CHECK_FALSE(IsSameNativeInstance(cFirst, 0));

    const auto countChanges = [](uint64_t aTracked, const std::array<uint64_t, 2>& acVisitors, uint64_t aCanonical) {
        unsigned int changes = 0;
        for (const uint64_t observed : acVisitors)
        {
            if (aTracked != observed && IsSameNativeInstance(observed, aCanonical))
            {
                aTracked = observed;
                ++changes;
            }
        }
        CHECK(aTracked == aCanonical);
        return changes;
    };
    CHECK(countChanges(cFirst, {cFirst, cAfterHandleWrap}, cAfterHandleWrap) == 1);
    CHECK(countChanges(cFirst, {cAfterHandleWrap, cFirst}, cAfterHandleWrap) == 1);
    CHECK(countChanges(cAfterHandleWrap, {cFirst, cAfterHandleWrap}, cAfterHandleWrap) == 0);
}

TEST_CASE("Moving a GamePtr transfers its native reference once", "[actor.native][spawn.claim]")
{
    struct TestActor
    {
        struct RefCount
        {
            int Count{};
            void IncRef() noexcept { ++Count; }
            void DecRefHandle() noexcept { --Count; }
        } handleRefObject;
    } actor;

    {
        GamePtr<TestActor> from(&actor);
        REQUIRE(actor.handleRefObject.Count == 1);
        GamePtr<TestActor> to(std::move(from));
        CHECK(*from == nullptr);
        CHECK(*to == &actor);
        CHECK(actor.handleRefObject.Count == 1);
    }
    CHECK(actor.handleRefObject.Count == 0);
}

TEST_CASE("ActorNativeGuard allows dead remote SetPosition and converges settled corpses cleanly (STAB-026)", "[actor.native][stab026]")
{
    // Living non-overridden remote actors still block engine SetPosition; dead remote actors allow it
    // so Havok ragdoll post-physics keeps TESObjectREFR::position coupled to the resting pelvis.
    CHECK(ShouldBlockRemoteSetPosition(true, false, false));
    CHECK_FALSE(ShouldBlockRemoteSetPosition(true, true, false));
    CHECK_FALSE(ShouldBlockRemoteSetPosition(true, false, true));
    CHECK_FALSE(ShouldBlockRemoteSetPosition(false, false, false));
    CHECK_FALSE(ShouldBlockRemoteSetPosition(false, true, false));

    double stableMs = 0.0;
    double cooldownMs = 0.0;
    uint8_t attempts = 0;

    // First dead sample seeds previous target and does not fire immediately.
    CHECK_FALSE(ShouldConvergeSettledCorpse(true, 60.f * 60.f, 0.f, false, 200.0, stableMs, cooldownMs, attempts));
    CHECK(stableMs == Approx(0.0));
    CHECK(attempts == 0);

    // Owner ragdoll still moving (> 4u step) resets stability timer.
    CHECK_FALSE(ShouldConvergeSettledCorpse(true, 60.f * 60.f, 10.f * 10.f, true, 200.0, stableMs, cooldownMs, attempts));
    CHECK(stableMs == Approx(0.0));

    // Owner settles (step <= 4u): frame hitch is clamped to 250 ms, so it takes 6 frames to reach 1500 ms.
    CHECK_FALSE(ShouldConvergeSettledCorpse(true, 60.f * 60.f, 1.f, true, 1000.0, stableMs, cooldownMs, attempts));
    CHECK(stableMs == Approx(250.0));
    for (int i = 0; i < 4; ++i)
        CHECK_FALSE(ShouldConvergeSettledCorpse(true, 60.f * 60.f, 1.f, true, 250.0, stableMs, cooldownMs, attempts));
    CHECK(ShouldConvergeSettledCorpse(true, 60.f * 60.f, 1.f, true, 250.0, stableMs, cooldownMs, attempts));
    CHECK(attempts == 1);
    CHECK(cooldownMs == Approx(kCorpseConvergeCooldownMs));

    // Cooldown prevents per-frame MoveTo spam (1 tick of 250 ms leaves 1750 ms remaining).
    CHECK_FALSE(ShouldConvergeSettledCorpse(true, 60.f * 60.f, 0.f, true, 250.0, stableMs, cooldownMs, attempts));
    CHECK(attempts == 1);

    // After the remaining 1750 ms (6 * 250 ms = 1500 ms -> still cooling; 7th 250 ms -> fires retry 2).
    for (int i = 0; i < 6; ++i)
        CHECK_FALSE(ShouldConvergeSettledCorpse(true, 60.f * 60.f, 0.f, true, 250.0, stableMs, cooldownMs, attempts));
    CHECK(ShouldConvergeSettledCorpse(true, 60.f * 60.f, 0.f, true, 250.0, stableMs, cooldownMs, attempts));
    CHECK(attempts == 2);

    // Retry 3 fires after full 2000 ms cooldown (7 * 250 ms cooling, 8th 250 ms fires).
    for (int i = 0; i < 7; ++i)
        CHECK_FALSE(ShouldConvergeSettledCorpse(true, 60.f * 60.f, 0.f, true, 250.0, stableMs, cooldownMs, attempts));
    CHECK(ShouldConvergeSettledCorpse(true, 60.f * 60.f, 0.f, true, 250.0, stableMs, cooldownMs, attempts));
    CHECK(attempts == 3);

    // Attempt cap (3) stops further retries even after cooldown elapses.
    for (int i = 0; i < 10; ++i)
        CHECK_FALSE(ShouldConvergeSettledCorpse(true, 60.f * 60.f, 0.f, true, 250.0, stableMs, cooldownMs, attempts));
    CHECK(attempts == kMaxCorpseConvergeAttempts);

    // If the owner moves the corpse again (e.g., shout/drag > 4u), attempts reset so it can re-converge after settling.
    CHECK_FALSE(ShouldConvergeSettledCorpse(true, 80.f * 80.f, 20.f * 20.f, true, 16.0, stableMs, cooldownMs, attempts));
    CHECK(attempts == 0);
    CHECK(stableMs == Approx(0.0));

    // Within convergence tolerance (<= 24u), no MoveTo fires even when settled.
    for (int i = 0; i < 5; ++i)
        CHECK_FALSE(ShouldConvergeSettledCorpse(true, 12.f * 12.f, 0.f, true, 250.0, stableMs, cooldownMs, attempts));
    CHECK(attempts == 0);

    // Non-finite, negative, and oversized cross-cell (> 4096u) distances are rejected safely (EVB-REV-V1-STAB026-01 F2).
    stableMs = 1500.0;
    CHECK_FALSE(ShouldConvergeSettledCorpse(true, std::numeric_limits<float>::quiet_NaN(), 0.f, true, 250.0, stableMs, cooldownMs, attempts));
    CHECK(stableMs == Approx(0.0));
    stableMs = 1500.0;
    CHECK_FALSE(ShouldConvergeSettledCorpse(true, -1.f, 0.f, true, 250.0, stableMs, cooldownMs, attempts));
    CHECK(stableMs == Approx(0.0));
    stableMs = 1500.0;
    CHECK_FALSE(ShouldConvergeSettledCorpse(true, 5000.f * 5000.f, 0.f, true, 250.0, stableMs, cooldownMs, attempts));
    CHECK(stableMs == Approx(0.0));
    CHECK(attempts == 0);

    // Slow cumulative slope slide (> 4u total against settle anchor) resets settling rather than firing prematurely (F3).
    float anchorX = 0.f;
    float currentX = 0.f;
    for (int i = 0; i < 10; ++i)
    {
        currentX += 2.f; // 2u per step: exceeds 4u anchor after 3 steps (6u)
        const float cFromAnchorSq = (currentX - anchorX) * (currentX - anchorX);
        if (cFromAnchorSq > kCorpseTargetStillRadiusSq)
            anchorX = currentX;
        CHECK_FALSE(ShouldConvergeSettledCorpse(true, 100.f * 100.f, cFromAnchorSq, true, 250.0, stableMs, cooldownMs, attempts));
    }
    CHECK(attempts == 0);

    // Resurrection (!aIsDead) resets all corpse convergence state.
    stableMs = 500.0;
    cooldownMs = 1000.0;
    attempts = 2;
    CHECK_FALSE(ShouldConvergeSettledCorpse(false, 100.f * 100.f, 0.f, true, 16.0, stableMs, cooldownMs, attempts));
    CHECK(stableMs == Approx(0.0));
    CHECK(cooldownMs == Approx(0.0));
    CHECK(attempts == 0);
}

TEST_CASE("ActorNativeGuard enforces Astra C2 deferred 3D-absent death, C3 killer credit, and STAB-028 drop hook policy", "[actor.native][combat][stab028]")
{
    // Astra C2: defer immediate NotifyDeathStateChange(IsDead=true) only when bound remote actor lacks 3D and is not already dead.
    CHECK(ShouldDeferRemoteDeathWithout3D(true, true, false, false));
    CHECK_FALSE(ShouldDeferRemoteDeathWithout3D(true, true, false, true));
    CHECK_FALSE(ShouldDeferRemoteDeathWithout3D(true, true, true, false));
    CHECK_FALSE(ShouldDeferRemoteDeathWithout3D(true, false, false, false));
    CHECK_FALSE(ShouldDeferRemoteDeathWithout3D(false, true, false, false));

    // Astra C3: preserve deferred local killer credit only for the exact non-zero ownership epoch.
    CHECK(ShouldCreditDeferredRemoteKiller(true, 4u, 4u));
    CHECK_FALSE(ShouldCreditDeferredRemoteKiller(false, 4u, 4u));
    CHECK_FALSE(ShouldCreditDeferredRemoteKiller(true, 3u, 4u));
    CHECK_FALSE(ShouldCreditDeferredRemoteKiller(true, 0u, 0u));

    // STAB-028: mark RemoveItem as a drop only for Actor references with ITEM_REMOVE_REASON::kDropping.
    CHECK(ShouldMarkRemoveItemAsDrop(true, true));
    CHECK_FALSE(ShouldMarkRemoveItemAsDrop(true, false));
    CHECK_FALSE(ShouldMarkRemoveItemAsDrop(false, true));
    CHECK_FALSE(ShouldMarkRemoveItemAsDrop(false, false));
}

TEST_CASE("ActorNativeGuard enforces INV-I3 override emission suppression and post-call effective transfer deltas", "[actor.native][inventory][invi3]")
{
    CHECK(ShouldEmitInventoryHookEvent(false));
    CHECK_FALSE(ShouldEmitInventoryHookEvent(true));

    // Exact two-leg transfer: 5 -> 3 on source (-2), 1 -> 3 on target (+2) for req=2
    const auto exact = ComputeEffectiveTransferDeltas(5, 3, 1, 3, 2, true);
    CHECK(exact.SourceDelta == -2);
    CHECK(exact.TargetDelta == 2);
    CHECK_FALSE(exact.IsPartialSource);
    CHECK_FALSE(exact.IsPartialTarget);

    // Partial removal/addition: requested 5, source only had 2 (2 -> 0), target gained 2 (0 -> 2)
    const auto partial = ComputeEffectiveTransferDeltas(2, 0, 0, 2, 5, true);
    CHECK(partial.SourceDelta == -2);
    CHECK(partial.TargetDelta == 2);
    CHECK(partial.IsPartialSource);
    CHECK(partial.IsPartialTarget);

    // Source removed 3, target Add silently dropped 1 (e.g., quest/container filter) -> target partial!
    const auto asym = ComputeEffectiveTransferDeltas(4, 1, 0, 2, 3, true);
    CHECK(asym.SourceDelta == -3);
    CHECK(asym.TargetDelta == 2);
    CHECK_FALSE(asym.IsPartialSource);
    CHECK(asym.IsPartialTarget);

    // Single-leg removal (no target ref)
    const auto single = ComputeEffectiveTransferDeltas(3, 2, 0, 0, 1, false);
    CHECK(single.SourceDelta == -1);
    CHECK(single.TargetDelta == 0);
    CHECK_FALSE(single.IsPartialSource);
    CHECK_FALSE(single.IsPartialTarget);
}
