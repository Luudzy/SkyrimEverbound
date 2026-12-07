#pragma once

#include "Faction.h"

using TiltedPhoques::Vector;

struct Factions
{
    static constexpr size_t kMaxEntriesPerList = 0x1FF;

    // Keep even a batch of maximum-sized actor snapshots within the transport message budget.
    static constexpr size_t kSnapshotsPerPacket = 32;

    [[nodiscard]] bool FitsWire() const noexcept
    {
        return NpcFactions.size() <= kMaxEntriesPerList && ExtraFactions.size() <= kMaxEntriesPerList;
    }

    Factions() = default;
    ~Factions() = default;

    bool operator==(const Factions& acRhs) const noexcept;
    bool operator!=(const Factions& acRhs) const noexcept;

    void Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept;
    void Deserialize(TiltedPhoques::Buffer::Reader& aReader);

    Vector<Faction> NpcFactions;
    Vector<Faction> ExtraFactions;
};
