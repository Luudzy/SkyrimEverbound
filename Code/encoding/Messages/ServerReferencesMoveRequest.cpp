#include <Messages/ServerReferencesMoveRequest.h>
#include <ReadCount.h>
#include <TiltedCore/Serialization.hpp>

void ServerReferencesMoveRequest::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, Tick);
    Serialization::WriteVarInt(aWriter, Updates.size());

    for (const auto& kvp : Updates)
    {
        Serialization::WriteVarInt(aWriter, kvp.first);
        kvp.second.Serialize(aWriter);
    }

    if (OwnershipEpochs.empty())
        return;

    Serialization::WriteVarInt(aWriter, OwnershipEpochs.size());
    for (const auto& [id, epoch] : OwnershipEpochs)
    {
        Serialization::WriteVarInt(aWriter, id);
        Serialization::WriteVarInt(aWriter, epoch);
    }
}

void ServerReferencesMoveRequest::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);

    Tick = Serialization::ReadVarInt(aReader);
    const auto count = ReadBoundedCount(aReader);

    for (auto i = 0u; i < count; ++i)
    {
        const uint32_t cServerId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
        Updates[cServerId].Deserialize(aReader);
    }

    OwnershipEpochs.clear();
    if (!HasRemainingBits(aReader, 8))
        return;

    const uint32_t cEpochCount = ReadBoundedCount(aReader);
    if (cEpochCount > Updates.size())
    {
        NoteReadViolation();
        return;
    }

    for (uint32_t i = 0; i < cEpochCount; ++i)
    {
        const uint64_t cId = Serialization::ReadVarInt(aReader);
        const uint64_t cEpoch = Serialization::ReadVarInt(aReader);
        if (cId > UINT32_MAX || cEpoch > UINT32_MAX ||
            !Updates.contains(static_cast<uint32_t>(cId)) ||
            !OwnershipEpochs.emplace(static_cast<uint32_t>(cId), static_cast<uint32_t>(cEpoch)).second)
        {
            NoteReadViolation();
            return;
        }
    }
}
