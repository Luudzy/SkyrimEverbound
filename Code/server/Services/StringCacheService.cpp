#include "StringCache.h"

#include <GameServer.h>
#include <Services/StringCacheService.h>
#include <Events/UpdateEvent.h>
#include <Game/Player.h>

StringCacheService::StringCacheService(World& aWorld, entt::dispatcher& aDispatcher)
    : m_world(aWorld)
    , m_updateConnection(aDispatcher.sink<UpdateEvent>().connect<&StringCacheService::HandleUpdate>(this))
{
}

void StringCacheService::HandleUpdate(const UpdateEvent&) const noexcept
{
    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenSnapshots = 2000ms;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSendTimePoint < cDelayBetweenSnapshots)
        return;

    lastSendTimePoint = now;

    auto& stringCache = StringCache::Get();

    // Admit new strings, then let every player catch up. Not returning early when nothing was admitted lets a player
    // whose previous chunk could not be sent resume from its unchanged cursor.
    stringCache.ProcessDirty();

    // Players are kicked after the loop: Kick disconnects synchronously and removes the player from the manager.
    TiltedPhoques::Vector<ConnectionId_t> failedConnections;
    for (const auto pPlayer : m_world.GetPlayerManager())
    {
        // Contiguous bounded chunks; the cursor only advances past chunks that were handed to the transport.
        const auto cStringCacheId =
            stringCache.SendFrom(pPlayer->GetStringCacheId(), [pPlayer](const StringCacheUpdate& acChunk) { return pPlayer->Send(acChunk); });
        pPlayer->SetStringCacheId(cStringCacheId);

        // Relayed messages carry cached ids for every recipient, so a player missing part of the cache would decode
        // later strings wrongly. Fail closed; a resync would need a negotiated capability (ADR-0012).
        if (cStringCacheId < stringCache.Size())
            failedConnections.push_back(pPlayer->GetConnectionId());
    }

    for (const auto cConnectionId : failedConnections)
    {
        spdlog::error("Could not send string cache updates to connection {:x}, disconnecting it", cConnectionId);
        GameServer::Get()->Kick(cConnectionId);
    }
}
