#pragma once

// Bounded corpse dormancy (ADR-0015, EXPERIMENTAL, disabled by default).
//
// When a dead actor loses every eligible owner the server used to destroy its entity, together with the knowledge that it
// was a corpse and what loot it still held. A dormant record keeps just enough to adopt the corpse again when a player
// returns: canonical identity & narrative provenance, confirmed death, the inventory that is still there (revisioned),
// where it lies and when it was parked. It is a pure, deterministic container (time is injected) so its invariants can
// be tested without a server.
//
// Invariants (each covered by TPTests [corpse.dormancy]):
//  - disabled by default; nothing is parked while disabled;
//  - only a CONFIRMED-dead actor removed due to owner departure / cell unload can be parked, and activation always
//    returns a dead actor: a living actor is never created or revived from here;
//  - loot only ever removes items, revisions only move forward: a delayed older snapshot or an "add" can never restore an
//    item that was already looted;
//  - activation supports two-phase reservation and rollback so failed reactivation never loses a corpse or its loot;
//  - quest-reference corpses are protected ahead of ordinary corpses during capacity eviction and purged on quest stop;
//  - the store is bounded by record count, total bytes and lifetime; eviction is oldest-first and reported.

#include <TiltedCore/Stl.hpp>
#include <TiltedCore/Allocator.hpp>
#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/ViewBuffer.hpp>
#include <TiltedCore/Serialization.hpp>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <Structs/GameId.h>
#include <Structs/Inventory.h>

#include <cstdint>
#include <map>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

namespace Dormancy
{
inline constexpr uint32_t kNoParty = 0xFFFFFFFFu;

struct Limits
{
    uint32_t MaxRecords = 256;
    uint64_t MaxBytes = 4ull * 1024 * 1024;
    uint64_t LifetimeMs = 30ull * 60 * 1000;
};

// Canonical identity + narrative provenance: survives server id reuse (LastServerId is kept for diagnostics only).
struct Identity
{
    GameId Reference{};
    uint32_t Generation = 0;
    uint32_t QuestAliasId = 0;
    GameId QuestId{};
    uint32_t QuestInstance = 0;
    uint32_t PartyId = kNoParty;
    uint32_t RegistrantId = 0;

    bool operator<(const Identity& aRhs) const noexcept
    {
        return std::tie(
                   Reference.ModId, Reference.BaseId, Generation, QuestAliasId,
                   QuestId.ModId, QuestId.BaseId, QuestInstance, PartyId, RegistrantId) <
               std::tie(
                   aRhs.Reference.ModId, aRhs.Reference.BaseId, aRhs.Generation, aRhs.QuestAliasId,
                   aRhs.QuestId.ModId, aRhs.QuestId.BaseId, aRhs.QuestInstance, aRhs.PartyId, aRhs.RegistrantId);
    }

    bool operator==(const Identity& aRhs) const noexcept
    {
        return Reference == aRhs.Reference && Generation == aRhs.Generation && QuestAliasId == aRhs.QuestAliasId &&
               QuestId == aRhs.QuestId && QuestInstance == aRhs.QuestInstance && PartyId == aRhs.PartyId &&
               RegistrantId == aRhs.RegistrantId;
    }

    [[nodiscard]] bool IsQuestProvenance() const noexcept { return QuestId != GameId{} || QuestAliasId != 0; }
};

enum class ParkReason : uint8_t
{
    OwnerDeparted,
    CellUnloaded,
    ExplicitlyDestroyed,
    QuestStopped,
    Respawned
};

struct Record
{
    Identity Who;
    uint32_t LastServerId = 0;
    bool ConfirmedDead = false;
    bool HasQuestReference = false;
    uint64_t InventoryRevision = 0;
    Inventory Loot{};
    GameId WorldSpace{};
    GameId Cell{};
    float X = 0.f, Y = 0.f, Z = 0.f;
    uint64_t ParkedAtMs = 0;
    ParkReason Reason = ParkReason::OwnerDeparted;

    [[nodiscard]] bool IsProtectedQuestRecord() const noexcept
    {
        return HasQuestReference || Who.IsQuestProvenance() || Loot.ContainsQuestItems();
    }
};

struct Reservation
{
    uint64_t Token = 0;
    Record Data{};
};

enum class ParkResult
{
    Parked,
    Replaced,
    Disabled,
    NotConfirmedDead,
    IneligibleReason,
    TooLarge,
    StaleRevision,
    Reserved
};

enum class LootResult
{
    Applied,
    UnknownRecord,
    StaleRevision,
    RejectedAdd, // an entry with a positive count: dormancy never gives items back
    Reserved
};

inline uint64_t ApproximateBytes(const Record& aRecord) noexcept
{
    uint64_t bytes = sizeof(Record);
    for (const auto& entry : aRecord.Loot.Entries)
        bytes += sizeof(Inventory::Entry) + entry.EnchantData.Effects.size() * sizeof(Inventory::EffectItem);
    return bytes;
}

class Store
{
  public:
    void Configure(const bool aEnabled, const Limits& aLimits = {}) noexcept
    {
        m_enabled = aEnabled;
        m_limits = aLimits;
        if (!aEnabled)
            Clear();
        else
            EvictOverLimits();
    }

    [[nodiscard]] bool Enabled() const noexcept { return m_enabled; }
    [[nodiscard]] size_t Count() const noexcept { return m_records.size(); }
    [[nodiscard]] uint64_t Bytes() const noexcept { return m_bytes; }
    [[nodiscard]] uint32_t EvictedTotal() const noexcept { return m_evicted; }

    void Clear() noexcept
    {
        m_records.clear();
        m_bytes = 0;
    }

    ParkResult Park(Record aRecord, const uint64_t aNowMs) noexcept
    {
        if (!m_enabled)
            return ParkResult::Disabled;
        if (!aRecord.ConfirmedDead)
            return ParkResult::NotConfirmedDead;
        if (aRecord.Reason != ParkReason::OwnerDeparted && aRecord.Reason != ParkReason::CellUnloaded)
            return ParkResult::IneligibleReason;
        if (m_limits.MaxRecords == 0)
            return ParkResult::TooLarge;

        const uint64_t bytes = ApproximateBytes(aRecord);
        if (bytes > m_limits.MaxBytes)
            return ParkResult::TooLarge;

        aRecord.ParkedAtMs = aNowMs;
        bool replaced = false;
        if (const auto it = m_records.find(aRecord.Who); it != m_records.end())
        {
            if (it->second.ReservationToken != 0)
                return ParkResult::Reserved;
            // Only a newer revision may replace the record. Repeated park calls cannot restore loot or renew TTL.
            if (aRecord.InventoryRevision <= it->second.Data.InventoryRevision)
                return ParkResult::StaleRevision;
            m_bytes -= ApproximateBytes(it->second.Data);
            m_records.erase(it);
            replaced = true;
        }

        m_bytes += bytes;
        m_records.emplace(aRecord.Who, StoredRecord{std::move(aRecord), 0});
        EvictOverLimits();
        return replaced ? ParkResult::Replaced : ParkResult::Parked;
    }

    // Looting a dormant corpse: only removals (negative counts) with a newer revision.
    LootResult ApplyLoot(const Identity& aWho, const uint64_t aRevision, const std::vector<Inventory::Entry>& aRemoved) noexcept
    {
        const auto it = m_records.find(aWho);
        if (it == m_records.end())
            return LootResult::UnknownRecord;
        if (it->second.ReservationToken != 0)
            return LootResult::Reserved;
        if (aRevision <= it->second.Data.InventoryRevision)
            return LootResult::StaleRevision;
        for (const auto& entry : aRemoved)
        {
            if (entry.Count > 0)
                return LootResult::RejectedAdd;
        }

        m_bytes -= ApproximateBytes(it->second.Data);
        for (const auto& entry : aRemoved)
            it->second.Data.Loot.AddOrRemoveEntry(entry);
        it->second.Data.InventoryRevision = aRevision;
        m_bytes += ApproximateBytes(it->second.Data);
        return LootResult::Applied;
    }

    // Two-phase activation: reserve before creating the live entity, then commit or roll back on failure.
    std::optional<Reservation> Reserve(const Identity& aWho, const uint64_t aNowMs) noexcept
    {
        const auto it = m_records.find(aWho);
        if (it == m_records.end() || it->second.ReservationToken != 0)
            return std::nullopt;

        if (IsExpired(it->second.Data, aNowMs))
        {
            m_bytes -= ApproximateBytes(it->second.Data);
            m_records.erase(it);
            ++m_evicted;
            return std::nullopt;
        }

        const uint64_t token = ++m_nextReservationToken;
        it->second.ReservationToken = token;
        Reservation res{};
        res.Token = token;
        res.Data = it->second.Data;
        res.Data.ConfirmedDead = true; // activation never produces a living actor
        return res;
    }

    bool CommitReservation(const Identity& aWho, const uint64_t aToken) noexcept
    {
        if (aToken == 0)
            return false;
        const auto it = m_records.find(aWho);
        if (it == m_records.end() || it->second.ReservationToken != aToken)
            return false;

        m_bytes -= ApproximateBytes(it->second.Data);
        m_records.erase(it);
        return true;
    }

    bool RollbackReservation(const Identity& aWho, const uint64_t aToken) noexcept
    {
        if (aToken == 0)
            return false;
        const auto it = m_records.find(aWho);
        if (it == m_records.end() || it->second.ReservationToken != aToken)
            return false;

        it->second.ReservationToken = 0;
        return true;
    }

    // Convenience single-step activation built on Reserve + CommitReservation.
    std::optional<Record> Activate(const Identity& aWho, const uint64_t aNowMs) noexcept
    {
        auto reserved = Reserve(aWho, aNowMs);
        if (!reserved)
            return std::nullopt;
        CommitReservation(aWho, reserved->Token);
        return std::move(reserved->Data);
    }

    uint32_t Expire(const uint64_t aNowMs) noexcept
    {
        uint32_t removed = 0;
        for (auto it = m_records.begin(); it != m_records.end();)
        {
            if (it->second.ReservationToken == 0 && IsExpired(it->second.Data, aNowMs))
            {
                m_bytes -= ApproximateBytes(it->second.Data);
                it = m_records.erase(it);
                ++removed;
                ++m_evicted;
            }
            else
                ++it;
        }
        return removed;
    }

    // Immediately drops all dormant corpses belonging to a stopped quest run in the matching narrative scope.
    uint32_t PurgeQuest(const GameId& aQuestId, const uint32_t aPartyId, const uint32_t aRegistrantId) noexcept
    {
        uint32_t removed = 0;
        for (auto it = m_records.begin(); it != m_records.end();)
        {
            const auto& who = it->first;
            const bool sameScope = who.PartyId == aPartyId && (aPartyId != kNoParty || who.RegistrantId == aRegistrantId);
            if (it->second.ReservationToken == 0 && who.QuestId == aQuestId && sameScope)
            {
                m_bytes -= ApproximateBytes(it->second.Data);
                it = m_records.erase(it);
                ++removed;
            }
            else
                ++it;
        }
        return removed;
    }

    [[nodiscard]] const Record* Find(const Identity& aWho) const noexcept
    {
        const auto it = m_records.find(aWho);
        return it == m_records.end() ? nullptr : &it->second.Data;
    }

    [[nodiscard]] bool IsReserved(const Identity& aWho) const noexcept
    {
        const auto it = m_records.find(aWho);
        return it != m_records.end() && it->second.ReservationToken != 0;
    }

  private:
    struct StoredRecord
    {
        Record Data{};
        uint64_t ReservationToken = 0;
    };

    [[nodiscard]] bool IsExpired(const Record& aRecord, const uint64_t aNowMs) const noexcept
    {
        return aNowMs > aRecord.ParkedAtMs && (aNowMs - aRecord.ParkedAtMs) > m_limits.LifetimeMs;
    }

    void EvictOverLimits() noexcept
    {
        while (!m_records.empty() && (m_records.size() > m_limits.MaxRecords || m_bytes > m_limits.MaxBytes))
        {
            // Evict oldest unreserved non-quest corpse first; only evict protected quest records if no ordinary corpse remains.
            auto pickVictim = [&](const bool aAllowProtected)
            {
                auto victim = m_records.end();
                for (auto it = m_records.begin(); it != m_records.end(); ++it)
                {
                    if (it->second.ReservationToken != 0)
                        continue;
                    if (!aAllowProtected && it->second.Data.IsProtectedQuestRecord())
                        continue;
                    if (victim == m_records.end() || it->second.Data.ParkedAtMs < victim->second.Data.ParkedAtMs)
                        victim = it;
                }
                return victim;
            };

            auto victim = pickVictim(false);
            if (victim == m_records.end())
                victim = pickVictim(true);
            if (victim == m_records.end())
                break; // all remaining records are actively reserved

            m_bytes -= ApproximateBytes(victim->second.Data);
            m_records.erase(victim);
            ++m_evicted;
        }
    }

    bool m_enabled = false;
    Limits m_limits{};
    std::map<Identity, StoredRecord> m_records;
    uint64_t m_bytes = 0;
    uint32_t m_evicted = 0;
    uint64_t m_nextReservationToken = 0;
};
} // namespace Dormancy
