#include <catch2/catch.hpp>

#include <ActorNativeGuard.h>

#include <algorithm>
#include <array>
#include <limits>
#include <unordered_map>
#include <vector>

// AUD-CMB-01 model: three clients see the same NPC. The owner applies every health change natively and decides death;
// the attacker and an observer hold remote copies. Each client applies the same multiset of changes in its own order.
// The copies use the production policy (ActorNativeGuard) exactly as ActorValueService::OnHealthChangeBroadcast and
// HookDamageActor do. Native engine behaviour itself is not modelled here and needs Skyrim SE 1.7.104.0.

namespace
{
using namespace ActorNativeGuard;

struct Copy
{
    float Health;
    bool Dead{};
};

struct Change
{
    float Delta;
    bool FromLocalPlayerHit; // the attacker's own hit on its copy (HookDamageActor), not a broadcast
};

// Owner: ActorValueService::OnHealthChangeBroadcast local branch (ForceActorValue, then Kill when allowed).
bool OwnerApply(Copy& aOwner, float aDelta, bool aIsEssential = false)
{
    if (aOwner.Dead)
        return false;
    aOwner.Health += aDelta;
    if (ShouldKillRemoteOnZeroHealth(false, aIsEssential, aOwner.Dead, aOwner.Health))
    {
        aOwner.Dead = true;
        return true; // RunDeathStateUpdates sends RequestDeathStateChange
    }
    return false;
}

// The engine side of both paths: RestoreActorValue -> HandleHealthDamage kills (or, for essentials, puts into
// bleedout) any living actor whose health reaches zero. Dead here means "crossed zero on this client".
void EngineSetHealth(Copy& aCopy, float aHealth)
{
    aCopy.Health = aHealth;
    if (!aCopy.Dead && aCopy.Health <= 0.f)
        aCopy.Dead = true;
}

// Non-owner: broadcast delta (OnHealthChangeBroadcast remote branch) or its own player's hit (HookDamageActor).
void CopyApply(Copy& aCopy, const Change& acChange)
{
    const float cTarget = aCopy.Health + acChange.Delta;
    if (acChange.FromLocalPlayerHit && ShouldApplyHitNatively(true, aCopy.Dead, cTarget <= 0.f))
    {
        EngineSetHealth(aCopy, cTarget); // RealDamageActor
        return;
    }
    EngineSetHealth(aCopy, RemoteHealthAfterChange(aCopy.Dead, cTarget)); // ForceActorValue(DAMAGE)
}

// NotifyDeathStateChange from the owner -> ExecuteRemoteDeathState -> Actor::Kill().
void CopyDeath(Copy& aCopy)
{
    aCopy.Dead = true;
}
} // namespace

TEST_CASE("A heal racing a hit cannot kill any copy while the owner keeps the actor alive", "[combat.death]")
{
    // Owner B heals +30 (applied at once and relayed); attacker A hits -50 at 40 HP. The server relays A's hit first.
    const Change cHeal{+30.f, false};
    const Change cHit{-50.f, false};

    Copy owner{40.f};
    bool ownerSignalledDeath = OwnerApply(owner, cHeal.Delta);
    ownerSignalledDeath |= OwnerApply(owner, cHit.Delta);
    REQUIRE_FALSE(owner.Dead);
    REQUIRE(owner.Health == 20.f);
    REQUIRE_FALSE(ownerSignalledDeath);

    // Attacker: its own hit lands first (natively), the heal arrives later.
    Copy attacker{40.f};
    CopyApply(attacker, {cHit.Delta, true});
    CopyApply(attacker, cHeal);
    // Observer: relay order, hit first.
    Copy observer{40.f};
    CopyApply(observer, cHit);
    CopyApply(observer, cHeal);

    // Before AUD-CMB-01 both copies crossed zero and were killed locally; the owner never sends IsDead=false.
    CHECK_FALSE(attacker.Dead);
    CHECK_FALSE(observer.Dead);
    CHECK(attacker.Health > 0.f);
    CHECK(observer.Health > 0.f);
}

TEST_CASE("No ordering of a delta multiset kills a copy before the owner's signal", "[combat.death]")
{
    std::vector<Change> changes{{-50.f, false}, {+30.f, false}, {-15.f, false}, {+5.f, false}, {-25.f, false}};
    std::sort(changes.begin(), changes.end(), [](const Change& a, const Change& b) { return a.Delta < b.Delta; });

    size_t permutations = 0;
    do
    {
        ++permutations;
        Copy copy{40.f};
        for (const auto& change : changes)
        {
            CopyApply(copy, change);
            REQUIRE_FALSE(copy.Dead);
            REQUIRE(copy.Health > 0.f);
        }
    } while (std::next_permutation(changes.begin(), changes.end(),
                                   [](const Change& a, const Change& b) { return a.Delta < b.Delta; }));
    CHECK(permutations == 120);
}

TEST_CASE("A real lethal hit kills every copy through the owner", "[combat.death]")
{
    const Change cHit{-50.f, false};

    Copy owner{40.f};
    Copy attacker{40.f};
    Copy observer{40.f};

    CopyApply(attacker, {cHit.Delta, true});
    CopyApply(observer, cHit);
    // Until the owner decides, the copies stand at the floor instead of dying on their own sum.
    CHECK_FALSE(attacker.Dead);
    CHECK_FALSE(observer.Dead);
    CHECK(attacker.Health == 1.f);
    CHECK(observer.Health == 1.f);

    REQUIRE(OwnerApply(owner, cHit.Delta));
    CopyDeath(attacker);
    CopyDeath(observer);
    CHECK(owner.Dead);
    CHECK(attacker.Dead);
    CHECK(observer.Dead);
}

TEST_CASE("The attacker's non-lethal hits stay native and essential owners keep bleedout to themselves", "[combat.death]")
{
    // Non-lethal hit: native path, exact value.
    Copy attacker{40.f};
    CopyApply(attacker, {-15.f, true});
    CHECK(attacker.Health == 25.f);

    // AUD-CMB-03: a lethal hit on an essential NPC's copy stays above zero (no remote bleedout); the essential owner
    // does not die from the delta either and handles bleedout natively.
    Copy essentialCopy{10.f};
    CopyApply(essentialCopy, {-50.f, true});
    CHECK_FALSE(essentialCopy.Dead);
    CHECK(essentialCopy.Health == 1.f);

    Copy essentialOwner{10.f};
    CHECK_FALSE(OwnerApply(essentialOwner, -50.f, true));
    CHECK_FALSE(essentialOwner.Dead);

    // A remote corpse keeps the native path (unchanged behaviour) and stays dead.
    Copy corpse{0.f, true};
    CopyApply(corpse, {-10.f, true});
    CHECK(corpse.Dead);
}

TEST_CASE("Clamped copies converge to the owner's settled health", "[combat.death]")
{
    // The heal race again: owner B ends at 20, the copies at 31 because the hit was floored at 1 before the heal.
    Copy owner{40.f};
    OwnerApply(owner, +30.f);
    OwnerApply(owner, -50.f);
    Copy attacker{40.f};
    CopyApply(attacker, {-50.f, true});
    CopyApply(attacker, {+30.f, false});
    Copy observer{40.f};
    CopyApply(observer, {-50.f, false});
    CopyApply(observer, {+30.f, false});
    REQUIRE(owner.Health == 20.f);
    REQUIRE(attacker.Health == 31.f);
    REQUIRE(observer.Health == 31.f);

    // An owner absolute arriving while this client's own changes are recent may predate them: ignored.
    CHECK_FALSE(ShouldReanchorRemoteHealth(false, attacker.Health, owner.Health, 0));
    CHECK_FALSE(ShouldReanchorRemoteHealth(false, attacker.Health, owner.Health, kRemoteHealthQuietMs - 1));

    // The owner re-sends its unchanged health once after kOwnerHealthSettleMs; copies are quiet by then and re-anchor.
    CHECK_FALSE(ShouldSendSettledHealth(false, kOwnerHealthSettleMs - 1));
    CHECK(ShouldSendSettledHealth(false, kOwnerHealthSettleMs));
    CHECK_FALSE(ShouldSendSettledHealth(true, kOwnerHealthSettleMs * 10)); // once per burst of changes
    STATIC_REQUIRE(kOwnerHealthSettleMs > kRemoteHealthQuietMs);
    for (Copy* pCopy : {&attacker, &observer})
    {
        REQUIRE(ShouldReanchorRemoteHealth(pCopy->Dead, pCopy->Health, owner.Health, kOwnerHealthSettleMs));
        EngineSetHealth(*pCopy, RemoteHealthAfterChange(pCopy->Dead, owner.Health));
        CHECK(pCopy->Health == owner.Health);
        CHECK_FALSE(pCopy->Dead);
    }
    // Converged copies do not churn on the next absolute.
    CHECK_FALSE(ShouldReanchorRemoteHealth(false, attacker.Health, owner.Health + 0.25f, kOwnerHealthSettleMs));
}

TEST_CASE("Owner absolutes never kill or revive a copy", "[combat.death]")
{
    // An absolute at or below zero (owner about to report its death) only lowers the copy to the floor.
    Copy copy{30.f};
    REQUIRE(ShouldReanchorRemoteHealth(copy.Dead, copy.Health, 0.f, kRemoteHealthQuietMs));
    EngineSetHealth(copy, RemoteHealthAfterChange(copy.Dead, 0.f));
    CHECK_FALSE(copy.Dead);
    CHECK(copy.Health == 1.f);

    // A dead copy waits for NotifyDeathStateChange(false); health alone never resurrects it.
    Copy corpse{0.f, true};
    CHECK_FALSE(ShouldReanchorRemoteHealth(corpse.Dead, corpse.Health, 50.f, kRemoteHealthQuietMs * 10));
}

TEST_CASE("A delta folded into a pending copy never stores lethal health", "[combat.death]")
{
    // EVB-REV-CMB-01 F1: the copy waits for 3D (WaitingFor3D); the spawn applies the stored value natively later.
    constexpr uint32_t cHealth = 24; // ActorValueInfo::kHealth
    std::unordered_map<uint32_t, float> values{{cHealth, 40.f}};

    REQUIRE(FoldPendingRemoteHealth(values, cHealth, nullptr, false, -50.f));
    CHECK(values[cHealth] == 1.f); // floored like a loaded copy
    Copy loaded{40.f};
    EngineSetHealth(loaded, values[cHealth]); // what RunSpawnUpdates applies when 3D loads
    CHECK_FALSE(loaded.Dead);

    // A heal racing the hit then moves it up from the floor, as on loaded copies.
    REQUIRE(FoldPendingRemoteHealth(values, cHealth, nullptr, false, +30.f));
    CHECK(values[cHealth] == 31.f);

    // A copy the server already reports dead keeps the raw value; its death is applied by Kill() (KillAfter).
    std::unordered_map<uint32_t, float> dead{{cHealth, 5.f}};
    REQUIRE(FoldPendingRemoteHealth(dead, cHealth, nullptr, true, -50.f));
    CHECK(dead[cHealth] == -45.f);

    // Without stored health: the live copy's value is the base, or nothing changes without one.
    std::unordered_map<uint32_t, float> empty;
    CHECK_FALSE(FoldPendingRemoteHealth(empty, cHealth, nullptr, false, -50.f));
    CHECK(empty.empty());
    const float cLive = 20.f;
    REQUIRE(FoldPendingRemoteHealth(empty, cHealth, &cLive, false, -50.f));
    CHECK(empty[cHealth] == 1.f);

    // A non-finite result never reaches the spawn values.
    CHECK_FALSE(FoldPendingRemoteHealth(values, cHealth, nullptr, false, std::numeric_limits<float>::infinity()));
    CHECK(values[cHealth] == 31.f);
}

TEST_CASE("Non-owner spawn and reconcile never apply the server's lethal health mirror to a living copy", "[combat.death]")
{
    // EVB-REV-CMB-01 F2: the server mirror took a disputed lethal hit (health 0) while the owner kept the actor alive
    // and has not ruled (IsDead false). An observer spawns or reconciles the copy in that window.
    const float cMirrorHealth = 0.f;
    const bool cServerSaysDead = false;
    Copy observer{40.f};
    REQUIRE(ShouldClampNonOwnerLethalHealth(cServerSaysDead, observer.Dead));
    // SanitizeActorValuesBeforeKill(values, true) raises lethal health to 1 before SetActorValues.
    EngineSetHealth(observer, cMirrorHealth <= 0.f ? 1.f : cMirrorHealth);
    CHECK_FALSE(observer.Dead);

    // A server-reported death is still clamped first and applied by Kill() afterwards (KillAfter).
    CHECK(ShouldClampNonOwnerLethalHealth(true, false));
    CHECK(ShouldClampNonOwnerLethalHealth(true, true));
    // A copy that is already dead while the server says alive is revived first (RespawnFirst); no clamp is needed.
    CHECK_FALSE(ShouldClampNonOwnerLethalHealth(false, true));
}

TEST_CASE("The local player's floored lethal hit keeps its kill credit only for a prompt owner ruling", "[combat.death]")
{
    // EVB-REV-CMB-01 F3: before AUD-CMB-01 the attacker's native blow passed the player to KillImpl.
    CHECK(ShouldCreditLocalKiller(true, 0));
    CHECK(ShouldCreditLocalKiller(true, kLethalHitCreditMs - 1));
    CHECK_FALSE(ShouldCreditLocalKiller(true, kLethalHitCreditMs));
    CHECK_FALSE(ShouldCreditLocalKiller(true, -1));
    CHECK_FALSE(ShouldCreditLocalKiller(false, 0));
}

TEST_CASE("The owner re-offers a death transition the transport refused (EVR-01)", "[combat.death]")
{
    // Exhaustive model of Astra's admission experiment: four polls with every admit/refuse pattern, then a fifth
    // admitted poll. The native actor stays dead throughout; the observer learns only admitted requests.
    int converged = 0;
    for (int pattern = 0; pattern < 16; ++pattern)
    {
        bool sent = false;
        bool observerDead = false;
        int admittedSends = 0;
        for (int poll = 0; poll < 5; ++poll)
        {
            constexpr bool cNativeDead = true;
            if (cNativeDead == sent)
                continue;
            const bool cAdmitted = poll == 4 || ((pattern >> poll) & 1) != 0;
            sent = NextSentDeathState(sent, cNativeDead, cAdmitted);
            if (cAdmitted)
            {
                observerDead = true;
                ++admittedSends;
            }
        }
        CHECK(admittedSends == 1); // admitted once, never duplicated by later polls
        converged += observerDead ? 1 : 0;
    }
    CHECK(converged == 16);

    // A refusal keeps the previous mark; an admission takes the native state (death and revival alike).
    CHECK_FALSE(NextSentDeathState(false, true, false));
    CHECK(NextSentDeathState(false, true, true));
    CHECK(NextSentDeathState(true, false, false));
    CHECK_FALSE(NextSentDeathState(true, false, true));
}
