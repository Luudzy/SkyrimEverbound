#pragma once

#include "Message.h"
#include <Structs/Inventory.h>

struct NotifyInventorySnapshot : ServerMessage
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

protected:
    explicit NotifyInventorySnapshot(ServerOpcode aOpcode) : ServerMessage(aOpcode) {}
};

struct NotifyCausalInventoryCorrection final : NotifyInventorySnapshot
{
    static constexpr ServerOpcode Opcode = kNotifyCausalInventoryCorrection;

    NotifyCausalInventoryCorrection() : NotifyInventorySnapshot(Opcode) {}

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    uint64_t AckOperationId{};
};
