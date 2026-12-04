#include <StringCache.h>
#include <iostream>

bool StringCache::Contains(const TiltedPhoques::String& acValue) const noexcept
{
    return m_stringToId.contains(acValue);
}

std::optional<uint32_t> StringCache::operator[](const TiltedPhoques::String& acValue) const noexcept
{
    if (const auto itor = m_stringToId.find(acValue); itor != std::end(m_stringToId))
        return itor->second;

    return std::nullopt;
}

std::optional<const TiltedPhoques::String> StringCache::operator[](uint32_t aValue) const noexcept
{
    if (aValue < m_idToString.size())
        return m_idToString[aValue];

    return std::nullopt;
}

uint32_t StringCache::Add(const TiltedPhoques::String& acValue) noexcept
{
    if (auto id = this->operator[](acValue))
        return *id;

    const auto allocatedId = m_idToString.size();
    m_stringToId[acValue] = allocatedId & 0xFFFFFFFF;
    m_idToString.push_back(acValue);
    m_totalBytes += acValue.size();

    return static_cast<uint32_t>(allocatedId);
}

bool StringCache::AddWanted(const TiltedPhoques::String& acValue) noexcept
{
    if (acValue.empty() || acValue.size() > kMaxStringLength)
        return false;

    if (m_stringToId.contains(acValue))
        return true;

    // The pending set is bounded like the cache itself; strings beyond it simply stay inline.
    if (m_idToString.size() + m_wantedStrings.size() >= kMaxEntries)
        return false;

    m_wantedStrings.insert(acValue);
    return true;
}

size_t StringCache::Size() const noexcept
{
    return m_idToString.size();
}

StringCacheUpdate StringCache::Serialize(uint32_t& aStartId, size_t aMaxBytes) const noexcept
{
    StringCacheUpdate update;
    update.StartId = aStartId;

    size_t payloadBytes = 0;
    size_t id = aStartId;
    for (; id < m_idToString.size() && update.Values.size() < kMaxEntries; ++id)
    {
        const auto& value = m_idToString[id];
        if (!update.Values.empty() && payloadBytes + value.size() > aMaxBytes)
            break;

        payloadBytes += value.size();
        update.Values.push_back(value);
    }

    if (id > aStartId)
        aStartId = static_cast<uint32_t>(id);

    return update;
}

bool StringCache::Deserialize(const StringCacheUpdate& aMessage) noexcept
{
    // Updates must be contiguous; appending at any other offset would shift every later id.
    if (aMessage.StartId != m_idToString.size())
        return false;

    // Validate before mutating so a malformed update cannot leave the cache partially applied.
    TiltedPhoques::Set<TiltedPhoques::String> incoming;
    for (const auto& value : aMessage.Values)
    {
        if (m_stringToId.contains(value) || !incoming.insert(value).second)
            return false;
    }

    for (const auto& value : aMessage.Values)
        Add(value);

    return true;
}

void StringCache::Clear() noexcept
{
    m_idToString.clear();
    m_wantedStrings.clear();
    m_stringToId.clear();
    m_totalBytes = 0;
}

bool StringCache::ProcessDirty() noexcept
{
    if (m_wantedStrings.empty())
        return false;

    const auto cPreviousSize = m_idToString.size();
    for (auto& s : m_wantedStrings)
    {
        if (m_idToString.size() >= kMaxEntries || m_totalBytes + s.size() > kMaxTotalBytes)
            break;

        Add(s);
    }

    ClearDirty();

    return m_idToString.size() != cPreviousSize;
}

void StringCache::ClearDirty() noexcept
{
    m_wantedStrings.clear();
}

StringCache& StringCache::Get() noexcept
{
    TiltedPhoques::ScopedAllocator _{TiltedPhoques::Allocator::GetDefault()};
    {
        static StringCache s_instance;
        return s_instance;
    }
}

StringCache::StringCache()
{
}
