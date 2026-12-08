#pragma once

#include "Message.h"
#include <Structs/Inventory.h>

namespace InventoryTransfer
{
inline constexpr uint32_t kMaxStackEffects = 64;

struct Endpoint
{
    // The full server entity ID includes its allocation version. Objects use epoch zero.
    uint32_t ServerId{};
    uint32_t OwnershipEpoch{};

    bool operator==(const Endpoint&) const noexcept = default;

    void Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept;
    void Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept;
};

struct SessionToken
{
    uint64_t SessionId{};
    uint64_t SecretHigh{};
    uint64_t SecretLow{};

    [[nodiscard]] bool IsValid() const noexcept { return SessionId != 0 && (SecretHigh != 0 || SecretLow != 0); }
    [[nodiscard]] bool ConstantTimeMatches(const SessionToken& acOther) const noexcept
    {
        const volatile uint64_t diff =
            (SessionId ^ acOther.SessionId) | (SecretHigh ^ acOther.SecretHigh) | (SecretLow ^ acOther.SecretLow);
        return diff == 0;
    }
    bool operator==(const SessionToken&) const noexcept = default;

    void Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept;
    void Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept;
};

struct Identity
{
    // Random transaction session identity from the successful authentication response.
    uint64_t SessionId{};
    uint64_t OperationId{};
    Endpoint Source{};
    Endpoint Destination{};

    bool operator==(const Identity&) const noexcept = default;

    void Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept;
    void Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept;
};

struct StackState
{
    // Capture of the canonical exact stack at this revision. A fresh inventory may be at revision zero.
    uint64_t Revision{};
    uint32_t Count{};

    bool operator==(const StackState&) const noexcept = default;

    void Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept;
    void Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept;
};

enum class Result : uint8_t
{
    Rejected,
    Applied,
    RecoveryRequired
};
}

struct RequestInventoryTransfer final : ClientMessage
{
    static constexpr ClientOpcode Opcode = kRequestInventoryTransfer;

    RequestInventoryTransfer() : ClientMessage(Opcode) {}

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    [[nodiscard]] bool SameIntent(const RequestInventoryTransfer& acOther) const noexcept;

    InventoryTransfer::Identity Transfer{};
    // The entry describes stack identity only. Quantity is encoded separately as a positive int32.
    Inventory::Entry Stack{};
    uint32_t Quantity{};
};

struct RequestInventoryTransferRecovery final : ClientMessage
{
    static constexpr ClientOpcode Opcode = kRequestInventoryTransferRecovery;

    RequestInventoryTransferRecovery() : ClientMessage(Opcode) {}

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    InventoryTransfer::SessionToken OriginalSession{};
    RequestInventoryTransfer OriginalRequest{};
};

struct InventoryTransferApplied final : ClientMessage
{
    static constexpr ClientOpcode Opcode = kInventoryTransferApplied;

    InventoryTransferApplied() : ClientMessage(Opcode) {}

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    // Unlike a causal correction, the terminal result of one transfer never changes revisions.
    InventoryTransfer::Identity Transfer{};
};

struct NotifyInventoryTransferResult final : ServerMessage
{
    static constexpr ServerOpcode Opcode = kNotifyInventoryTransferResult;

    NotifyInventoryTransferResult() : ServerMessage(Opcode) {}

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    InventoryTransfer::Identity Transfer{};
    InventoryTransfer::Result Result{InventoryTransfer::Result::Rejected};
    uint32_t AppliedQuantity{};
    // A missing endpoint state carries no authority to write that endpoint locally.
    std::optional<InventoryTransfer::StackState> Source{};
    std::optional<InventoryTransfer::StackState> Destination{};
};


struct NotifyInventoryTransferObservation final : ServerMessage
{
    static constexpr ServerOpcode Opcode = kNotifyInventoryTransferObservation;

    NotifyInventoryTransferObservation() : ServerMessage(Opcode) {}

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    struct EndpointState
    {
        InventoryTransfer::Endpoint Binding{};
        InventoryTransfer::StackState Stack{};
    };

    Inventory::Entry Stack{};
    std::optional<EndpointState> Source{};
    std::optional<EndpointState> Destination{};
};
