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

void Inventory::Entry::Deserialize(TiltedPhoques::Buffer::Reader& aReader, uint32_t aMaxEffects) noexcept
{
    BaseId.Deserialize(aReader);
    Count = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;

    ExtraCharge = Serialization::ReadFloat(aReader);

    ExtraEnchantId.Deserialize(aReader);
    ExtraEnchantCharge = Serialization::ReadVarInt(aReader) & 0xFFFF;
    const uint32_t cEffectCount = ReadBoundedCount(aReader);
    if (cEffectCount > aMaxEffects)
    {
        NoteReadViolation();
        return;
    }
    for (uint64_t i = 0; i < cEffectCount; i++)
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
    if (CurrentMagicEquipment != acSnapshot.CurrentMagicEquipment)
        return false;

    struct CoalescedStack
    {
        Entry Template{};
        int64_t Count{};

        bool operator==(const CoalescedStack& acRhs) const noexcept
        {
            return Count == acRhs.Count && Template.CanBeMerged(acRhs.Template);
        }
    };

    const auto coalesce = [](const Vector<Entry>& acEntries)
    {
        Vector<CoalescedStack> stacks;
        stacks.reserve(acEntries.size());
        for (const auto& entry : acEntries)
        {
            if (entry.Count <= 0)
                continue;

            auto it = std::find_if(stacks.begin(), stacks.end(), [&entry](const CoalescedStack& aStack) { return aStack.Template.CanBeMerged(entry); });
            if (it == stacks.end())
            {
                CoalescedStack stack{};
                stack.Template = entry;
                stack.Template.Count = 0;
                stack.Count = entry.Count;
                stacks.push_back(std::move(stack));
            }
            else
            {
                it->Count += entry.Count;
            }
        }
        return stacks;
    };

    const auto lhsStacks = coalesce(Entries);
    const auto rhsStacks = coalesce(acSnapshot.Entries);
    if (lhsStacks.size() != rhsStacks.size())
        return false;

    return std::is_permutation(lhsStacks.begin(), lhsStacks.end(), rhsStacks.begin());
}

namespace
{
Vector<GameId> QuestProtectedBases(const Inventory& acBefore) noexcept
{
    Vector<GameId> protectedBases;
    for (const auto& entry : acBefore.Entries)
    {
        if (entry.IsQuestItem && entry.Count > 0 &&
            std::find(protectedBases.begin(), protectedBases.end(), entry.BaseId) == protectedBases.end())
            protectedBases.push_back(entry.BaseId);
    }
    return protectedBases;
}

bool IsProtected(const Vector<GameId>& acProtectedBases, const GameId& acBaseId) noexcept
{
    return std::find(acProtectedBases.begin(), acProtectedBases.end(), acBaseId) != acProtectedBases.end();
}
} // namespace

bool Inventory::CanReproduceSnapshot(const Inventory& acSnapshot, const Inventory& acBefore) noexcept
{
    const auto cProtected = QuestProtectedBases(acBefore);
    return std::none_of(acSnapshot.Entries.begin(), acSnapshot.Entries.end(), [&cProtected](const Entry& acEntry)
    {
        return acEntry.Count > 0 && !acEntry.IsQuestItem && IsProtected(cProtected, acEntry.BaseId);
    });
}

bool Inventory::MatchesReplaceableSnapshot(const Inventory& acSnapshot, const Inventory& acBefore) const noexcept
{
    const auto cProtected = QuestProtectedBases(acBefore);

    const auto replaceable = [&cProtected](const Inventory& acInventory)
    {
        Inventory result;
        result.CurrentMagicEquipment = acInventory.CurrentMagicEquipment;
        for (const auto& entry : acInventory.Entries)
        {
            // Quest stacks of protected bases are retained natively whatever the snapshot says.
            if (entry.IsQuestItem && IsProtected(cProtected, entry.BaseId))
                continue;
            Entry copy = entry;
            copy.IsQuestItem = false; // the replacement cannot recreate quest-alias flags
            result.Entries.push_back(std::move(copy));
        }
        return result;
    };

    return replaceable(*this).MatchesSnapshot(replaceable(acSnapshot));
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
    int64_t total = 0;
    for (const auto& entry : Entries)
    {
        if (entry.BaseId == aItemId && entry.Count > 0)
            total = std::min<int64_t>(total + entry.Count, std::numeric_limits<int32_t>::max());
    }

    return static_cast<int32_t>(total);
}

// Fold a signed change into the held quantities of a snapshot.
int32_t Inventory::AddOrRemoveEntry(const Entry& acEntry) noexcept
{
    const int32_t cRequested = acEntry.Count;
    if (cRequested == 0)
        return 0;

    if (cRequested < 0)
    {
        int64_t remaining = -static_cast<int64_t>(cRequested);
        for (auto it = Entries.begin(); it != Entries.end() && remaining != 0;)
        {
            if (it->Count <= 0 || !it->CanBeMerged(acEntry))
            {
                ++it;
                continue;
            }

            const int32_t cRemoved = static_cast<int32_t>(std::min<int64_t>(it->Count, remaining));
            remaining -= cRemoved;
            it->Count -= cRemoved;
            if (it->Count == 0)
                it = Entries.erase(it);
            else
                ++it;
        }
        return static_cast<int32_t>(cRequested + remaining);
    }

    int64_t totalExisting = 0;
    auto firstMergeable = Entries.end();
    for (auto it = Entries.begin(); it != Entries.end(); ++it)
    {
        if (!it->CanBeMerged(acEntry))
            continue;
        if (firstMergeable == Entries.end())
            firstMergeable = it;
        if (it->Count > 0)
            totalExisting = std::min<int64_t>(totalExisting + it->Count, std::numeric_limits<int32_t>::max());
    }

    const int32_t cApplied = static_cast<int32_t>(
        std::min<int64_t>(cRequested, std::numeric_limits<int32_t>::max() - totalExisting));
    if (cApplied <= 0)
        return 0;

    if (firstMergeable == Entries.end())
    {
        Entry added = acEntry;
        added.Count = cApplied;
        Entries.push_back(std::move(added));
        return cApplied;
    }

    const int32_t cPrevious = std::max(firstMergeable->Count, 0);
    firstMergeable->Count = cPrevious + cApplied;
    return cApplied;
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