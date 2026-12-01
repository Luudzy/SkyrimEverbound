#pragma once

// Bounded corpse dormancy (ADR-0015, EXPERIMENTAL, disabled by default).
//
// When a dead actor loses every eligible owner the server used to destroy its entity, together with the knowledge that it
// was a corpse and what loot it still held. A dormant record keeps just enough to adopt the corpse again when a player
// returns: canonical identity, confirmed death, the inventory that is still there (revisioned), where it lies and when it
// was parked. It is a pure, deterministic container (time is injected) so its invariants can be tested without a server.
//
// Invariants (each covered by TPTests [corpse.dormancy]):
//  - disabled by default; nothing is parked while disabled;
//  - only a CONFIRMED-dead actor can be parked, and activation always returns a dead actor: a living actor is never created
//    or revived from here;
//  - loot only ever removes items, revisions only move forward: a delayed older snapshot or an "add" can never restore an
//    item that was already looted;
//  - the store is bounded by record count, total bytes and lifetime; eviction is oldest-first and reported;
//  - one record per canonical identity; a record is consumed by activation.
// The limits below are experimental starting points to be measured, not production defaults.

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
#include <utility>
#include <vector>

namespace Dormancy
{
struct Limits
{
    uint32_t MaxRecords = 256;
    uint64_t MaxBytes = 4ull * 1024 * 1024;
    uint64_t LifetimeMs = 30ull * 60 * 1000;
};

// Canonical identity: survives server id reuse (the id is kept for diagnostics only).
struct Identity
{
    GameId Reference{};
    uint32_t Generation = 0;
    uint32_t QuestAliasId = 0;

    bool operator<(const Identity& aRhs) const noexcept
    {
        if (Reference.ModId != aRhs.Reference.ModId)
            return Reference.ModId < aRhs.Reference.ModId;
        if (Reference.BaseId != aRhs.Reference.BaseId)
            return Reference.BaseId < aRhs.Reference.BaseId;
        if (Generation != aRhs.Generation)
            return Generation < aRhs.Generation;
        return QuestAliasId < aRhs.QuestAliasId;
    }
};

struct Record
{
    Identity Who;
    uint32_t LastServerId = 0;
    bool ConfirmedDead = false;
    uint64_t InventoryRevision = 0;
    Inventory Loot{};
    GameId WorldSpace{};
    GameId Cell{};
    float X = 0.f, Y = 0.f, Z = 0.f;
    uint64_t ParkedAtMs = 0;
};

enum class ParkResult
{
    Parked,
    Replaced,
    Disabled,
    NotConfirmedDead,
    TooLarge,
    StaleRevision
};

enum class LootResult
{
    Applied,
    UnknownRecord,
    StaleRevision,
    RejectedAdd // an entry with a positive count: dormancy never gives items back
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

        const uint64_t bytes = ApproximateBytes(aRecord);
        if (bytes > m_limits.MaxBytes)
            return ParkResult::TooLarge;

        aRecord.ParkedAtMs = aNowMs;
        bool replaced = false;
        if (const auto it = m_records.find(aRecord.Who); it != m_records.end())
        {
            // Never go back in time: an older description of the same corpse must not overwrite what was already looted.
            if (aRecord.InventoryRevision < it->second.InventoryRevision)
                return ParkResult::StaleRevision;
            m_bytes -= ApproximateBytes(it->second);
            m_records.erase(it);
            replaced = true;
        }

        m_bytes += bytes;
        m_records.emplace(aRecord.Who, std::move(aRecord));
        EvictOverLimits();
        return replaced ? ParkResult::Replaced : ParkResult::Parked;
    }

    // Looting a dormant corpse: only removals (negative counts) with a newer revision.
    LootResult ApplyLoot(const Identity& aWho, const uint64_t aRevision, const std::vector<Inventory::Entry>& aRemoved) noexcept
    {
        const auto it = m_records.find(aWho);
        if (it == m_records.end())
            return LootResult::UnknownRecord;
        if (aRevision <= it->second.InventoryRevision)
            return LootResult::StaleRevision;
        for (const auto& entry : aRemoved)
        {
            if (entry.Count > 0)
                return LootResult::RejectedAdd;
        }

        m_bytes -= ApproximateBytes(it->second);
        for (const auto& entry : aRemoved)
            it->second.Loot.AddOrRemoveEntry(entry);
        it->second.InventoryRevision = aRevision;
        m_bytes += ApproximateBytes(it->second);
        return LootResult::Applied;
    }

    // Consumes the record when a player returns. Expired records are dropped instead of returned.
    std::optional<Record> Activate(const Identity& aWho, const uint64_t aNowMs) noexcept
    {
        const auto it = m_records.find(aWho);
        if (it == m_records.end())
            return std::nullopt;

        Record record = std::move(it->second);
        m_bytes -= ApproximateBytes(record);
        m_records.erase(it);
        if (aNowMs - record.ParkedAtMs > m_limits.LifetimeMs)
        {
            ++m_evicted;
            return std::nullopt;
        }
        record.ConfirmedDead = true; // activation never produces a living actor
        return record;
    }

    uint32_t Expire(const uint64_t aNowMs) noexcept
    {
        uint32_t removed = 0;
        for (auto it = m_records.begin(); it != m_records.end();)
        {
            if (aNowMs - it->second.ParkedAtMs > m_limits.LifetimeMs)
            {
                m_bytes -= ApproximateBytes(it->second);
                it = m_records.erase(it);
                ++removed;
                ++m_evicted;
            }
            else
                ++it;
        }
        return removed;
    }

    [[nodiscard]] const Record* Find(const Identity& aWho) const noexcept
    {
        const auto it = m_records.find(aWho);
        return it == m_records.end() ? nullptr : &it->second;
    }

  private:
    void EvictOverLimits() noexcept
    {
        while (!m_records.empty() && (m_records.size() > m_limits.MaxRecords || m_bytes > m_limits.MaxBytes))
        {
            auto oldest = m_records.begin();
            for (auto it = m_records.begin(); it != m_records.end(); ++it)
            {
                if (it->second.ParkedAtMs < oldest->second.ParkedAtMs)
                    oldest = it;
            }
            m_bytes -= ApproximateBytes(oldest->second);
            m_records.erase(oldest);
            ++m_evicted;
        }
    }

    bool m_enabled = false;
    Limits m_limits{};
    std::map<Identity, Record> m_records;
    uint64_t m_bytes = 0;
    uint32_t m_evicted = 0;
};
} // namespace Dormancy
