#pragma once

#include "Message.h"

struct RequestInventorySnapshot final : ClientMessage
{
    static constexpr ClientOpcode Opcode = kRequestInventorySnapshot;

    RequestInventorySnapshot()
        : ClientMessage(Opcode)
    {
    }

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    uint32_t ServerId{};
    uint32_t OwnershipEpoch{};
    uint32_t Cookie{};
};
