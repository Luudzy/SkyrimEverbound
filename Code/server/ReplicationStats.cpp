#include <Components.h>
#include <GameServer.h>
#include <console/ConsoleRegistry.h>

namespace
{
Console::Command<int64_t> s_replicationStats(
    "replicationstats", "Show replication entity counts for a numeric sample ID",
    [](Console::ArgStack& aStack)
    {
        const auto& world = GameServer::Get()->GetWorld();
        spdlog::info(
            "[ReplicationStats] sample={} players={} live={} slots={} actors={} objects={} inventories={}",
            aStack.Pop<int64_t>(), world.GetPlayerManager().Count(), world.alive(), world.size(),
            world.view<const CharacterComponent>().size(), world.view<const ObjectComponent>().size(),
            world.view<const InventoryComponent>().size());
        spdlog::default_logger()->flush();
    });
}
