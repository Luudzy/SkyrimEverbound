#include <Components.h>
#include <Messages/RequestActorValueChanges.h>
#include <Messages/RequestActorMaxValueChanges.h>
#include <Messages/RequestHealthChangeBroadcast.h>
#include <Messages/RequestDeathStateChange.h>
#include <Services/ActorValueService.h>
#include <World.h>
#include <GameServer.h>
#include <Messages/NotifyActorValueChanges.h>
#include <Messages/NotifyActorMaxValueChanges.h>
#include <Messages/NotifyHealthChangeBroadcast.h>
#include <Messages/NotifyDeathStateChange.h>

#include <cmath>

ActorValueService::ActorValueService(World& aWorld, entt::dispatcher& aDispatcher) noexcept
    : m_world(aWorld)
{
    m_updateHealthConnection = aDispatcher.sink<PacketEvent<RequestActorValueChanges>>().connect<&ActorValueService::OnActorValueChanges>(this);
    m_updateMaxValueConnection = aDispatcher.sink<PacketEvent<RequestActorMaxValueChanges>>().connect<&ActorValueService::OnActorMaxValueChanges>(this);
    m_updateDeltaHealthConnection = aDispatcher.sink<PacketEvent<RequestHealthChangeBroadcast>>().connect<&ActorValueService::OnHealthChangeBroadcast>(this);
    m_deathStateConnection = aDispatcher.sink<PacketEvent<RequestDeathStateChange>>().connect<&ActorValueService::OnDeathStateChange>(this);
}

void ActorValueService::OnActorValueChanges(const PacketEvent<RequestActorValueChanges>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;

    auto actorValuesView = m_world.view<ActorValuesComponent, OwnerComponent>();

    auto it = actorValuesView.find(static_cast<entt::entity>(message.Id));

    if (it == actorValuesView.end() || !actorValuesView.get<OwnerComponent>(*it).IsCurrentOwner(acMessage.pPlayer, message.OwnershipEpoch) ||
        !m_world.IsInActorNarrativeScope(*it, *acMessage.pPlayer))
        return;

    auto& actorValuesComponent = actorValuesView.get<ActorValuesComponent>(*it);
    for (auto& [id, value] : message.Values)
    {
        actorValuesComponent.CurrentActorValues.ActorValuesList[id] = value;
    }

    NotifyActorValueChanges notify;
    notify.OwnershipEpoch = message.OwnershipEpoch;
    notify.Id = acMessage.Packet.Id;
    notify.Values = acMessage.Packet.Values;

    const entt::entity cEntity = static_cast<entt::entity>(message.Id);
    if (!GameServer::Get()->SendToPlayersInRange(notify, cEntity, acMessage.pPlayer))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void ActorValueService::OnActorMaxValueChanges(const PacketEvent<RequestActorMaxValueChanges>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;

    auto actorValuesView = m_world.view<ActorValuesComponent, OwnerComponent>();

    auto it = actorValuesView.find(static_cast<entt::entity>(message.Id));

    if (it == actorValuesView.end() || !actorValuesView.get<OwnerComponent>(*it).IsCurrentOwner(acMessage.pPlayer, message.OwnershipEpoch) ||
        !m_world.IsInActorNarrativeScope(*it, *acMessage.pPlayer))
        return;

    auto& actorValuesComponent = actorValuesView.get<ActorValuesComponent>(*it);
    for (auto& [id, value] : message.Values)
    {
        actorValuesComponent.CurrentActorValues.ActorMaxValuesList[id] = value;
    }

    NotifyActorMaxValueChanges notify;
    notify.OwnershipEpoch = message.OwnershipEpoch;
    notify.Id = message.Id;
    notify.Values = message.Values;

    const entt::entity cEntity = static_cast<entt::entity>(message.Id);
    if (!GameServer::Get()->SendToPlayersInRange(notify, cEntity, acMessage.pPlayer))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void ActorValueService::OnHealthChangeBroadcast(const PacketEvent<RequestHealthChangeBroadcast>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;

    if (!std::isfinite(message.DeltaHealth))
        return;

    // A bounded delta: server health is only a mirror, but an absurd value would be relayed to every client in range.
    constexpr float kMaxHealthDelta = 100000.0f;
    if (std::fabs(message.DeltaHealth) > kMaxHealthDelta)
    {
        spdlog::debug("Ignored health change of {} for server id {:x}: the delta is out of bounds", message.DeltaHealth, message.Id);
        return;
    }

    // TODO(cosideci): should server side health not be updated?
    // The attacker is usually not the owner of the target, so ownership cannot be required, but the sender must at least
    // be able to see the target: without this any connected player could change the health of any actor on the server.
    auto actorValuesView = m_world.view<ActorValuesComponent, OwnerComponent, CellIdComponent, CharacterComponent>();
    const entt::entity cEntity = static_cast<entt::entity>(message.Id);
    auto it = actorValuesView.find(cEntity);
    if (it == actorValuesView.end())
        return;

    if (!acMessage.pPlayer->GetCellComponent().IsInRange(actorValuesView.get<CellIdComponent>(*it), actorValuesView.get<CharacterComponent>(*it).IsDragon()) ||
        !m_world.IsInActorNarrativeScope(*it, *acMessage.pPlayer))
    {
        spdlog::debug("Ignored health change of {} for server id {:x}: the sender is out of range of the target", message.DeltaHealth, message.Id);
        return;
    }
    spdlog::debug("Applying health change of {} to server id {:x} for player {:X}", message.DeltaHealth, message.Id, acMessage.pPlayer->GetId());

    auto& actorValuesComponent = actorValuesView.get<ActorValuesComponent>(*it);
    auto currentHealth = actorValuesComponent.CurrentActorValues.ActorValuesList[24];
    actorValuesComponent.CurrentActorValues.ActorValuesList[24] = currentHealth - message.DeltaHealth;

    NotifyHealthChangeBroadcast notify;
    notify.Id = message.Id;
    notify.DeltaHealth = message.DeltaHealth;
    if (!GameServer::Get()->SendToPlayersInRange(notify, cEntity, acMessage.pPlayer))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void ActorValueService::OnDeathStateChange(const PacketEvent<RequestDeathStateChange>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;

    auto characterView = m_world.view<CharacterComponent, OwnerComponent>();

    const auto it = characterView.find(static_cast<entt::entity>(message.Id));

    const bool cFound = it != characterView.end();
    if (!cFound || !characterView.get<OwnerComponent>(*it).IsCurrentOwner(acMessage.pPlayer, message.OwnershipEpoch) ||
        !m_world.IsInActorNarrativeScope(*it, *acMessage.pPlayer))
    {
        // Previously dropped without a trace, which made a death that never reached the other clients impossible to
        // explain from the server log (found while investigating a boss death that did not arrive).
        spdlog::debug("Ignored death state {} for server id {:x} at epoch {}: {}", message.IsDead, message.Id, message.OwnershipEpoch,
                      cFound ? "sender is not the current owner for this epoch" : "unknown character entity");
        return;
    }

    auto& characterComponent = characterView.get<CharacterComponent>(*it);
    characterComponent.SetDead(message.IsDead);
    spdlog::debug("Updating death state {:x}:{}", message.Id, message.IsDead);

    NotifyDeathStateChange notify;
    notify.OwnershipEpoch = message.OwnershipEpoch;
    notify.Id = message.Id;
    notify.IsDead = message.IsDead;

    const entt::entity cEntity = static_cast<entt::entity>(message.Id);
    if (!GameServer::Get()->SendToPlayersInRange(notify, cEntity, acMessage.pPlayer))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}
