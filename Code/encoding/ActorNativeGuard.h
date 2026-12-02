#pragma once

#include <cstdint>

namespace ActorNativeGuard
{
// Verified against Skyrim SE 1.7.104.0 (docs-everbound/EVB-ENG-06-contratos-dragao-mobilia-carruagem-ragdoll.md):
// - ActorState::flags1 sitSleepState (bits 14..17, ID 54711 / 38697 / 37905 / 37313)
// - ActorState::flags1 flyState (bits 18..20, ID 54925)
// - ActorState::flags1 knockState (bits 25..27, ID 39895)
inline constexpr float kFurnitureDriftRadiusSq = 128.f * 128.f;
inline constexpr float kFurnitureStaleDriftMinSq = 24.f * 24.f;
inline constexpr double kFurnitureStaleSeatRecoveryMs = 1500.0;
inline constexpr double kFurnitureStaleSeatMaxStepMs = 250.0;
inline constexpr float kRedundantMoveToRadiusSq = 24.f * 24.f;
inline constexpr float kCorpseRagdollDriftRadiusSq = 256.f * 256.f;
inline constexpr double kKnockdownStaleRecoveryMs = 1500.0;
inline constexpr float kGroundTeleportDistance = 1024.f;
inline constexpr float kDragonFlightTeleportDistance = 4096.f;
// Engine-managed ActorState::flags1 bitfields (1.7.104.0): sitSleepState (bits 14..17) | knockState (bits 25..27).
inline constexpr uint32_t kEngineManagedFlags1Mask = 0x0003C000u | 0x0E000000u;

enum class RemoteActionDecision : uint8_t
{
    Apply = 0,
    Defer,
    DiscardDead
};

enum class DeathReconcileOrder : uint8_t
{
    None = 0,
    RespawnFirst,
    KillAfter
};

enum class MountReadiness : uint8_t
{
    Ready = 0,
    DeadActor,
    Missing3D,
    RiderSeated,
    RiderKnocked
};

/**
 * @brief Validates native preconditions of Actor::InitiateMountPackage (1.7.104.0 ID 37905).
 *
 * ID 37905 checks sitSleepState == 0 (& 0x3C000) and requires live, 3D-loaded rider and mount actors.
 */
[[nodiscard]] inline constexpr MountReadiness CheckRemoteMountReadiness(
    const bool aRiderDead, const bool aMountDead, const bool aHasRider3D, const bool aHasMount3D,
    const uint32_t aRiderSitSleepState, const uint32_t aRiderKnockState) noexcept
{
    if (aRiderDead || aMountDead)
        return MountReadiness::DeadActor;
    if (!aHasRider3D || !aHasMount3D)
        return MountReadiness::Missing3D;
    if (aRiderSitSleepState != 0)
        return MountReadiness::RiderSeated;
    if (aRiderKnockState != 0)
        return MountReadiness::RiderKnocked;
    return MountReadiness::Ready;
}

/**
 * @brief Returns true when small in-cell position drift should not overwrite a seated/carriage actor's marker pose.
 */
[[nodiscard]] inline constexpr bool ShouldSuppressFurnitureDriftPosition(
    const uint32_t aSitSleepState, const bool aIsTeleport, const float aDistanceSq) noexcept
{
    return aSitSleepState != 0 && !aIsTeleport && aDistanceSq <= kFurnitureDriftRadiusSq;
}

/**
 * @brief Bounded stale-seat recovery variant of ShouldSuppressFurnitureDriftPosition (EVB-ENG-08 / N29).
 *
 * Suppresses marker jitter (< 24u) and brief drift (<= 128u), but releases ForcePosition if a replica
 * retains a stale sitSleepState != 0 while drifting 24u..128u continuously for >= 1500 ms.
 */
[[nodiscard]] inline constexpr bool ShouldSuppressFurnitureDriftPositionWithRecovery(
    const uint32_t aSitSleepState, const bool aIsTeleport, const float aDistanceSq,
    const double aDeltaMs, double& aAccumulatedDriftMs) noexcept
{
    if (aSitSleepState == 0 || aIsTeleport || aDistanceSq > kFurnitureDriftRadiusSq)
    {
        aAccumulatedDriftMs = 0.0;
        return false;
    }

    if (aDistanceSq < kFurnitureStaleDriftMinSq)
    {
        aAccumulatedDriftMs = 0.0;
        return true;
    }

    const double cClampedDeltaMs = aDeltaMs > 0.0 ? (aDeltaMs < kFurnitureStaleSeatMaxStepMs ? aDeltaMs : kFurnitureStaleSeatMaxStepMs) : 0.0;
    aAccumulatedDriftMs += cClampedDeltaMs;
    if (aAccumulatedDriftMs >= kFurnitureStaleSeatRecoveryMs)
    {
        aAccumulatedDriftMs = kFurnitureStaleSeatRecoveryMs;
        return false;
    }

    return true;
}

/**
 * @brief Guards against redundant same-cell MoveTo/ForceState (1.7.104.0 ID 37313) ejecting a seated/carriage actor.
 *
 * ID 37313 invokes Actor::ExitFurniture (ID 38697) whenever sitSleepState != 0. Skip redundant same-cell MoveTo
 * calls within furniture marker tolerance while allowing genuine cross-cell or long-distance teleports.
 */
[[nodiscard]] inline constexpr bool ShouldSkipRemoteMoveToForFurniture(
    const uint32_t aSitSleepState, const bool aSameCell, const float aDistanceSq) noexcept
{
    return aSitSleepState != 0 && aSameCell && aDistanceSq <= kFurnitureDriftRadiusSq;
}

/**
 * @brief Extended exterior grid radius check for dragons, combining behavior graph detection and 1.7.104.0 flyState (ID 54925).
 */
[[nodiscard]] inline constexpr bool UseExtendedDragonGrid(const bool aIsDragonBehavior, const uint32_t aFlyState) noexcept
{
    return aIsDragonBehavior || aFlyState != 0;
}

/**
 * @brief Returns the snapshot teleport cutoff distance for interpolation: airborne dragons traverse larger
 * distances between snapshots than grounded actors and should interpolate rather than freeze-and-snap.
 */
[[nodiscard]] inline constexpr float TeleportDistanceForActor(const bool aIsDragonBehavior, const uint32_t aFlyState) noexcept
{
    return (aIsDragonBehavior && aFlyState != 0) ? kDragonFlightTeleportDistance : kGroundTeleportDistance;
}

/**
 * @brief Suppresses per-frame ForcePosition/SetRotation jitter on settled corpses (STAB-026/027) and actively
 * knocked/ragdolled actors (1.7.104.0 knockState, ID 39895) unless a large displacement or teleport occurred.
 */
[[nodiscard]] inline constexpr bool ShouldSuppressCorpseOrRagdollPose(
    const bool aIsDead, const uint32_t aKnockState, const bool aIsTeleport, const float aDistanceSq) noexcept
{
    return (aIsDead || aKnockState != 0) && !aIsTeleport && aDistanceSq <= kCorpseRagdollDriftRadiusSq;
}

/**
 * @brief Gates remote ForceAction replay against confirmed death (prevents overwriting lifeState/forcing
 * animations on corpses) and 3D/animation-graph readiness.
 */
[[nodiscard]] inline constexpr RemoteActionDecision CheckRemoteActionReadiness(
    const bool aIsDead, const bool aHas3D, const bool aGraphReady) noexcept
{
    if (aIsDead)
        return RemoteActionDecision::DiscardDead;
    if (!aHas3D || !aGraphReady)
        return RemoteActionDecision::Defer;
    return RemoteActionDecision::Apply;
}

/**
 * @brief Orders death-state reconciliation relative to SetActorInventory: Respawn() calls Resurrect()+Reset(),
 * which wipes equipment if executed after SetActorInventory, whereas Kill() must follow inventory application
 * so corpses retain their synced loot/worn gear.
 */
[[nodiscard]] inline constexpr DeathReconcileOrder GetDeathReconcileOrder(
    const bool aLocalDead, const bool aServerDead, const bool aIsLocalOwner) noexcept
{
    if (aLocalDead == aServerDead)
        return DeathReconcileOrder::None;
    if (aServerDead)
        return DeathReconcileOrder::KillAfter;
    return aIsLocalOwner ? DeathReconcileOrder::None : DeathReconcileOrder::RespawnFirst;
}

/**
 * @brief Verified 1.7.104.0 Actor::KillImpl (vtable 0x10E, VA 0x1406a9e50) skips Havok ragdoll activation
 * (FUN_14104cb90) whenever Get3D() == nullptr, leaving dead actors upright with "[E] Search".
 * Always defer spawn/reconcile Kill() until WaitingFor3D observes GetNiNode() != nullptr.
 */
[[nodiscard]] inline constexpr bool ShouldDeferKillUntil3D(const bool aHas3D) noexcept
{
    return !aHas3D;
}

/**
 * @brief Never apply SetWeaponDrawnEx / cached weapon draw updates onto dead actors, which forces
 * DrawWeaponMagicHands and snaps corpses upright into combat stance.
 */
[[nodiscard]] inline constexpr bool ShouldApplyWeaponDraw(const bool aActorIsDead, const bool aServerIsDead) noexcept
{
    return !aActorIsDead && !aServerIsDead;
}

/**
 * @brief Skips redundant same-cell MoveTo (ID 56626 -> ForceState ID 37313) when an actor with loaded 3D
 * is already within marker/placement tolerance in the target cell, preventing cell-entry assignment from
 * detaching ambush actors off ceiling perches (e.g. Bleak Falls Barrow Frostbite Spider 3A1E1) or furniture.
 */
[[nodiscard]] inline constexpr bool ShouldSkipRedundantSameCellMoveTo(
    const bool aSameCell, const bool aHas3D, const uint32_t aSitSleepState, const float aDistanceSq) noexcept
{
    if (!aSameCell || !aHas3D)
        return false;
    return aDistanceSq <= kRedundantMoveToRadiusSq ||
           ShouldSkipRemoteMoveToForFurniture(aSitSleepState, aSameCell, aDistanceSq);
}

/**
 * @brief Merges remote ActionEvent::State1 into local ActorState::flags1 while preserving engine-managed
 * sitSleepState (bits 14..17) and knockState (bits 25..27) so stale network action snapshots cannot spoof
 * Havok ragdoll or furniture occupancy without the matching local controller state.
 */
[[nodiscard]] inline constexpr uint32_t MergeRemoteActionFlags1(
    const uint32_t aLocalFlags1, const uint32_t aRemoteFlags1) noexcept
{
    return (aLocalFlags1 & kEngineManagedFlags1Mask) | (aRemoteFlags1 & ~kEngineManagedFlags1Mask);
}

/**
 * @brief Detects when a LIVE remote actor (e.g. a player knocked down by a dungeon trap) is stuck in
 * Havok knockdown (knockState != 0) after the owner has stood up and moved away (>= 24u for >= 1500 ms,
 * > 256u, or teleported). Never fires on dead corpses.
 */
[[nodiscard]] inline constexpr bool ShouldRecoverStuckKnockdownRagdoll(
    const bool aIsDead, const uint32_t aKnockState, const bool aIsTeleport, const float aDistanceSq,
    const double aDeltaMs, double& aAccumulatedDriftMs) noexcept
{
    if (aIsDead || aKnockState == 0)
    {
        aAccumulatedDriftMs = 0.0;
        return false;
    }

    if (aIsTeleport || aDistanceSq > kCorpseRagdollDriftRadiusSq)
    {
        aAccumulatedDriftMs = 0.0;
        return true;
    }

    if (aDistanceSq < kFurnitureStaleDriftMinSq)
    {
        aAccumulatedDriftMs = 0.0;
        return false;
    }

    const double cClampedDeltaMs = aDeltaMs > 0.0 ? (aDeltaMs < kFurnitureStaleSeatMaxStepMs ? aDeltaMs : kFurnitureStaleSeatMaxStepMs) : 0.0;
    aAccumulatedDriftMs += cClampedDeltaMs;
    if (aAccumulatedDriftMs >= kKnockdownStaleRecoveryMs)
    {
        aAccumulatedDriftMs = 0.0;
        return true;
    }

    return false;
}
} // namespace ActorNativeGuard
