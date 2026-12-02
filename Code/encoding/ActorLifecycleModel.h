#pragma once

#include <cstdint>

namespace ActorLifecycle
{
// Formalizes N21/N22/N23/N32 actor lifecycle, provenance, ownership handoff, and
// ambush/bleedout/ragdoll vs confirmed-death classification invariants.

enum class Provenance : uint8_t
{
    Unknown = 0,
    PersistentRef,      // Static world reference (ModId != 0xFF), e.g. Irileth, Farengar
    LeveledSpawn,       // Dynamic leveled spawn (0xFFxxxxxx), non-quest
    QuestAliasDynamic,  // QER ALCO dynamic actor tied to a quest run/alias generation
    ScriptCreated,      // PlaceActorAtMe / script-created dynamic actor
    Summon,             // Player/NPC conjured summon
    Player,             // Connected player character
    NetworkReplica      // Client-side spawned replica for a remote owner
};

enum class Phase : uint8_t
{
    Discovered = 0,
    Assigned,
    Bound,
    StreamedOut,        // Interest removal ONLY (not canonical deletion!)
    Dead,
    DormantCorpse,      // Bounded corpse dormancy (default OFF)
    Destroyed           // Canonical deletion / despawn
};

enum class RemovalKind : uint8_t
{
    InterestStreamOut = 0, // Observer left range/cell: release local view, keep canonical server state
    CanonicalDelete,       // True actor deletion / quest stop / cleanup
    SessionDisconnect      // Client disconnect: relinquish ownership without deleting persistent world actor
};

enum class OwnershipDecision : uint8_t
{
    Accept = 0,
    RejectStaleEpoch,
    RejectStaleGeneration,
    DeferNoEligibleOwner // Do NOT blanket-delete or force-respawn when no eligible owner exists (N23)
};

enum class PostureState : uint8_t
{
    ActiveStanding = 0,
    SeatedOrAmbush,     // sitSleepState != 0, IsDead == false (includes sleeping/sarcophagus Draugr, N32)
    BleedingOut,        // Essential/downed bleedout, IsDead == false
    KnockedRagdoll,     // knockState != 0, IsDead == false
    ConfirmedDead       // IsDead == true
};

/**
 * @brief Classifies an actor's provenance from canonical identifiers (N22).
 *
 * Preserves FormId/GameId identity; never deduplicates actors by BaseId or display name alone.
 */
[[nodiscard]] inline constexpr Provenance ClassifyProvenance(
    const bool aIsPlayer, const bool aIsNetworkReplica, const bool aIsSummon,
    const bool aHasQuestAliasProvenance, const bool aIsPersistentRef, const bool aIsLeveled) noexcept
{
    if (aIsPlayer)
        return Provenance::Player;
    if (aIsNetworkReplica)
        return Provenance::NetworkReplica;
    if (aIsSummon)
        return Provenance::Summon;
    if (aHasQuestAliasProvenance)
        return Provenance::QuestAliasDynamic;
    if (aIsPersistentRef)
        return Provenance::PersistentRef;
    if (aIsLeveled)
        return Provenance::LeveledSpawn;
    return Provenance::ScriptCreated;
}

/**
 * @brief Returns true only when an actor's provenance justifies narrative-scope isolation (QER).
 *
 * Persistent references and ordinary leveled spawns must NEVER be globally partitioned (N22/N35).
 */
[[nodiscard]] inline constexpr bool RequiresNarrativeScope(const Provenance aProvenance) noexcept
{
    return aProvenance == Provenance::QuestAliasDynamic;
}

/**
 * @brief Computes next lifecycle phase for a removal event, separating interest stream-out from canonical deletion (N21).
 */
[[nodiscard]] inline constexpr Phase ApplyRemoval(
    const Phase aCurrent, const RemovalKind aKind, const Provenance aProvenance,
    const bool aCorpseDormancyEnabled) noexcept
{
    if (aCurrent == Phase::Destroyed)
        return Phase::Destroyed;

    if (aKind == RemovalKind::CanonicalDelete)
        return Phase::Destroyed;

    if (aKind == RemovalKind::InterestStreamOut)
    {
        if (aCurrent == Phase::Dead && aCorpseDormancyEnabled && aProvenance == Provenance::PersistentRef)
            return Phase::DormantCorpse;
        return Phase::StreamedOut;
    }

    // SessionDisconnect: persistent and quest-scoped actors survive disconnect for adoption/dormancy;
    // client-local replicas drop back to StreamedOut until re-bound.
    if (aCurrent == Phase::Dead && aCorpseDormancyEnabled && aProvenance == Provenance::PersistentRef)
        return Phase::DormantCorpse;
    return Phase::StreamedOut;
}

/**
 * @brief Evaluates an ownership transfer (supports A->B->C->A monotonic epochs) and no-owner deferral (N23).
 */
[[nodiscard]] inline constexpr OwnershipDecision EvaluateOwnershipTransition(
    const uint32_t aCurrentEpoch, const uint32_t aIncomingEpoch,
    const uint32_t aCurrentBindingGen, const uint32_t aIncomingBindingGen,
    const bool aHasEligibleOwner) noexcept
{
    if (!aHasEligibleOwner)
        return OwnershipDecision::DeferNoEligibleOwner;
    if (aIncomingEpoch == 0 || aIncomingEpoch < aCurrentEpoch)
        return OwnershipDecision::RejectStaleEpoch;
    if (aIncomingEpoch == aCurrentEpoch && aIncomingBindingGen < aCurrentBindingGen)
        return OwnershipDecision::RejectStaleGeneration;
    return OwnershipDecision::Accept;
}

/**
 * @brief Distinguishes confirmed death from bleedout, Havok knockdown/ragdoll, and seated/ambush Draugr (N32).
 *
 * A lying Draugr inside a sarcophagus/ambush furniture marker has sitSleepState != 0 and IsDead == false;
 * it must NOT be classified as ConfirmedDead or killed/corpse-suppressed.
 */
[[nodiscard]] inline constexpr PostureState ClassifyActorPosture(
    const bool aIsDead, const bool aIsBleedingOut,
    const uint32_t aKnockState, const uint32_t aSitSleepState) noexcept
{
    if (aIsDead)
        return PostureState::ConfirmedDead;
    if (aIsBleedingOut)
        return PostureState::BleedingOut;
    if (aKnockState != 0)
        return PostureState::KnockedRagdoll;
    if (aSitSleepState != 0)
        return PostureState::SeatedOrAmbush;
    return PostureState::ActiveStanding;
}
} // namespace ActorLifecycle
