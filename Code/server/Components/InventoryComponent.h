#pragma once

#ifndef TP_INTERNAL_COMPONENTS_GUARD
#error Include Components.h instead
#endif

#include <Structs/Inventory.h>
#include <cassert>
#include <limits>

struct InventoryComponent
{
    const Inventory& GetContent() const noexcept { return m_content; }
    uint64_t GetRevision() const noexcept { return m_revision; }

    void Replace(const Inventory& acContent) noexcept
    {
        m_content = acContent;
        ++m_revision;
    }

    void RestoreFromDormancy(const Inventory& acContent, const uint64_t aRevision) noexcept
    {
        m_content = acContent;
        m_revision = std::max(m_revision + 1, aRevision);
    }

    int32_t ApplyDelta(const Inventory::Entry& acEntry) noexcept
    {
        const int32_t cApplied = m_content.AddOrRemoveEntry(acEntry);
        if (cApplied != 0)
            ++m_revision;
        return cApplied;
    }

    [[nodiscard]] std::optional<int32_t> CountStack(const Inventory::Entry& acStack) const noexcept
    {
        int64_t count = 0;
        for (const auto& entry : m_content.Entries)
        {
            if (entry.Count > 0 && entry.CanBeMerged(acStack))
                count += entry.Count;
            if (count > std::numeric_limits<int32_t>::max())
                return std::nullopt;
        }
        return static_cast<int32_t>(count);
    }

    // The caller owns both components on the server update thread. No inventory event
    // or observer publication may run inside this commit.
    [[nodiscard]] int32_t TransferTo(InventoryComponent& aDestination, const Inventory::Entry& acRequested) noexcept
    {
        if (&aDestination == this || acRequested.Count <= 0 || acRequested.IsQuestItem || acRequested.IsWorn())
            return 0;

        const auto source = std::find_if(m_content.Entries.begin(), m_content.Entries.end(), [&](const Inventory::Entry& acEntry)
        {
            return acEntry.Count > 0 && acEntry.CanBeMerged(acRequested);
        });
        if (source == m_content.Entries.end())
            return 0;

        // Copy the canonical stack before either vector can invalidate references.
        Inventory::Entry change = *source;
        const auto cAvailable = CountStack(change);
        const auto cDestinationCount = aDestination.CountStack(change);
        if (!cAvailable || !cDestinationCount)
            return 0;
        const int32_t cDestinationSpace = std::numeric_limits<int32_t>::max() - *cDestinationCount;
        change.Count = std::min({acRequested.Count, *cAvailable, cDestinationSpace});
        if (change.Count == 0)
            return 0;

        // The credit is the only step that may allocate. Finish it before debiting
        // so that the source needs no rollback. The source was counted with the same
        // stack identity and can remove this exact amount without allocating.
        const int32_t cCredited = aDestination.ApplyDelta(change);
        change.Count = -cCredited;
        [[maybe_unused]] const int32_t cDebited = ApplyDelta(change);
        assert(cDebited == -cCredited);
        return cCredited;
    }

    void ApplyEquipment(const Inventory& acEquipment) noexcept
    {
        m_content.UpdateEquipment(acEquipment);
        ++m_revision;
    }

private:
    Inventory m_content{};
    uint64_t m_revision = 0;
};
