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

    void ApplyDelta(const Inventory::Entry& acEntry) noexcept
    {
        if (acEntry.Count == 0)
            return;

        m_content.AddOrRemoveEntry(acEntry);
        ++m_revision;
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
