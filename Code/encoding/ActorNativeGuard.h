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
inline constexpr double kFurnitureExitCooldownMs = 2000.0;
inline constexpr uint8_t kMaxFurnitureExitAttempts = 2;
inline constexpr float kRedundantMoveToRadiusSq = 24.f * 24.f;
inline constexpr float kCorpseRagdollDriftRadiusSq = 256.f * 256.f;
inline constexpr double kKnockdownStaleRecoveryMs = 1500.0;
inline constexpr double kRagdollRecoveryCooldownMs = 2000.0;
inline constexpr float kGroundTeleportDistance = 1024.f;
inline constexpr float kDragonFlightTeleportDistance = 4096.f;
// Engine-managed ActorState::flags1 bitfields (1.7.104.0): sitSleepState (bits 14..17) | knockState (bits 25..27).
inline constexpr uint32_t kEngineManagedFlags1Mask = 0x0003C000u | 0x0E000000u;
inline constexpr uint32_t kLifeStateFlags1Mask = 0x01E00000u;
inline constexpr uint32_t kLifeStateDying = 1u;
inline constexpr uint32_t kLifeStateDead = 2u;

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
 * sitSleepState (bits 14..17) and knockState (bits 25..27), and rejecting remote kDying/kDead lifeState
 * bits (1 or 2) so network actions cannot spoof IsDead() == true without KillImpl/ragdoll.
 */
[[nodiscard]] inline constexpr uint32_t MergeRemoteActionFlags1(
    const uint32_t aLocalFlags1, const uint32_t aRemoteFlags1) noexcept
{
    uint32_t preserveMask = kEngineManagedFlags1Mask;
    const uint32_t cRemoteLifeState = (aRemoteFlags1 & kLifeStateFlags1Mask) >> 21u;
    if (cRemoteLifeState == kLifeStateDying || cRemoteLifeState == kLifeStateDead)
        preserveMask |= kLifeStateFlags1Mask;
    return (aLocalFlags1 & preserveMask) | (aRemoteFlags1 & ~preserveMask);
}

/**
 * @brief Gates stale-furniture ExitFurniture(true) attempts with a cooldown and attempt cap so
 * InterpolationSystem never enters a 60Hz native-call loop if a replica's sitSleepState does not
 * synchronously clear (e.g. non-furniture ambush or deferred exit).
 */
[[nodiscard]] inline constexpr bool ShouldAttemptStaleFurnitureExit(
    const uint32_t aSitSleepState, const bool aHasOccupiedFurniture, const double aDeltaMs,
    double& aCooldownMs, uint8_t& aAttempts) noexcept
{
    if (aSitSleepState == 0)
    {
        aCooldownMs = 0.0;
        aAttempts = 0;
        return false;
    }

    const double cClampedDeltaMs = aDeltaMs > 0.0 ? (aDeltaMs < kFurnitureStaleSeatMaxStepMs ? aDeltaMs : kFurnitureStaleSeatMaxStepMs) : 0.0;
    if (aCooldownMs > 0.0)
    {
        aCooldownMs -= cClampedDeltaMs;
        if (aCooldownMs < 0.0)
            aCooldownMs = 0.0;
    }

    if (!aHasOccupiedFurniture || aCooldownMs > 0.0 || aAttempts >= kMaxFurnitureExitAttempts)
        return false;

    aCooldownMs = kFurnitureExitCooldownMs;
    ++aAttempts;
    return true;
}

/**
 * @brief Detects when a LIVE remote actor (e.g. a player knocked down by a dungeon trap) is stuck in
 * Havok knockdown (knockState != 0) after the owner has stood up and moved away (>= 24u for >= 1500 ms,
 * > 256u, or teleported), enforced by a cooldown so MoveTo recovery can never loop every frame.
 * Never fires on dead corpses.
 */
[[nodiscard]] inline constexpr bool ShouldRecoverStuckKnockdownRagdoll(
    const bool aIsDead, const uint32_t aKnockState, const bool aIsTeleport, const float aDistanceSq,
    const double aDeltaMs, double& aAccumulatedDriftMs, double& aCooldownMs) noexcept
{
    if (aIsDead || aKnockState == 0)
    {
        aAccumulatedDriftMs = 0.0;
        aCooldownMs = 0.0;
        return false;
    }

    const double cClampedDeltaMs = aDeltaMs > 0.0 ? (aDeltaMs < kFurnitureStaleSeatMaxStepMs ? aDeltaMs : kFurnitureStaleSeatMaxStepMs) : 0.0;
    if (aCooldownMs > 0.0)
    {
        aCooldownMs -= cClampedDeltaMs;
        if (aCooldownMs < 0.0)
            aCooldownMs = 0.0;
        return false;
    }

    if (aIsTeleport || aDistanceSq > kCorpseRagdollDriftRadiusSq)
    {
        aAccumulatedDriftMs = 0.0;
        aCooldownMs = kRagdollRecoveryCooldownMs;
        return true;
    }

    if (aDistanceSq < kFurnitureStaleDriftMinSq)
    {
        aAccumulatedDriftMs = 0.0;
        return false;
    }

    aAccumulatedDriftMs += cClampedDeltaMs;
    if (aAccumulatedDriftMs >= kKnockdownStaleRecoveryMs)
    {
        aAccumulatedDriftMs = 0.0;
        aCooldownMs = kRagdollRecoveryCooldownMs;
        return true;
    }

    return false;
}

/**
 * @brief Verified 1.7.104.0 TESObjectCELL::IncQueuedRefCount (ID 19151, VA 0x1402c9740) unconditionally
 * dereferences cell->loadedCellData (+0x130) + 0x170, and IOManager::QueueTaskForRef (0x140195c90) invokes
 * it without checking loadedCellData != nullptr (#69). Player MoveTo (ID 56626) routes through FastTravel
 * and safely loads unloaded target cells, whereas non-player actors must only MoveTo a loaded target cell.
 */
[[nodiscard]] inline constexpr bool CanMoveActorToCell(
    const bool aIsPlayer, const bool aHasTargetCell, const bool aTargetCellLoaded) noexcept
{
    return aHasTargetCell && (aIsPlayer || aTargetCellLoaded);
}

/**
 * @brief Verified 1.7.104.0 Actor::KillImpl (0x1406a9e50) puts essential actors into bleedout while remote
 * HookActorProcess suppresses Skyrim's local bleedout recovery tick (#645). Never invoke Kill() from a
 * zero-health broadcast on players or essential NPCs; let owner bleedout/recovery and authoritative
 * NotifyDeathStateChange govern essential actors.
 */
[[nodiscard]] inline constexpr bool ShouldKillRemoteOnZeroHealth(
    const bool aIsPlayer, const bool aIsEssential, const bool aIsDead, const float aHealth) noexcept
{
    return !aIsPlayer && !aIsEssential && !aIsDead && aHealth <= 0.f;
}

/**
 * @brief Verified 1.7.104.0 Actor::RestoreActorValue (0x1406c5220, via Actor::ActorValueOwner::ForceCurrent
 * vtable[+0xB8] slot 6 = 0x1406c51f0) calls Actor::HandleHealthDamage (vtable[+0x820] = 0x1406cc3d0 ->
 * 0x1406cef50 / 0x1406779c0 KillQueued) whenever ForceMode::DAMAGE lowers kHealth (0x18). For remote
 * essential NPCs and remote players where ShouldKillRemoteOnZeroHealth is false, clamp target health
 * above zero before ForceActorValue so the engine cannot enter unrecoverable remote bleedout (#645).
 */
[[nodiscard]] inline constexpr float ClampRemoteHealthBeforeForce(
    const bool aIsPlayer, const bool aIsEssential, const bool aIsDead, const float aTargetHealth) noexcept
{
    if (!aIsDead && aTargetHealth <= 0.f && !ShouldKillRemoteOnZeroHealth(aIsPlayer, aIsEssential, aIsDead, aTargetHealth))
        return 1.f;
    return aTargetHealth;
}

/**
 * @brief Gates deferred remote spawns in RunSpawnUpdates without dropping unloaded exterior cells.
 * Exterior TESObjectCELL forms are lazy-loaded in Skyrim SE so TESForm::GetById may return nullptr;
 * reject interior cells (resolved worldspace == 0) and any known worldspace mismatch, while allowing
 * unloaded same-worldspace exterior cells once inside the loaded exterior grid.
 */
[[nodiscard]] inline constexpr bool ShouldSpawnDeferredRemoteActor(
    const bool aPlayerIsExterior, const uint32_t aPlayerWorldSpaceId, const uint32_t aPlayerCellId,
    const uint32_t aKnownWorldSpaceId, const bool aSpawnCellResolved, const uint32_t aResolvedSpawnCellWorldSpaceId,
    const uint32_t aSpawnCellId, const bool aInExteriorGrid) noexcept
{
    if (!aPlayerIsExterior)
        return aSpawnCellId != 0u && aSpawnCellId == aPlayerCellId;

    if (!aInExteriorGrid || aPlayerWorldSpaceId == 0u)
        return false;

    if (aSpawnCellResolved && aResolvedSpawnCellWorldSpaceId != aPlayerWorldSpaceId)
        return false;

    if (aKnownWorldSpaceId != 0u && aKnownWorldSpaceId != aPlayerWorldSpaceId)
        return false;

    return true;
}

/**
 * @brief Verified 1.7.104.0 Actor::IsOnMount (ID 54949, VA 0x140a0d710). Calling MoveTo on a mounted player
 * leaves the player trapped underground (#334); require the player to dismount before peer teleportation.
 */
[[nodiscard]] inline constexpr bool CanPlayerTeleportToPeer(
    const bool aHasPlayer, const bool aIsOnMount, const bool aHasTargetCell) noexcept
{
    return aHasPlayer && !aIsOnMount && aHasTargetCell;
}
} // namespace ActorNativeGuard
