#include <Messages/RequestActionEvents.h>
#include <ReadCount.h>
#include <TiltedCore/Serialization.hpp>

void RequestActionEvents::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, Actions.size());

    for (const auto& [serverId, actions] : Actions)
    {
        Serialization::WriteVarInt(aWriter, serverId);
        Serialization::WriteVarInt(aWriter, actions.size());

        for (const auto& action : actions)
            action.GenerateDifferential(ActionEvent{}, aWriter);
    }

    if (!HasOwnershipEpochs)
        return;

    Serialization::WriteVarInt(aWriter, OwnershipEpochs.size());
    for (const auto& [serverId, epoch] : OwnershipEpochs)
    {
        Serialization::WriteVarInt(aWriter, serverId);
        Serialization::WriteVarInt(aWriter, epoch);
    }
}

void RequestActionEvents::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);

    // Each actor entry encodes at least a server id VarInt and an action count VarInt (one byte each), and each action
    // at least ActionEvent::kMinDifferentialBits, so forged counts cannot size allocations beyond what the packet can
    // actually encode (AUD-NET-03).
    constexpr uint64_t cMinActorEntryBits = 16;
    const auto count = ReadBoundedCount(aReader, cMinActorEntryBits);

    for (auto i = 0u; i < count; ++i)
    {
        const uint32_t cServerId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
        auto& actions = Actions[cServerId];

        actions.resize(ReadBoundedCount(aReader, ActionEvent::kMinDifferentialBits));

        for (auto& action : actions)
            action.ApplyDifferential(aReader);
    }

    HasOwnershipEpochs = HasRemainingBits(aReader, 8);
    OwnershipEpochs.clear();
    if (HasOwnershipEpochs)
    {
        const auto epochCount = ReadBoundedCount(aReader);
        for (auto i = 0u; i < epochCount; ++i)
        {
            const uint32_t cServerId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
            OwnershipEpochs[cServerId] = static_cast<uint32_t>(Serialization::ReadVarInt(aReader) & 0xFFFFFFFF);
        }
    }
}
