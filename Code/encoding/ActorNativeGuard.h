#pragma once

#include <cstdint>

namespace ActorNativeGuard
{
// Verified against Skyrim SE 1.7.104.0 (docs-everbound/EVB-ENG-06-contratos-dragao-mobilia-carruagem-ragdoll.md):
// - ActorState::flags1 sitSleepState (bits 14..17, ID 54711 / 38697 / 37905 / 37313)
// - ActorState::flags1 flyState (bits 18..20, ID 54925)
// - ActorState::flags1 knockState (bits 25..27, ID 39895)
inline constexpr float kFurnitureDriftRadiusSq = 128.f * 128.f;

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
} // namespace ActorNativeGuard
