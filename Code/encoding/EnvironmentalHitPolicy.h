#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

// RQ/STAB-030: replication of the root trigger of an environmental destruction chain.
//
// Every client simulates the destructible world locally and runs the scripts attached to it. What diverges is the
// *trigger*: a hit from a player or an owned actor lands only on the client that owns the shooter, so the peers never
// start the chain. The root hit is therefore replicated and each peer replays it into its own dispatcher with the
// attacker attributed to the remote actor; the stages, effects and explosions that follow are produced locally and
// are never replicated one by one.
namespace EnvironmentalHit
{
// Only the low nibble of TESHitEvent::Flags is meaningful (power attack, sneak attack, bash, blocked).
inline constexpr uint8_t kFlagMask = 0x0F;

// A target may become a root at most once per cooldown. The cooldown is longer than the local cascade latency
// observed on 1.7.104.0 (hit to first stage event is about 0.1 s, the whole lamp and oil chain about 2 s).
inline constexpr uint64_t kTargetCooldownMs = 3000;
inline constexpr size_t kMaxTrackedTargets = 32;

// Roots forwarded per window. Real play produces a handful per minute; the budget only bounds a flood.
inline constexpr size_t kMaxBudget = 16;
inline constexpr size_t kDefaultBudget = 8;
inline constexpr uint64_t kBudgetWindowMs = 1000;

// A reported root is held until the target is seen to change destruction stage. Only a reference that is destructible and
// reacts to the hit ever advances, so non-destructible scripted objects, doors and walls are never reported or replayed.
inline constexpr uint64_t kStageConfirmationWindowMs = 1500;
inline constexpr size_t kMaxPendingRoots = 16;
// The stage change of a chain can be dispatched slightly before the hit event of the same swing reaches the main thread
// (or before its hit event is published); a stage seen up to this long before the hit still confirms it.
inline constexpr uint64_t kStageLeadMs = 250;
// A native hit on this client starts the local chain within about 0.1 s. Replays are suppressed for this short settle
// window only; afterwards IsIntactStage decides, so a native hit that never advanced the stage cannot block a root.
inline constexpr uint64_t kNativeHitSettleMs = 500;

// Milliseconds from aAtMs to aNowMs; a clock that moved backwards yields the maximum so every window test fails closed.
[[nodiscard]] constexpr uint64_t Elapsed(uint64_t aNowMs, uint64_t aAtMs) noexcept
{
    return aNowMs >= aAtMs ? aNowMs - aAtMs : UINT64_MAX;
}

// A destructible reference that has never been damaged reports stage -1. Replaying a root onto a reference that
// already advanced (by its own local cascade, by a relayed projectile that hit natively, or by an earlier replay)
// would repeat the chain, so the receiver only replays onto an intact target.
[[nodiscard]] constexpr bool IsIntactStage(int32_t aStage) noexcept
{
    return aStage < 0;
}

[[nodiscard]] constexpr uint8_t SanitizeFlags(uint8_t aFlags) noexcept
{
    return static_cast<uint8_t>(aFlags & kFlagMask);
}

// Targets that were hit natively on this client. A native hit already started (or is about to start) the local chain, so a
// replay of the same root on top of it would run the script twice. Fixed size, overwrites the oldest entry when full.
class RecentTargets
{
public:
    void Note(uint64_t aKey, uint64_t aNowMs) noexcept
    {
        Slot* pSlot = nullptr;
        for (Slot& slot : m_slots)
        {
            if (slot.Used && slot.Key == aKey)
            {
                pSlot = &slot;
                break;
            }
            if (!slot.Used && !pSlot)
                pSlot = &slot;
        }
        if (!pSlot)
        {
            pSlot = &m_slots[0];
            for (Slot& slot : m_slots)
            {
                if (slot.AtMs < pSlot->AtMs)
                    pSlot = &slot;
            }
        }
        *pSlot = Slot{aKey, aNowMs, true};
    }

    // A clock that moved backwards counts as recent: the caller then declines to replay, which is the safe direction.
    [[nodiscard]] bool WasRecent(uint64_t aKey, uint64_t aNowMs, uint64_t aWindowMs) const noexcept
    {
        for (const Slot& slot : m_slots)
        {
            if (slot.Used && slot.Key == aKey)
                return aNowMs < slot.AtMs || aNowMs - slot.AtMs < aWindowMs;
        }
        return false;
    }

    void Reset() noexcept { m_slots = {}; }

private:
    struct Slot
    {
        uint64_t Key{};
        uint64_t AtMs{};
        bool Used{};
    };

    std::array<Slot, kMaxTrackedTargets> m_slots{};
};

// Roots reported by hits that have not yet been seen to advance a destruction stage, and the stage changes seen
// recently. A root is confirmed by a stage change of the same target in either order, so a stage event that is
// dispatched before the hit task runs on the main thread still confirms it. Fixed size, allocation free, main thread only.
template <typename Payload>
class PendingRootTable
{
public:
    enum class Outcome
    {
        Parked,
        Confirmed,
        Refused
    };

    // A hit landed at aHitMs. Confirmed when the stage change of the same target was already seen (aConfirmed is filled);
    // otherwise parked, refreshing an earlier root of the same target. Refused when every slot holds a live root.
    [[nodiscard]] Outcome Park(uint64_t aKey, const Payload& acPayload, uint64_t aHitMs, uint64_t aNowMs, Payload& aConfirmed) noexcept
    {
        ExpireRoots(aNowMs);
        for (Stage& stage : m_stages)
        {
            if (!stage.Used || stage.Key != aKey)
                continue;
            stage.Used = false;
            if (Elapsed(aNowMs, stage.AtMs) < kStageConfirmationWindowMs && stage.AtMs + kStageLeadMs >= aHitMs)
            {
                aConfirmed = acPayload;
                return Outcome::Confirmed;
            }
        }

        Root* pFree = nullptr;
        for (Root& root : m_roots)
        {
            if (root.Used && root.Key == aKey)
            {
                root.Value = acPayload;
                root.AtMs = aHitMs;
                return Outcome::Parked;
            }
            if (!root.Used && !pFree)
                pFree = &root;
        }
        if (!pFree)
            return Outcome::Refused;
        *pFree = Root{aKey, acPayload, aHitMs, true};
        return Outcome::Parked;
    }

    // The target changed destruction stage at aStageMs. True (and aConfirmed filled) when it confirms a parked root, which
    // is then consumed; otherwise the stage is remembered for a hit that is still on its way to the main thread.
    [[nodiscard]] bool OnStage(uint64_t aKey, uint64_t aStageMs, uint64_t aNowMs, Payload& aConfirmed) noexcept
    {
        ExpireRoots(aNowMs);
        for (Root& root : m_roots)
        {
            if (root.Used && root.Key == aKey && aStageMs + kStageLeadMs >= root.AtMs)
            {
                root.Used = false;
                aConfirmed = root.Value;
                return true;
            }
        }
        NoteStage(aKey, aStageMs);
        return false;
    }

    [[nodiscard]] size_t PendingCount() const noexcept
    {
        size_t count = 0;
        for (const Root& root : m_roots)
            count += root.Used ? 1 : 0;
        return count;
    }

    void Reset() noexcept
    {
        m_roots = {};
        m_stages = {};
    }

private:
    struct Root
    {
        uint64_t Key{};
        Payload Value{};
        uint64_t AtMs{};
        bool Used{};
    };
    struct Stage
    {
        uint64_t Key{};
        uint64_t AtMs{};
        bool Used{};
    };

    void ExpireRoots(uint64_t aNowMs) noexcept
    {
        for (Root& root : m_roots)
        {
            if (root.Used && Elapsed(aNowMs, root.AtMs) >= kStageConfirmationWindowMs)
                root.Used = false;
        }
    }

    void NoteStage(uint64_t aKey, uint64_t aAtMs) noexcept
    {
        Stage* pSlot = nullptr;
        for (Stage& stage : m_stages)
        {
            if (stage.Used && stage.Key == aKey)
            {
                pSlot = &stage;
                break;
            }
            if (!stage.Used && !pSlot)
                pSlot = &stage;
        }
        if (!pSlot)
        {
            pSlot = &m_stages[0];
            for (Stage& stage : m_stages)
            {
                if (stage.AtMs < pSlot->AtMs)
                    pSlot = &stage;
            }
        }
        *pSlot = Stage{aKey, aAtMs, true};
    }

    std::array<Root, kMaxPendingRoots> m_roots{};
    std::array<Stage, kMaxPendingRoots> m_stages{};
};

// Allocation free limiter: one root per target per cooldown and a bounded number of roots per window.
// It fails closed: when every slot is held by a live target the new root is refused.
class RootLimiter
{
public:
    explicit RootLimiter(size_t aBudget = kDefaultBudget) noexcept
        : m_budget(aBudget == 0 ? 1 : (aBudget > kMaxBudget ? kMaxBudget : aBudget))
    {
    }

    [[nodiscard]] bool TryAdmit(uint64_t aTargetKey, uint64_t aNowMs) noexcept
    {
        if (m_admitted == m_budget)
        {
            const uint64_t cOldest = m_ring[m_next];
            if (aNowMs < cOldest || aNowMs - cOldest < kBudgetWindowMs)
                return false;
        }

        Slot* pFree = nullptr;
        for (Slot& slot : m_slots)
        {
            if (slot.Used && slot.ExpiresMs <= aNowMs)
                slot.Used = false;
            if (!slot.Used)
            {
                if (!pFree)
                    pFree = &slot;
                continue;
            }
            if (slot.Key == aTargetKey)
                return false;
        }
        if (!pFree)
            return false;

        *pFree = Slot{aTargetKey, aNowMs + kTargetCooldownMs, true};
        m_ring[m_next] = aNowMs;
        m_next = (m_next + 1) % m_budget;
        if (m_admitted < m_budget)
            ++m_admitted;
        return true;
    }

    void Reset() noexcept
    {
        m_slots = {};
        m_ring = {};
        m_next = 0;
        m_admitted = 0;
    }

private:
    struct Slot
    {
        uint64_t Key{};
        uint64_t ExpiresMs{};
        bool Used{};
    };

    std::array<Slot, kMaxTrackedTargets> m_slots{};
    std::array<uint64_t, kMaxBudget> m_ring{};
    size_t m_budget;
    size_t m_next{0};
    size_t m_admitted{0};
};
} // namespace EnvironmentalHit
