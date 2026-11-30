#pragma once

#include "Message.h"
#include <Structs/Inventory.h>

struct NotifyInventorySnapshot final : ServerMessage
{
    static constexpr ServerOpcode Opcode = kNotifyInventorySnapshot;

    NotifyInventorySnapshot()
        : ServerMessage(Opcode)
    {
    }

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    uint32_t ServerId{};
    uint32_t OwnershipEpoch{};
    uint32_t Cookie{};
    uint64_t Revision{};
    Inventory CurrentInventory{};
};
