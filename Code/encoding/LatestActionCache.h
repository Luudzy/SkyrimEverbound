#pragma once

#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/Stl.hpp>
#include <Structs/ActionEvent.h>
#include <cstddef>
#include <cstdint>
#include <list>
#include <mutex>
#include <unordered_map>

namespace ActorRuntime
{
/**
 * @brief Thread-safe, bounded LRU cache of each actor's most recent local ActionEvent.
 *
 * Keeps ActionEvent's heap-owning buffers out of ActorExtension so ActorExtension stays trivially
 * destructible (zero leak when actors are freed while destructor hook 37175 remains disabled) and
 * prevents cross-thread races between HookPerformAction and CharacterService::RequestServerAssignment.
 */
class LatestActionCache
{
public:
    static constexpr size_t kDefaultMaxEntries = 1024;

    explicit LatestActionCache(const size_t aMaxEntries = kDefaultMaxEntries) noexcept
        : m_maxEntries(aMaxEntries > 0 ? aMaxEntries : 1)
    {
    }

    void Store(const uint32_t aFormId, const ActionEvent& acAction) noexcept
    {
        if (aFormId == 0)
            return;

        std::lock_guard<std::mutex> lock(m_mutex);
        const auto it = m_index.find(aFormId);
        if (it != m_index.end())
        {
            if (ShouldReplaceBuffers(it->second->Action, acAction))
            {
                const auto old = it->second;
                // Copy into fresh containers using the entry's existing allocation domain.
                // TiltedCore allocator equality does not distinguish backing pools.
                const TiltedPhoques::ScopedAllocator storage(old->Action.Variables.Integers.get_allocator().m_pAllocator);
                auto& replacement = m_lru.emplace_front();
                replacement.FormId = aFormId;
                replacement.Action = acAction;
                it->second = m_lru.begin();
                m_lru.erase(old);
                return;
            }

            it->second->Action = acAction;
            m_lru.splice(m_lru.begin(), m_lru, it->second);
            return;
        }

        if (m_lru.size() >= m_maxEntries)
        {
            const uint32_t cEvictedFormId = m_lru.back().FormId;
            m_index.erase(cEvictedFormId);
            m_lru.pop_back();
        }

        m_lru.push_front(Entry{aFormId, acAction});
        m_index.emplace(aFormId, m_lru.begin());
    }

    bool TryGet(const uint32_t aFormId, ActionEvent& aOutAction) const noexcept
    {
        if (aFormId == 0)
            return false;

        std::lock_guard<std::mutex> lock(m_mutex);
        const auto it = m_index.find(aFormId);
        if (it == m_index.end())
            return false;

        aOutAction = it->second->Action;
        return true;
    }

    void Erase(const uint32_t aFormId) noexcept
    {
        if (aFormId == 0)
            return;

        std::lock_guard<std::mutex> lock(m_mutex);
        const auto it = m_index.find(aFormId);
        if (it == m_index.end())
            return;

        m_lru.erase(it->second);
        m_index.erase(it);
    }

    void Clear() noexcept
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_lru.clear();
        m_index.clear();
    }

    [[nodiscard]] size_t Size() const noexcept
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_index.size();
    }

    [[nodiscard]] size_t Capacity() const noexcept { return m_maxEntries; }

private:
    template <class T>
    static size_t SpareCapacity(const T& acCurrent, const T& acNext) noexcept
    {
        return acCurrent.capacity() > acNext.size() ? acCurrent.capacity() - acNext.size() : 0;
    }

    static bool ShouldReplaceBuffers(const ActionEvent& acCurrent, const ActionEvent& acNext) noexcept
    {
        // Avoid extra allocation for common small updates. Rebuild when the new action
        // would leave at least 4 KiB unused and the waste is as large as the new payload.
        constexpr size_t cMinReclaimBytes = 4 * 1024;
        const auto& current = acCurrent.Variables;
        const auto& next = acNext.Variables;
        const size_t cSpareBytes = (SpareCapacity(current.Booleans, next.Booleans) + 7) / 8
            + SpareCapacity(current.Integers, next.Integers) * sizeof(uint32_t)
            + SpareCapacity(current.Floats, next.Floats) * sizeof(float)
            + SpareCapacity(acCurrent.EventName, acNext.EventName)
            + SpareCapacity(acCurrent.TargetEventName, acNext.TargetEventName);
        if (cSpareBytes < cMinReclaimBytes)
            return false;

        const size_t cNextBytes = (next.Booleans.size() + 7) / 8
            + next.Integers.size() * sizeof(uint32_t) + next.Floats.size() * sizeof(float)
            + acNext.EventName.size() + acNext.TargetEventName.size();
        return cSpareBytes >= cNextBytes;
    }

    struct Entry
    {
        uint32_t FormId = 0;
        ActionEvent Action{};
    };

    size_t m_maxEntries;
    mutable std::mutex m_mutex;
    std::list<Entry> m_lru;
    std::unordered_map<uint32_t, std::list<Entry>::iterator> m_index;
};
} // namespace ActorRuntime
