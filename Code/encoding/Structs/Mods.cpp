#include <Structs/Mods.h>
#include <ReadCount.h>
#include <TiltedCore/Serialization.hpp>
#include <algorithm>

using TiltedPhoques::Serialization;

bool Mods::operator==(const Mods& acRhs) const noexcept
{
    return ModList == acRhs.ModList;
}

bool Mods::operator!=(const Mods& acRhs) const noexcept
{
    return !this->operator==(acRhs);
}

void Mods::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    const uint16_t modCount = static_cast<uint16_t>(std::min(ModList.size(), kMaxEntries));
    aWriter.WriteBits(modCount, 13);

    for (size_t i = 0; i < modCount; ++i)
    {
        const auto& entry = ModList[i];
        aWriter.WriteBits(entry.Id, 16);
        Serialization::WriteBool(aWriter, entry.IsLite);
        Serialization::WriteString(aWriter, entry.Filename);
    }
}

void Mods::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    // Each entry writes 16 bits (Id) + 1 bit (IsLite) + at least 8 bits (VarInt string length).
    constexpr uint64_t kMinBitsPerEntry = 25u;

    uint64_t data = 0;
    if (!HasRemainingBits(aReader, 13) || !aReader.ReadBits(data, 13))
    {
        ModList.clear();
        NoteReadViolation();
        return;
    }

    const size_t modCount = static_cast<size_t>(data & 0xFFFF);
    const uint64_t cTotalBits = ReaderTotalBits(aReader);
    const uint64_t cPosBits = static_cast<uint64_t>(aReader.GetBitPosition());
    const uint64_t cRemainingBits = cTotalBits > cPosBits ? cTotalBits - cPosBits : 0u;
    if (modCount > kMaxEntries || static_cast<uint64_t>(modCount) * kMinBitsPerEntry > cRemainingBits)
    {
        ModList.clear();
        NoteReadViolation();
        return;
    }

    ModList.clear();
    ModList.reserve(modCount);
    for (size_t i = 0; i < modCount; ++i)
    {
        if (!HasRemainingBits(aReader, kMinBitsPerEntry) || !aReader.ReadBits(data, 16))
        {
            NoteReadViolation();
            return;
        }
        Entry entry{};
        entry.Id = static_cast<uint16_t>(data & 0xFFFF);
        entry.IsLite = Serialization::ReadBool(aReader);
        const bool cPreviousViolation = t_readViolation;
        entry.Filename = ReadBoundedString(aReader);
        if (!cPreviousViolation && t_readViolation)
            return;
        ModList.push_back(std::move(entry));
    }
}
