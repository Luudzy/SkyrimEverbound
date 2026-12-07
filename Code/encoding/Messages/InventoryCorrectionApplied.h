#pragma once

#include "Message.h"

struct InventoryCorrectionApplied final : ClientMessage
{
    static constexpr ClientOpcode Opcode = kInventoryCorrectionApplied;

    InventoryCorrectionApplied() : ClientMessage(Opcode) {}

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    uint32_t ServerId{};
    uint32_t OwnershipEpoch{};
    uint64_t OperationId{};
    uint64_t Revision{}; // Optional trailer for peers with kCapInventoryCorrectionRevision.
};
