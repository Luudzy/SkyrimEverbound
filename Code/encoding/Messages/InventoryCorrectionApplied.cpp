#include <Messages/InventoryCorrectionApplied.h>
#include <ReadCount.h>

void InventoryCorrectionApplied::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    Serialization::WriteVarInt(aWriter, OperationId);
    if (Revision != 0)
        Serialization::WriteVarInt(aWriter, Revision);
}

void InventoryCorrectionApplied::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);
    const uint64_t cServerId = Serialization::ReadVarInt(aReader);
    const uint64_t cEpoch = Serialization::ReadVarInt(aReader);
    OperationId = Serialization::ReadVarInt(aReader);
    if ((cServerId >> 32) || (cEpoch >> 32) || OperationId == 0)
        NoteReadViolation();
    Revision = 0;
    if (HasRemainingBits(aReader, 8))
    {
        Revision = Serialization::ReadVarInt(aReader);
        if (Revision == 0)
            NoteReadViolation();
    }
    ServerId = static_cast<uint32_t>(cServerId);
    OwnershipEpoch = static_cast<uint32_t>(cEpoch);
}
