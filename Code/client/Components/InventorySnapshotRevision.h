#pragma once

#include <cstdint>

// A no-op mutation can need another correction at the same authoritative revision.
class InventorySnapshotRevision
{
public:
    [[nodiscard]] bool Accepts(uint64_t aRevision) const noexcept
    {
        return aRevision != 0 && aRevision >= m_revision;
    }

    void Record(uint64_t aRevision) noexcept
    {
        if (aRevision > m_revision)
            m_revision = aRevision;
    }

private:
    uint64_t m_revision{};
};
