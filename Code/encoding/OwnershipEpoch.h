#pragma once

#include <cstdint>

namespace OwnershipEpoch
{
constexpr uint32_t Next(uint32_t aCurrent) noexcept
{
    const uint32_t next = aCurrent + 1u;
    return next == 0 ? 1u : next;
}

// Transfer messages are ordered within a live connection. Use serial-number arithmetic so the reserved
// zero at wrap does not make a newly issued epoch appear older. Half the sequence space is ambiguous.
constexpr bool IsNewer(uint32_t aCandidate, uint32_t aCurrent) noexcept
{
    if (aCandidate == 0)
        return false;
    if (aCurrent == 0)
        return true;

    const uint32_t distance = aCandidate - aCurrent;
    return distance != 0 && distance < (uint32_t{1} << 31);
}
}
