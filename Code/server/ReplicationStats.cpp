#include <Components.h>
#include <GameServer.h>
#include <console/ConsoleRegistry.h>

namespace
{
Console::Command<int64_t> s_replicationStats(
    "replicationstats", "Show entity counts and peer transport status for a numeric sample ID",
    [](Console::ArgStack& aStack)
    {
        auto& world = GameServer::Get()->GetWorld();
        const int64_t cSample = aStack.Pop<int64_t>();
        auto* pSockets = SteamNetworkingSockets();
        for (const Player* pPlayer : world.GetPlayerManager())
        {
            SteamNetConnectionRealTimeStatus_t status{};
            if (pSockets->GetConnectionRealTimeStatus(pPlayer->GetConnectionId(), &status, 0, nullptr) != k_EResultOK ||
                status.m_eState != k_ESteamNetworkingConnectionState_Connected)
                continue;

            spdlog::info(
                "[ReplicationPeer] sample={} player={} rtt_ms={} tx_bps={:.2f} rx_bps={:.2f} pending_reliable={}",
                cSample, pPlayer->GetId(), status.m_nPing, status.m_flOutBytesPerSec, status.m_flInBytesPerSec,
                status.m_cbPendingReliable);
        }

        spdlog::info(
            "[ReplicationStats] sample={} players={} live={} slots={} actors={} objects={} inventories={}",
            cSample, world.GetPlayerManager().Count(), world.alive(), world.size(),
            world.view<const CharacterComponent>().size(), world.view<const ObjectComponent>().size(),
            world.view<const InventoryComponent>().size());
        spdlog::default_logger()->flush();
    });
}
