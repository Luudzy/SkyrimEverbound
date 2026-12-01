#include <Structs/Inventory.h>
#include <ReadCount.h>
#include <TiltedCore/Serialization.hpp>

#include <algorithm>
#include <limits>

using TiltedPhoques::Serialization;

void Inventory::EffectItem::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteFloat(aWriter, Magnitude);
    Serialization::WriteVarInt(aWriter, Area);
    Serialization::WriteVarInt(aWriter, Duration);
    Serialization::WriteFloat(aWriter, RawCost);
    EffectId.Serialize(aWriter);
}

void Inventory::EffectItem::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    Magnitude = Serialization::ReadFloat(aReader);
    Area = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    Duration = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    RawCost = Serialization::ReadFloat(aReader);
    EffectId.Deserialize(aReader);
}

void Inventory::Entry::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    BaseId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, Count);

    Serialization::WriteFloat(aWriter, ExtraCharge);

    ExtraEnchantId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, ExtraEnchantCharge);
    Serialization::WriteVarInt(aWriter, EnchantData.Effects.size());
    for (const EffectItem& effect : EnchantData.Effects)
    {
        effect.Serialize(aWriter);
    }

    Serialization::WriteFloat(aWriter, ExtraHealth);

    ExtraPoisonId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, ExtraPoisonCount);

    Serialization::WriteVarInt(aWriter, ExtraSoulLevel);

    Serialization::WriteBool(aWriter, EnchantData.IsWeapon);
    Serialization::WriteBool(aWriter, ExtraEnchantRemoveUnequip);
    Serialization::WriteBool(aWriter, ExtraWorn);
    Serialization::WriteBool(aWriter, ExtraWornLeft);
    Serialization::WriteBool(aWriter, IsQuestItem);
}

void Inventory::Entry::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    BaseId.Deserialize(aReader);
    Count = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;

    ExtraCharge = Serialization::ReadFloat(aReader);

    ExtraEnchantId.Deserialize(aReader);
    ExtraEnchantCharge = Serialization::ReadVarInt(aReader) & 0xFFFF;
    uint64_t effectCount = ReadBoundedCount(aReader);
    for (uint64_t i = 0; i < effectCount; i++)
    {
        EffectItem effect;
        effect.Deserialize(aReader);
        EnchantData.Effects.push_back(effect);
    }

    ExtraHealth = Serialization::ReadFloat(aReader);

    ExtraPoisonId.Deserialize(aReader);
    ExtraPoisonCount = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;

    ExtraSoulLevel = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;

    EnchantData.IsWeapon = Serialization::ReadBool(aReader);
    ExtraEnchantRemoveUnequip = Serialization::ReadBool(aReader);
    ExtraWorn = Serialization::ReadBool(aReader);
    ExtraWornLeft = Serialization::ReadBool(aReader);
    IsQuestItem = Serialization::ReadBool(aReader);
}

bool Inventory::operator==(const Inventory& acRhs) const noexcept
{
    return Entries == acRhs.Entries;
}

bool Inventory::operator!=(const Inventory& acRhs) const noexcept
{
    return !this->operator==(acRhs);
}

bool Inventory::MatchesSnapshot(const Inventory& acSnapshot) const noexcept
{
    if (CurrentMagicEquipment != acSnapshot.CurrentMagicEquipment || Entries.size() != acSnapshot.Entries.size())
        return false;

    const auto sameEffect = [](const EffectItem& aLeft, const EffectItem& aRight)
    {
        return aLeft.Magnitude == aRight.Magnitude && aLeft.Area == aRight.Area && aLeft.Duration == aRight.Duration &&
               aLeft.RawCost == aRight.RawCost && aLeft.EffectId == aRight.EffectId;
    };
    const auto sameEntry = [&sameEffect](const Entry& aLeft, const Entry& aRight)
    {
        return aLeft == aRight && aLeft.EnchantData.IsWeapon == aRight.EnchantData.IsWeapon &&
               std::equal(aLeft.EnchantData.Effects.begin(), aLeft.EnchantData.Effects.end(),
                          aRight.EnchantData.Effects.begin(), aRight.EnchantData.Effects.end(), sameEffect);
    };
    return std::is_permutation(Entries.begin(), Entries.end(), acSnapshot.Entries.begin(), sameEntry);
}

bool Inventory::Entry::operator==(const Inventory::Entry& acRhs) const noexcept
{
    return BaseId == acRhs.BaseId && Count == acRhs.Count && IsExtraDataEquals(acRhs);
}

bool Inventory::Entry::operator!=(const Inventory::Entry& acRhs) const noexcept
{
    return !this->operator==(acRhs);
}

void Inventory::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, Entries.size());
    for (const Entry& entry : Entries)
    {
        entry.Serialize(aWriter);
    }

    CurrentMagicEquipment.Serialize(aWriter);
}

void Inventory::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    uint32_t count = ReadBoundedCount(aReader);
    for (uint32_t i = 0; i < count; i++)
    {
        Entry entry;
        entry.Deserialize(aReader);
        Entries.push_back(entry);
    }

    CurrentMagicEquipment.Deserialize(aReader);
}

std::optional<Inventory::Entry> Inventory::GetEntryById(GameId& aItemId) const noexcept
{
    auto entry = std::find_if(Entries.begin(), Entries.end(), [aItemId](auto entry) { return entry.BaseId == aItemId; });
    if (entry == Entries.end())
        return std::nullopt;

    return {*entry};
}

int32_t Inventory::GetEntryCountById(GameId& aItemId) const noexcept
{
    auto entry = GetEntryById(aItemId);
    if (!entry)
        return 0;

    return entry->Count;
}

// Fold a signed change into the held quantities of a snapshot.
void Inventory::AddOrRemoveEntry(const Entry& acEntry) noexcept
{
    if (acEntry.Count == 0)
        return;

    auto duplicate = std::find_if(Entries.begin(), Entries.end(), [&acEntry](const Entry& entry) { return entry.CanBeMerged(acEntry); });

    if (duplicate != Entries.end())
    {
        const int64_t combinedCount = static_cast<int64_t>(duplicate->Count) + acEntry.Count;
        if (combinedCount <= 0)
            Entries.erase(duplicate);
        else
            duplicate->Count = static_cast<int32_t>(std::min<int64_t>(combinedCount, std::numeric_limits<int32_t>::max()));
    }
    else if (acEntry.Count > 0)
    {
        Entries.push_back(acEntry);
    }
}

void Inventory::UpdateEquipment(const Inventory& acNewInventory) noexcept
{
    for (auto& entry : Entries)
        entry.ExtraWorn = entry.ExtraWornLeft = false;

    for (const auto& newEntry : acNewInventory.Entries)
    {
        if (!newEntry.IsWorn())
            continue;

        Entry unwornEntry = newEntry;
        unwornEntry.ExtraWorn = unwornEntry.ExtraWornLeft = false;
        const auto sameBase = [&newEntry](const Entry& aEntry) { return aEntry.BaseId == newEntry.BaseId && aEntry.Count > 0; };
        auto entry = std::find_if(Entries.begin(), Entries.end(), [&sameBase, &unwornEntry](const Entry& aEntry)
        {
            if (!sameBase(aEntry))
                return false;

            unwornEntry.ExtraWorn = aEntry.ExtraWorn;
            unwornEntry.ExtraWornLeft = aEntry.ExtraWornLeft;
            return aEntry.CanBeMerged(unwornEntry);
        });

        // Mutable extras can differ from the stored inventory. A unique base stack is still identifiable.
        if (entry == Entries.end())
        {
            entry = std::find_if(Entries.begin(), Entries.end(), sameBase);
            if (entry == Entries.end() || std::find_if(entry + 1, Entries.end(), sameBase) != Entries.end())
                continue;
        }

        entry->ExtraWorn |= newEntry.ExtraWorn;
        entry->ExtraWornLeft |= newEntry.ExtraWornLeft;
    }

    CurrentMagicEquipment = acNewInventory.CurrentMagicEquipment;
}

void Inventory::RemoveByFilter(std::function<bool(const Entry&)> aFilter) noexcept
{
    Entries.erase(std::remove_if(Entries.begin(), Entries.end(), aFilter), Entries.end());
}

bool Inventory::ContainsQuestItems() const noexcept
{
    for (const auto& entry : Entries)
    {
        if (entry.IsQuestItem)
            return true;
    }
    return false;
}