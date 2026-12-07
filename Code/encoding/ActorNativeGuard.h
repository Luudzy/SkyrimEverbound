#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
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
inline constexpr float kCorpseConvergeRadiusSq = 24.f * 24.f;
inline constexpr float kMaxCorpseConvergeRadiusSq = 4096.f * 4096.f;
inline constexpr float kCorpseTargetStillRadiusSq = 4.f * 4.f;
inline constexpr double kCorpseSettleWaitMs = 1500.0;
inline constexpr double kCorpseConvergeCooldownMs = 2000.0;
inline constexpr uint8_t kMaxCorpseConvergeAttempts = 3;
inline constexpr float kCorpseTerrainClearanceZ = 6.0f;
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
 * NotifyDeathStateChange govern essential actors. Since AUD-CMB-01 only the owner applies this to its local actor;
 * remote copies never reach zero from a delta (RemoteHealthAfterChange).
 */
[[nodiscard]] inline constexpr bool ShouldKillRemoteOnZeroHealth(
    const bool aIsPlayer, const bool aIsEssential, const bool aIsDead, const float aHealth) noexcept
{
    return !aIsPlayer && !aIsEssential && !aIsDead && aHealth <= 0.f;
}

/**
 * @brief AUD-CMB-01: the death of a remote actor belongs to its owner. Clients apply the same health deltas in
 * different orders (the attacker at once, the owner after its own heals and regeneration, observers in relay order)
 * and crossing zero does not commute, so a non-owner that killed on its own sum could keep a corpse while the owner's
 * actor fights on. A non-owner therefore never takes a living remote actor to zero health, whether the change is a
 * broadcast delta or its own player's hit. The owner applies the delta natively, decides death or essential bleedout
 * (#645) and replicates it with RequestDeathStateChange / NotifyDeathStateChange, which are ownership-epoch fenced.
 *
 * Verified 1.7.104.0 Actor::RestoreActorValue (0x1406c5220, via Actor::ActorValueOwner::ForceCurrent
 * vtable[+0xB8] slot 6 = 0x1406c51f0) calls Actor::HandleHealthDamage (vtable[+0x820] = 0x1406cc3d0 ->
 * 0x1406cef50 / 0x1406779c0 KillQueued) whenever ForceMode::DAMAGE lowers kHealth (0x18), so the floor must be applied
 * before ForceActorValue. Dead actors keep the value they were given.
 */
[[nodiscard]] inline constexpr float RemoteHealthAfterChange(const bool aIsDead, const float aTargetHealth) noexcept
{
    return !aIsDead && aTargetHealth <= 0.f ? 1.f : aTargetHealth;
}

/**
 * @brief EVB-REV-CMB-01 F1: folds a broadcast delta into a pending copy's spawn values (WaitingFor3D) with the same
 * floor as a loaded copy, so the value applied when its 3D loads cannot kill it. Uses the stored health, else
 * *apFallback (the live copy's health); without either the values stay untouched. Returns true when health changed.
 */
template<class TValues>
inline bool FoldPendingRemoteHealth(TValues& aValues, const uint32_t aHealthKey, const float* apFallback, const bool aIsDead,
                                    const float aDelta) noexcept
{
    const auto it = aValues.find(aHealthKey);
    if (it == aValues.end() && !apFallback)
        return false;
    const float cNext = (it != aValues.end() ? it->second : *apFallback) + aDelta;
    if (!std::isfinite(cNext))
        return false;
    aValues[aHealthKey] = RemoteHealthAfterChange(aIsDead, cNext);
    return true;
}

/**
 * @brief EVB-REV-CMB-01 F2: the server's health mirror applies every delta (floored at min(previous, 0)) while IsDead
 * stays false until the owner rules, so a spawn or reconcile can carry lethal health for a living actor. A non-owner
 * applying it natively would kill its copy outside owner authority: it clamps lethal health on every living copy, and
 * a server-reported death is applied by Kill() after the values (DeathReconcileOrder::KillAfter). The owner's own
 * reconcile keeps native application (it recovers a death lost in flight during an ownership transfer).
 */
[[nodiscard]] inline constexpr bool ShouldClampNonOwnerLethalHealth(const bool aServerSaysDead, const bool aActorIsDead) noexcept
{
    return aServerSaysDead || !aActorIsDead;
}

/**
 * @brief AUD-CMB-02: health convergence of remote copies. Deltas reach clients in different orders and RemoteHealthAfterChange
 * floors them, so a copy can drift from its owner. The owner's absolute health (NotifyActorValueChanges) re-anchors it,
 * but an absolute captured before the owner applied a delta that this client already applied would undo that delta
 * (upstream b63ce959, "health on remote actors going back up"). A copy therefore re-anchors only after
 * kRemoteHealthQuietMs without local health changes for that actor, which exceeds the delta-to-owner plus
 * owner-to-client latency of a working session; the floor still applies, so death stays owner-driven.
 */
inline constexpr int64_t kRemoteHealthQuietMs = 1500;
// After its health stops changing, the owner re-sends the unchanged absolute once, so copies that were quiet when the
// last change arrived still receive a fresh value. Larger than kRemoteHealthQuietMs.
inline constexpr int64_t kOwnerHealthSettleMs = 2000;
inline constexpr float kRemoteHealthTolerance = 0.5f;

[[nodiscard]] inline constexpr bool ShouldReanchorRemoteHealth(
    const bool aIsDead, const float aCurrentHealth, const float aOwnerHealth, const int64_t aMsSinceLocalChange) noexcept
{
    const float cDifference = aOwnerHealth - aCurrentHealth;
    return !aIsDead && aMsSinceLocalChange >= kRemoteHealthQuietMs &&
        (cDifference > kRemoteHealthTolerance || cDifference < -kRemoteHealthTolerance);
}

static_assert(kOwnerHealthSettleMs > kRemoteHealthQuietMs, "copies must be quiet when the settled absolute arrives");

[[nodiscard]] inline constexpr bool ShouldSendSettledHealth(const bool aSettled, const int64_t aMsSinceHealthChange) noexcept
{
    return !aSettled && aMsSinceHealthChange >= kOwnerHealthSettleMs;
}

/**
 * @brief EVB-REV-CMB-01 F3: before AUD-CMB-01 the attacker's lethal blow ran the native damage path with the local
 * player as hitter, so KillImpl recorded the player as killer (crime, OnDeath(akKiller), story-manager kill events).
 * The copy now dies from the owner's NotifyDeathStateChange; when it arrives within kLethalHitCreditMs of a floored
 * lethal hit by the local player on that actor, the copy is killed with the player as attacker, as before.
 */
inline constexpr int64_t kLethalHitCreditMs = 5000;

[[nodiscard]] inline constexpr bool ShouldCreditLocalKiller(const bool aHasFlooredLethalHit, const int64_t aMsSinceLethalHit) noexcept
{
    return aHasFlooredLethalHit && aMsSinceLethalHit >= 0 && aMsSinceLethalHit < kLethalHitCreditMs;
}

/**
 * @brief AUD-CMB-01/03: a hit by the local player runs the native damage path on a living remote actor only when it
 * cannot be lethal. A lethal hit is still broadcast in full, but the local copy is lowered to RemoteHealthAfterChange
 * instead, so it cannot run KillImpl, enter essential bleedout or open the forced death animation before its owner
 * decides. Local hittees and remote corpses keep the native path.
 */
[[nodiscard]] inline constexpr bool ShouldApplyHitNatively(
    const bool aHitteeIsRemote, const bool aHitteeIsDead, const bool aWouldKill) noexcept
{
    return !aHitteeIsRemote || aHitteeIsDead || !aWouldKill;
}

/**
 * @brief BUG-05 (2026-12-05 two-client session): a reliable CharacterSpawnRequest for a temporary actor (players,
 * summons, dynamic NPCs) must survive the loss of the native reference OnCharacterSpawn created for it (MoveTo,
 * SetActorValues or Respawn can end with the form id gone or reused). The server sends the spawn once per relevance
 * change, so dropping it hid a remote player until that player changed cells again. Defer to RunSpawnUpdates, which
 * creates the actor once its position is in the loaded area, unless the session changed or another binding for the
 * same server id appeared meanwhile. Static references keep their pre-existing abort behaviour and are not deferred.
 */
[[nodiscard]] inline constexpr bool ShouldDeferLostRemoteSpawn(
    const bool aCreatedTempActor, const bool aSessionCurrent, const bool aServerIdAlreadyBound) noexcept
{
    return aCreatedTempActor && aSessionCurrent && !aServerIdAlreadyBound;
}

/**
 * @brief EVB-REV-BUG05-01 F1: a temporary actor lost while CreateCharacterForEntity prepares it must not stay cached.
 * Its form id is reused at once (the 2026-12-05 log shows reuse within 2 ms), and a stale CachedRefId would make
 * RunSpawnUpdates move, and OnActorAdded bind, the unrelated actor that now owns it. Release only our own id.
 */
[[nodiscard]] inline constexpr bool ShouldReleaseLostSpawnCache(const uint32_t aCachedRefId, const uint32_t aLostFormId) noexcept
{
    return aLostFormId != 0u && aCachedRefId == aLostFormId;
}

/** @brief Temporary references (created by Actor::Create for remote spawns) live in the 0xFF form id range. */
[[nodiscard]] inline constexpr bool IsTemporaryReferenceId(const uint32_t aFormId) noexcept
{
    return (aFormId & 0xFF000000u) == 0xFF000000u;
}

[[nodiscard]] constexpr bool IsSameNativeInstance(const uint64_t aExpected, const uint64_t aObserved) noexcept
{
    return aExpected != 0 && aExpected == aObserved;
}

struct CachedSpawnReference
{
    uint64_t InstanceId{};
    uint32_t ServerId{};
    uint32_t Session{};

    // Native reference provenance survives an ordinary detach or ownership transfer of the same entity.
    [[nodiscard]] constexpr bool IsCurrent(const uint32_t aServerId, const uint32_t aSession) const noexcept
    {
        return InstanceId != 0 && ServerId == aServerId && Session == aSession;
    }

    bool operator==(const CachedSpawnReference&) const = default;
};

[[nodiscard]] inline constexpr CachedSpawnReference PreserveTemporarySpawnReference(
    const uint32_t aFormId, const uint32_t aServerId, const uint32_t aSession,
    const uint64_t aDiscoveredInstanceId, const CachedSpawnReference& acPrior) noexcept
{
    if (!IsTemporaryReferenceId(aFormId))
        return {};
    if (acPrior.IsCurrent(aServerId, aSession))
        return acPrior;
    return aDiscoveredInstanceId != 0u ? CachedSpawnReference{aDiscoveredInstanceId, aServerId, aSession} : CachedSpawnReference{};
}

/**
 * Find the unique pending claim that can prove it created the live temporary actor. A materialized binding
 * always takes precedence, including one observed after checking instance identity. Callers release conflicting claims
 * and leave an ambiguous actor alone.
 */
template <class Entity, class Range, class HasIdentity, class HasMaterializedOwner>
[[nodiscard]] Entity FindPendingSpawnOwner(
    const Entity aNoEntity, const Range& acClaims, HasIdentity&& aHasIdentity, HasMaterializedOwner&& aHasMaterializedOwner) noexcept
{
    if (aHasMaterializedOwner())
        return aNoEntity;

    Entity owner = aNoEntity;
    for (const auto entity : acClaims)
    {
        if (!aHasIdentity(entity))
            continue;
        if (owner != aNoEntity)
            return aNoEntity;
        owner = entity;
    }

    return owner != aNoEntity && aHasMaterializedOwner() ? aNoEntity : owner;
}

/**
 * @brief EVB-REV-BUG05-01 F2: the server re-sends CharacterSpawnRequest on grid shifts and cell changes without a
 * prior NotifyRemoveCharacter. A pending entity (WaitingFor3D, no FormIdComponent) without a usable cached actor, for
 * example one that exhausted its deferred creation attempts, must take the new spawn instead of rejecting it as
 * already spawned, or the remote actor stays hidden.
 */
[[nodiscard]] inline constexpr bool ShouldRefreshPendingRemoteSpawn(
    const bool aHasWaitingFor3D, const bool aHasFormIdComponent, const bool aCachedActorUsable,
    const bool aPendingEpochNewerThanMessage) noexcept
{
    return aHasWaitingFor3D && !aHasFormIdComponent && !aCachedActorUsable && !aPendingEpochNewerThanMessage;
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

/**
 * @brief EVR-01 (Astra audit, 2026-12-05): the owner's last sent death state may advance only when the transport admits
 * the RequestDeathStateChange. Advancing it before Send made a refused transition permanently ineligible while the
 * native state stayed the same, and under AUD-CMB-01 the owner's message is the only way a remote copy dies, so a lost
 * death left a standing 1 HP copy. Returns the new sent mark.
 */
[[nodiscard]] inline constexpr bool NextSentDeathState(const bool aSentIsDead, const bool aNativeIsDead, const bool aAdmitted) noexcept
{
    return aAdmitted ? aNativeIsDead : aSentIsDead;
}

/**
 * @brief Upstream #810 (adapted from TiltedEvolutionScriptFixes 0e39db71): when SetWeaponDrawnEx flips an
 * already-matching weapon state so the native call re-issues the draw/sheathe action, a refused behavior graph
 * action (or no action issued, trackedActionResult <= 0) leaves the actor stuck in a transitional weapon state
 * where its AI can no longer draw after ownership handoff. Restore the requested stable state on refusal.
 */
[[nodiscard]] inline constexpr bool ShouldRestoreWeaponDrawnAfterForcedCall(
    const bool aAlreadyMatching, const int aTrackedActionResult) noexcept
{
    return aAlreadyMatching && aTrackedActionResult <= 0;
}

/**
 * @brief Adapted from TiltedEvolutionScriptFixes 2c281fea: while a leveled NPC conform is pending
 * (DisableImpl -> ApplyPick -> EnableImpl -> WaitingFor3D rebuild), defer draining WaitingFor3D so we never
 * equip or kill the pre-swap actor before EnableImpl resets it.
 */
[[nodiscard]] inline constexpr bool ShouldDeferWaitingFor3DForLeveledConform(const bool aPendingLeveledConform) noexcept
{
    return aPendingLeveledConform;
}

/**
 * @brief Verified on SE 1.7.104.0 Actor::KillImpl (ID 37896, VA 0x1406a9e50; 0x1406ab0cf-0x1406ab0ef):
 * KillImpl only enters its physical death path (furniture exit + Havok ragdoll) when the actor has 3D,
 * a loaded AIProcess at process level 0 (High, AIProcess::movementType at +0x137), and a middleProcess.
 * Adapted from TiltedEvolutionScriptFixes ffdeead1: wait until high-process + graph readiness before killing
 * a remote copy that spawns already dead, so seated/sleeping corpses exit furniture and ragdoll cleanly.
 */
[[nodiscard]] inline constexpr bool IsRemoteCorpseReadyToKill(
    const bool aHas3D, const bool aHasProcess, const int8_t aProcessLevel,
    const bool aHasMiddleProcess, const bool aHasReadyGraph, const bool aPendingLeveledConform) noexcept
{
    return aHas3D && aHasProcess && aProcessLevel == 0 && aHasMiddleProcess && aHasReadyGraph && !aPendingLeveledConform;
}

inline constexpr double kRemoteCorpseKillReadyTimeoutMs = 3000.0;
inline constexpr double kRemoteCorpseKillMaxFrameMs = 250.0;

enum class RemoteCorpseKillDecision : uint8_t
{
    Ready = 0,
    Defer,
    FallbackTimeout
};

/**
 * @brief EVB-REV-BATCH-A-01 F1: bounds how long WaitingFor3D waits for high-process + graph readiness on a
 * loaded remote corpse. Clamps per-frame delta so a single hitch cannot prematurely expire the wait, resets
 * while 3D is absent or a leveled conform is pending, and falls back to Kill() once kRemoteCorpseKillReadyTimeoutMs
 * of loaded-3D time elapses so WaitingFor3D, causal inventory corrections, and deferred equipment never stall forever.
 */
[[nodiscard]] inline RemoteCorpseKillDecision DecideRemoteCorpseKillReadiness(
    const bool aHas3D, const bool aHasProcess, const int8_t aProcessLevel,
    const bool aHasMiddleProcess, const bool aHasReadyGraph, const bool aPendingLeveledConform,
    const double aFrameMs, double& aWaitedMs) noexcept
{
    if (!aHas3D || aPendingLeveledConform)
    {
        aWaitedMs = 0.0;
        return RemoteCorpseKillDecision::Defer;
    }

    if (IsRemoteCorpseReadyToKill(aHas3D, aHasProcess, aProcessLevel, aHasMiddleProcess, aHasReadyGraph, aPendingLeveledConform))
    {
        aWaitedMs = 0.0;
        return RemoteCorpseKillDecision::Ready;
    }

    if (std::isfinite(aFrameMs) && aFrameMs > 0.0)
        aWaitedMs += std::min(aFrameMs, kRemoteCorpseKillMaxFrameMs);

    if (aWaitedMs >= kRemoteCorpseKillReadyTimeoutMs)
        return RemoteCorpseKillDecision::FallbackTimeout;

    return RemoteCorpseKillDecision::Defer;
}

/**
 * @brief EVB-REV-BATCH-A-01 F3: determines whether ReconcileActorData on a remote actor (OnAssignCharacter or
 * OnOwnershipTransfer) must emplace WaitingFor3D instead of applying inventory/values/Kill() immediately.
 * Defers when a leveled NPC conform is pending (Disable/Enable resets inventory and resurrects corpses) or
 * when a remote corpse lacks 3D or high-process/graph readiness.
 */
[[nodiscard]] inline constexpr bool ShouldDeferRemoteReconcileToWaitingFor3D(
    const bool aIsLocalOwner, const bool aHas3D, const bool aRemoteIsDead, const bool aLocalIsDead,
    const bool aCorpseReadyToKill, const bool aPendingLeveledConform) noexcept
{
    if (aIsLocalOwner)
        return false;
    if (aPendingLeveledConform)
        return true;
    return aRemoteIsDead && (!aHas3D || (!aLocalIsDead && !aCorpseReadyToKill));
}

// Verified on SE 1.7.104.0 BGSSaveLoadGame::InitDeferredForms (ID 35567, 0x140615af0), singleton (ID 403330,
// 0x143223e18), and callers (0x1401ab283-0x1401ab29f, 0x140204830-0x140204845, 0x1402be09e-0x1402be0c3):
// BGSSaveLoadGame::flags (+0x340) uses kLoading (1<<1), kInitingForms (1<<3), and kDeferInitForms (1<<4).
inline constexpr uint32_t kSaveLoadLoadingFlag = 1u << 1;
inline constexpr uint32_t kSaveLoadInitingFormsFlag = 1u << 3;
inline constexpr uint32_t kSaveLoadDeferInitFormsFlag = 1u << 4;

/**
 * @brief Adapted from TiltedEvolutionScriptFixes f1554ea6 (verified on SE 1.7.104.0): flush queued deferred form
 * changes after TESWorldSpace::LoadCell only when BGSSaveLoadGame exists and is neither loading a save,
 * already initializing forms, nor explicitly deferring form initialization.
 */
[[nodiscard]] inline constexpr bool ShouldInitDeferredFormsAfterLoadCell(
    const bool aHasSaveLoadGame, const uint32_t aSaveLoadFlags) noexcept
{
    constexpr uint32_t kBlockedFlags = kSaveLoadLoadingFlag | kSaveLoadInitingFormsFlag | kSaveLoadDeferInitFormsFlag;
    return aHasSaveLoadGame && (aSaveLoadFlags & kBlockedFlags) == 0u;
}

/**
 * @brief Adapted from TiltedEvolutionScriptFixes 6edab7bb: do not LoadCell or MoveTo a remote non-player actor
 * into an exterior worldspace the local player is not currently in (avoids foreign-worldspace promote-task crashes
 * and stranding actors in the local save). Local PlayerCharacter (0x14) teleports remain allowed.
 */
[[nodiscard]] inline constexpr bool ShouldSkipMoveToOtherWorldSpace(
    const bool aIsPlayer, const bool aHasTargetWorldSpace, const bool aHasPlayer, const bool aSameWorldSpace) noexcept
{
    if (aIsPlayer || !aHasTargetWorldSpace)
        return false;
    return !aHasPlayer || !aSameWorldSpace;
}

/**
 * @brief Adapted from TiltedEvolutionScriptFixes bbb4c994: when a locally discovered remote actor is assigned
 * while its owner has it in an interior cell the local player is not in, skip MoveActor so we do not trigger a
 * rapid unload/follower-readd loop that crashes worker-thread 3D loads.
 */
[[nodiscard]] inline constexpr bool ShouldSkipAssignedRemoteInteriorMove(
    const bool aHasTargetWorldSpace, const bool aHasPlayerCell,
    const uint32_t aTargetCellFormId, const uint32_t aPlayerCellFormId) noexcept
{
    if (aHasTargetWorldSpace)
        return false;
    return !aHasPlayerCell || aTargetCellFormId == 0u || aTargetCellFormId != aPlayerCellFormId;
}

/**
 * @brief Adapted from TiltedEvolutionScriptFixes 869aa9ea: quantize party HUD health percentage to whole percents
 * in [0, 100] rounding upward so any positive fractional HP stays >= 1 (0 still means dead) while combat
 * regeneration does not trigger continuous CEF overlay redraws every tick. Non-finite or <= 0 values map to 0.
 */
[[nodiscard]] inline float QuantizeHealthPercent(const float aRawPercentage) noexcept
{
    if (!std::isfinite(aRawPercentage) || aRawPercentage <= 0.f)
        return 0.f;
    return std::min(100.f, std::ceil(aRawPercentage));
}

/**
 * @brief QA-DEF-02 (EVR-01 sibling): local weapon drawn cache may advance only when transport admits
 * DrawWeaponRequest; otherwise a refused toggle is retried on the next update tick.
 */
[[nodiscard]] inline constexpr bool NextAdmittedWeaponDrawnState(
    const bool aCachedIsDrawn, const bool aNativeIsDrawn, const bool aAdmitted) noexcept
{
    return aAdmitted ? aNativeIsDrawn : aCachedIsDrawn;
}

/**
 * @brief QA-DEF-03 (EVR-01 sibling): determines whether a transport-refused DeclineGrant
 * (RequestOwnershipTransfer) for aDeclinedEpoch should still be retried.
 * Retries while the entity is gone (e.g. destroyed on OnAssignCharacter decline) or still non-owner at
 * <= aDeclinedEpoch; drops once the server moves past aDeclinedEpoch or the client owns aDeclinedEpoch.
 */
[[nodiscard]] inline constexpr bool ShouldRetryPendingOwnershipDecline(
    const bool aHasEntity, const bool aIsLocalOwner,
    const uint32_t aCurrentEpoch, const uint32_t aDeclinedEpoch) noexcept
{
    if (!aHasEntity)
        return true;
    if (aCurrentEpoch > aDeclinedEpoch)
        return false;
    if (aIsLocalOwner && aCurrentEpoch == aDeclinedEpoch)
        return false;
    return true;
}

/**
 * @brief STAB-026 (verified 1.7.104.0 ID 19790 / 0x1402f0ef0, ENVL-AGY-20261206-STAB026-06):
 * HookSetPosition blocks engine AI/controller position writes on LIVING remote actors so they follow
 * network interpolation. On DEAD remote actors, blocking ID 19790 prevents Havok ragdoll post-physics
 * from syncing TESObjectREFR::position and NPC Root to the resting pelvis, pinning the logical ref and
 * Search hitbox at the pre-death point. Allow native SetPosition on dead remote actors.
 */
[[nodiscard]] inline constexpr bool ShouldBlockRemoteSetPosition(
    const bool aIsRemote, const bool aIsDead, const bool aIsOverridden) noexcept
{
    return aIsRemote && !aIsDead && !aIsOverridden;
}

/**
 * @brief STAB-026 authoritative settled-corpse convergence policy.
 *
 * Waits until the owner's raw corpse position remains still (step <= 4u) for kCorpseSettleWaitMs (1500 ms)
 * so both owner and remote Havok ragdolls finish tumbling down slopes without 60Hz jitter, then triggers
 * a bounded Havok rigid-body translation (cooldown 2000 ms, max 3 attempts) if the remote corpse settled
 * more than 24u away from the owner. If the owner's corpse moves again (e.g. shout/drag), attempts reset
 * so it can re-converge to the new rest spot.
 */
[[nodiscard]] inline bool ShouldConvergeSettledCorpse(
    const bool aIsDead, const float aActorToTargetDistSq, const float aTargetStepDistSq,
    const bool aHasPreviousTarget, const double aDeltaMs, double& aStableMs,
    double& aCooldownMs, uint8_t& aAttempts) noexcept
{
    if (!aIsDead)
    {
        aStableMs = 0.0;
        aCooldownMs = 0.0;
        aAttempts = 0;
        return false;
    }

    if (!std::isfinite(aActorToTargetDistSq) || !std::isfinite(aTargetStepDistSq) ||
        aActorToTargetDistSq < 0.f || aTargetStepDistSq < 0.f ||
        aActorToTargetDistSq > kMaxCorpseConvergeRadiusSq)
    {
        aStableMs = 0.0;
        return false;
    }

    const double cClampedDeltaMs =
        (std::isfinite(aDeltaMs) && aDeltaMs > 0.0) ? std::min(aDeltaMs, kFurnitureStaleSeatMaxStepMs) : 0.0;
    if (aCooldownMs > 0.0)
    {
        aCooldownMs = std::max(0.0, aCooldownMs - cClampedDeltaMs);
    }

    if (!aHasPreviousTarget || aTargetStepDistSq > kCorpseTargetStillRadiusSq)
    {
        aStableMs = 0.0;
        aAttempts = 0;
        return false;
    }

    aStableMs = std::min(kCorpseSettleWaitMs, aStableMs + cClampedDeltaMs);

    if (aActorToTargetDistSq <= kCorpseConvergeRadiusSq)
        return false;

    if (aStableMs < kCorpseSettleWaitMs || aCooldownMs > 0.0 || aAttempts >= kMaxCorpseConvergeAttempts)
        return false;

    aCooldownMs = kCorpseConvergeCooldownMs;
    ++aAttempts;
    return true;
}

/**
 * @brief Astra C2: defer immediate NotifyDeathStateChange(IsDead=true) when the bound remote actor
 * currently has no loaded 3D (GetNiNode() == nullptr), because 1.7.104.0 Actor::KillImpl (ID 37896)
 * skips Havok ragdoll without 3D. Revivals, already-dead actors, local actors, and actors with 3D
 * execute immediately.
 */
[[nodiscard]] inline constexpr bool ShouldDeferRemoteDeathWithout3D(
    const bool aIsDead, const bool aIsRemote, const bool aActorAlreadyDead, const bool aHas3D) noexcept
{
    return aIsDead && aIsRemote && !aActorAlreadyDead && !aHas3D;
}

/**
 * @brief Astra C3: preserve local player killer credit across WaitingFor3D / PendingRemoteDeath
 * only for the exact ownership epoch that ruled the actor dead.
 */
[[nodiscard]] inline constexpr bool ShouldCreditDeferredRemoteKiller(
    const bool aCreditLocalKiller, const uint32_t aCreditEpoch, const uint32_t aCurrentEpoch) noexcept
{
    return aCreditLocalKiller && aCurrentEpoch != 0u && aCreditEpoch == aCurrentEpoch;
}

/**
 * @brief STAB-028: HookRemoveInventoryItem (ID 19689) handles Papyrus ObjectReference.DropObject
 * and engine drops via ITEM_REMOVE_REASON::kDropping when Actor::DropObject (HookDropObject) was not
 * the entry point (HookDropObject already holds ScopedInventoryOverride to avoid duplicates).
 * Mark actor kDropping removals as drops so remote peers spawn the dropped ground item.
 */
[[nodiscard]] inline constexpr bool ShouldMarkRemoveItemAsDrop(
    const bool aIsActor, const bool aIsDroppingReason) noexcept
{
    return aIsActor && aIsDroppingReason;
}

/**
 * @brief INV-I3 native compensation guard: every inventory mutation hook (including
 * PlayerCharacter::HookPickUpObject ID 40533) must suppress upstream event emission while
 * ScopedInventoryOverride is active so compensation/snapshot rollbacks never publish a 3rd mutation.
 */
[[nodiscard]] inline constexpr bool ShouldEmitInventoryHookEvent(const bool aIsInventoryOverridden) noexcept
{
    return !aIsInventoryOverridden;
}

struct EffectiveInventoryDelta
{
    int64_t SourceDelta{0};
    int64_t TargetDelta{0};
    bool IsPartialSource{false};
    bool IsPartialTarget{false};
};

/**
 * @brief INV-I3 post-call balance proof: computes actual native count deltas across both endpoints
 * after RealRemoveInventoryItem/RealAddInventoryItem/RealPickUpObject returns (Add returns void, so
 * nested invocation alone does not prove the requested quantity was applied).
 */
[[nodiscard]] inline constexpr EffectiveInventoryDelta ComputeEffectiveTransferDeltas(
    const int64_t aSourceBefore,
    const int64_t aSourceAfter,
    const int64_t aTargetBefore,
    const int64_t aTargetAfter,
    const int32_t aRequestedCount,
    const bool aHasTarget) noexcept
{
    EffectiveInventoryDelta out{};
    out.SourceDelta = aSourceAfter - aSourceBefore;
    const int64_t cReq = aRequestedCount > 0 ? static_cast<int64_t>(aRequestedCount) : 0;
    out.IsPartialSource = (cReq > 0) && ((-out.SourceDelta) != cReq);
    if (aHasTarget)
    {
        out.TargetDelta = aTargetAfter - aTargetBefore;
        out.IsPartialTarget = (cReq > 0) && (out.TargetDelta != cReq);
    }
    return out;
}
} // namespace ActorNativeGuard
