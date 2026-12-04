
#include <TiltedOnlinePCH.h>

#include <Events/ConnectedEvent.h>
#include <Events/DisconnectedEvent.h>

#include <Services/StringCacheService.h>
#include "StringCache.h"

StringCacheService::StringCacheService(entt::dispatcher& aDispatcher) noexcept
{
    m_connectedConnection = aDispatcher.sink<ConnectedEvent>().connect<&StringCacheService::HandleConnected>(this);
    m_disconnectedConnection = aDispatcher.sink<DisconnectedEvent>().connect<&StringCacheService::HandleDisconnected>(this);
    m_stringCacheUpdateConnection = aDispatcher.sink<StringCacheUpdate>().connect<&StringCacheService::HandleStringCacheUpdate>(this);
}

void StringCacheService::HandleConnected(const ConnectedEvent& acEvent) noexcept
{
    // Can never be too careful
    StringCache::Get().Clear();
}

void StringCacheService::HandleDisconnected(const DisconnectedEvent& acEvent) noexcept
{
    StringCache::Get().Clear();
}

void StringCacheService::HandleStringCacheUpdate(const StringCacheUpdate& acMessage) noexcept
{
    auto& stringCache = StringCache::Get();
    if (!stringCache.Deserialize(acMessage))
    {
        // Appending at the wrong offset would make every later cached id decode to the wrong string, so a
        // non-contiguous or malformed update is dropped and reported instead.
        spdlog::error("Rejected string cache update: start id {} with {} values does not continue the local cache of {} entries; "
                      "disconnecting because later cached strings could not be decoded",
                      acMessage.StartId, acMessage.Values.size(), stringCache.Size());
        // Every later update would also be rejected and cached ids would decode wrongly for the rest of the session.
        World::Get().GetRunner().Queue([]() { World::Get().GetTransport().Close(); });
    }
}
