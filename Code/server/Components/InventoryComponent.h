#pragma once

#ifndef TP_INTERNAL_COMPONENTS_GUARD
#error Include Components.h instead
#endif

#include <Structs/Inventory.h>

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

    void ApplyEquipment(const Inventory& acEquipment) noexcept
    {
        m_content.UpdateEquipment(acEquipment);
        ++m_revision;
    }

private:
    Inventory m_content{};
    uint64_t m_revision = 0;
};
