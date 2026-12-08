#pragma once

#include <Structs/Inventory.h>
#include <cstdint>

struct InventoryTransferEvent
{
    uint32_t SourceFormId{};
    uint32_t DestFormId{};
    uint32_t SourceServerId{};
    uint32_t SourceEpoch{};
    uint32_t DestServerId{};
    uint32_t DestEpoch{};
    Inventory::Entry Stack{}; // Count == 0 (identity only)
    uint32_t Quantity{};
    bool IsWithdraw{}; // true: Shared -> Player, false: Player -> Shared
    uint64_t OperationId{};
};
