// Deterministic unit tests for N21/N22/N23/N32 actor lifecycle, provenance, ownership A->B->C->A, and posture classification.
#include <catch2/catch.hpp>

#include <ActorLifecycleModel.h>

using namespace ActorLifecycle;

TEST_CASE("ActorLifecycle classifies provenance without globally partitioning persistent NPCs (N22)", "[actor.lifecycle]")
{
    const auto cPersistent = ClassifyProvenance(false, false, false, false, true, false);
    const auto cQerAlias = ClassifyProvenance(false, false, false, true, false, false);
    const auto cLeveled = ClassifyProvenance(false, false, false, false, false, true);
    const auto cSummon = ClassifyProvenance(false, false, true, false, false, false);
    const auto cPlayer = ClassifyProvenance(true, false, false, false, true, false);

    CHECK(cPersistent == Provenance::PersistentRef);
    CHECK(cQerAlias == Provenance::QuestAliasDynamic);
    CHECK(cLeveled == Provenance::LeveledSpawn);
    CHECK(cSummon == Provenance::Summon);
    CHECK(cPlayer == Provenance::Player);

    CHECK(RequiresNarrativeScope(cQerAlias));
    CHECK_FALSE(RequiresNarrativeScope(cPersistent));
    CHECK_FALSE(RequiresNarrativeScope(cLeveled));
    CHECK_FALSE(RequiresNarrativeScope(cSummon));
    CHECK_FALSE(RequiresNarrativeScope(cPlayer));
}

TEST_CASE("ActorLifecycle separates interest stream-out from canonical deletion and corpse dormancy (N21/N25)", "[actor.lifecycle]")
{
    // Living persistent actor streaming out of an observer's cell is NOT canonically destroyed.
    CHECK(ApplyRemoval(Phase::Bound, RemovalKind::InterestStreamOut, Provenance::PersistentRef, false) == Phase::StreamedOut);
    CHECK(ApplyRemoval(Phase::Bound, RemovalKind::CanonicalDelete, Provenance::PersistentRef, false) == Phase::Destroyed);

    // Dead persistent actor enters DormantCorpse only when experimental corpse dormancy is enabled.
    CHECK(ApplyRemoval(Phase::Dead, RemovalKind::InterestStreamOut, Provenance::PersistentRef, false) == Phase::StreamedOut);
    CHECK(ApplyRemoval(Phase::Dead, RemovalKind::InterestStreamOut, Provenance::PersistentRef, true) == Phase::DormantCorpse);
    CHECK(ApplyRemoval(Phase::Dead, RemovalKind::InterestStreamOut, Provenance::QuestAliasDynamic, true) == Phase::StreamedOut);

    // Destroyed is terminal.
    CHECK(ApplyRemoval(Phase::Destroyed, RemovalKind::InterestStreamOut, Provenance::PersistentRef, true) == Phase::Destroyed);
}

TEST_CASE("ActorLifecycle enforces monotonic A->B->C->A ownership epochs and defers when no owner exists (N23)", "[actor.lifecycle]")
{
    // A(epoch 1) -> B(epoch 2) -> C(epoch 3) -> A(epoch 4)
    CHECK(EvaluateOwnershipTransition(1, 2, 1, 1, true) == OwnershipDecision::Accept);
    CHECK(EvaluateOwnershipTransition(2, 3, 1, 1, true) == OwnershipDecision::Accept);
    CHECK(EvaluateOwnershipTransition(3, 4, 1, 2, true) == OwnershipDecision::Accept);

    // Old epoch or old binding generation rejected.
    CHECK(EvaluateOwnershipTransition(4, 3, 2, 99, true) == OwnershipDecision::RejectStaleEpoch);
    CHECK(EvaluateOwnershipTransition(4, 0, 2, 99, true) == OwnershipDecision::RejectStaleEpoch);
    CHECK(EvaluateOwnershipTransition(4, 4, 2, 1, true) == OwnershipDecision::RejectStaleGeneration);
    CHECK(EvaluateOwnershipTransition(4, 4, 2, 2, true) == OwnershipDecision::Accept);

    // No eligible owner defers cleanly rather than forcing deletion/respawn.
    CHECK(EvaluateOwnershipTransition(4, 5, 2, 3, false) == OwnershipDecision::DeferNoEligibleOwner);
}

TEST_CASE("ActorLifecycle separates ambush/seated Draugr, bleedout and ragdoll from confirmed death (N32)", "[actor.lifecycle]")
{
    // Lying/sleeping ambush Draugr in a sarcophagus has sitSleepState != 0 and IsDead == false.
    CHECK(ClassifyActorPosture(false, false, 0, 7) == PostureState::SeatedOrAmbush);
    CHECK(ClassifyActorPosture(false, false, 0, 3) == PostureState::SeatedOrAmbush);

    // Knocked-down ragdoll and essential bleedout are distinct from ConfirmedDead.
    CHECK(ClassifyActorPosture(false, false, 2, 0) == PostureState::KnockedRagdoll);
    CHECK(ClassifyActorPosture(false, true, 0, 0) == PostureState::BleedingOut);
    CHECK(ClassifyActorPosture(true, false, 2, 0) == PostureState::ConfirmedDead);
    CHECK(ClassifyActorPosture(false, false, 0, 0) == PostureState::ActiveStanding);
}
