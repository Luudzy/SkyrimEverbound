#include <Services/ObjectService.h>

#include <GameServer.h>
#include <World.h>
#include <Components.h>

#include <Events/PlayerLeaveCellEvent.h>

#include <Messages/ActivateRequest.h>
#include <Messages/NotifyActivate.h>
#include <Messages/LockChangeRequest.h>
#include <Messages/NotifyLockChange.h>
#include <Messages/AssignObjectsRequest.h>
#include <Messages/AssignObjectsResponse.h>
#include <Messages/ScriptAnimationRequest.h>
#include <Messages/NotifyScriptAnimation.h>
#include <Messages/EnvironmentalHitRequest.h>
#include <Messages/NotifyEnvironmentalHit.h>

#include <Protocol.h>

#include <algorithm>
#include <chrono>

namespace
{
constexpr size_t kMaxObjectsPerAssignRequest = 1024;
// Bounds the per-sender limiter table; every connected player owns at most one entry.
constexpr size_t kMaxEnvironmentalHitSenders = 256;

uint64_t SteadyNowMs() noexcept
{
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

bool IsPlayerInObjectScope(const Player& acPlayer, const GameId& acRequestCellId, const CellIdComponent* apObjectCell) noexcept
{
    const auto& playerCell = acPlayer.GetCellComponent();
    if (!playerCell)
        return true; // Headless/pre-cell-entry compatibility: no cell announced yet.

    if (apObjectCell && *apObjectCell && apObjectCell->IsInRange(playerCell, false))
        return true;

    return acRequestCellId != GameId{} && playerCell.Cell == acRequestCellId;
}

bool IsRecipientInObjectScope(const Player& acRecipient, const GameId& acRequestCellId, const CellIdComponent* apObjectCell) noexcept
{
    const auto& recipientCell = acRecipient.GetCellComponent();
    if (apObjectCell && *apObjectCell && recipientCell)
        return apObjectCell->IsInRange(recipientCell, false);

    return acRequestCellId != GameId{} && recipientCell.Cell == acRequestCellId;
}
} // namespace

ObjectService::ObjectService(World& aWorld, entt::dispatcher& aDispatcher)
    : m_world(aWorld)
{
    m_leaveCellConnection = aDispatcher.sink<PlayerLeaveCellEvent>().connect<&ObjectService::OnPlayerLeaveCellEvent>(this);
    m_assignObjectConnection = aDispatcher.sink<PacketEvent<AssignObjectsRequest>>().connect<&ObjectService::OnAssignObjectsRequest>(this);
    m_activateConnection = aDispatcher.sink<PacketEvent<ActivateRequest>>().connect<&ObjectService::OnActivate>(this);
    m_lockChangeConnection = aDispatcher.sink<PacketEvent<LockChangeRequest>>().connect<&ObjectService::OnLockChange>(this);
    m_environmentalHitConnection = aDispatcher.sink<PacketEvent<EnvironmentalHitRequest>>().connect<&ObjectService::OnEnvironmentalHit>(this);
    m_scriptAnimationConnection = aDispatcher.sink<PacketEvent<ScriptAnimationRequest>>().connect<&ObjectService::OnScriptAnimationRequest>(this);
}

void ObjectService::OnPlayerLeaveCellEvent(const PlayerLeaveCellEvent& acEvent) noexcept
{
    if (!acEvent.OldCell)
        return;

    auto objectView = m_world.view<ObjectComponent, CellIdComponent>();
    Vector<entt::entity> toDestroy;

    for (auto entity : objectView)
    {
        const auto& cellIdComponent = objectView.get<CellIdComponent>(entity);
        if (cellIdComponent.Cell != acEvent.OldCell)
            continue;

        bool stillInUse = false;
        for (Player* pPlayer : m_world.GetPlayerManager())
        {
            const auto& playerCell = pPlayer->GetCellComponent();
            if (playerCell.Cell == acEvent.OldCell ||
                (cellIdComponent.WorldSpaceId && playerCell && cellIdComponent.IsInRange(playerCell, false)))
            {
                stillInUse = true;
                break;
            }
        }

        if (!stillInUse)
            toDestroy.push_back(entity);
    }

    for (auto entity : toDestroy)
    {
        m_world.destroy(entity);
    }
}

// NOTE: this whole system relies on interactive objects in a cell being static (containers, doors, activators).
void ObjectService::OnAssignObjectsRequest(const PacketEvent<AssignObjectsRequest>& acMessage) noexcept
{
    if (!acMessage.pPlayer)
        return;

    auto view = m_world.view<FormIdComponent, ObjectComponent>();
    const auto& senderCell = acMessage.pPlayer->GetCellComponent();

    AssignObjectsResponse response;
    const size_t cLimit = std::min(acMessage.Packet.Objects.size(), kMaxObjectsPerAssignRequest);
    if (acMessage.Packet.Objects.size() > kMaxObjectsPerAssignRequest)
    {
        spdlog::warn(
            "Clamped oversized AssignObjectsRequest from player {:X} ({} -> {})",
            acMessage.pPlayer->GetId(), acMessage.Packet.Objects.size(), kMaxObjectsPerAssignRequest);
    }

    for (size_t i = 0; i < cLimit; ++i)
    {
        const ObjectData& object = acMessage.Packet.Objects[i];
        if (object.Id == GameId{})
            continue;

        const CellIdComponent cObjectCell{object.CellId, object.WorldSpaceId, object.CurrentCoords};
        if (senderCell && cObjectCell && !cObjectCell.IsInRange(senderCell, false))
        {
            spdlog::debug(
                "Rejected out-of-range AssignObjectsRequest for object {:x}:{:x} from player {:X}",
                object.Id.ModId, object.Id.BaseId, acMessage.pPlayer->GetId());
            continue;
        }

        const auto iter = std::find_if(
            std::begin(view), std::end(view),
            [view, id = object.Id](auto entity)
            {
                const auto& formIdComponent = view.get<FormIdComponent>(entity);
                return formIdComponent.Id == id;
            });

        if (iter != std::end(view))
        {
            ObjectData objectData;
            objectData.ServerId = World::ToInteger(*iter);

            auto& formIdComponent = view.get<FormIdComponent>(*iter);
            objectData.Id = formIdComponent.Id;

            auto& objectComponent = view.get<ObjectComponent>(*iter);
            objectData.CurrentLockData = objectComponent.CurrentLockData;
            objectData.IsContainer = objectComponent.IsContainer;

            if (objectComponent.IsContainer)
            {
                if (const auto* pInventoryComponent = m_world.try_get<InventoryComponent>(*iter))
                    objectData.CurrentInventory = pInventoryComponent->GetContent();
            }

            objectData.IsSenderFirst = false;

            response.Objects.push_back(objectData);
        }
        else
        {
            const auto cEntity = m_world.create();

            m_world.emplace<FormIdComponent>(cEntity, object.Id);

            auto& objectComponent = m_world.emplace<ObjectComponent>(cEntity, acMessage.pPlayer->GetId(), object.IsContainer);
            objectComponent.CurrentLockData = object.CurrentLockData;

            m_world.emplace<CellIdComponent>(cEntity, object.CellId, object.WorldSpaceId, object.CurrentCoords);
            if (object.IsContainer)
            {
                auto& inventoryComp = m_world.emplace<InventoryComponent>(cEntity);
                inventoryComp.Replace(object.CurrentInventory);
            }

            ObjectData objectData;
            objectData.Id = object.Id;
            objectData.ServerId = World::ToInteger(cEntity);
            objectData.IsSenderFirst = true;
            objectData.IsContainer = object.IsContainer;

            response.Objects.push_back(objectData);
        }
    }

    if (!response.Objects.empty())
        acMessage.pPlayer->Send(response);
}

void ObjectService::OnActivate(const PacketEvent<ActivateRequest>& acMessage) const noexcept
{
    if (!acMessage.pPlayer || acMessage.Packet.Id == GameId{} || acMessage.Packet.CellId == GameId{})
        return;

    // Validate activator ownership: must be the sender's player character or an actor currently owned by the sender.
    const auto cActivatorEntity = static_cast<entt::entity>(acMessage.Packet.ActivatorId);
    if (!m_world.valid(cActivatorEntity) || !m_world.all_of<CharacterComponent>(cActivatorEntity))
    {
        spdlog::debug(
            "Rejected ActivateRequest from player {:X} with invalid activator {:X}",
            acMessage.pPlayer->GetId(), acMessage.Packet.ActivatorId);
        return;
    }

    const auto* pOwner = m_world.try_get<OwnerComponent>(cActivatorEntity);
    const bool cOwnsActivator = (acMessage.pPlayer->GetCharacter() == cActivatorEntity) ||
        (pOwner && pOwner->GetOwner() == acMessage.pPlayer);
    if (!cOwnsActivator)
    {
        spdlog::debug(
            "Rejected ActivateRequest from player {:X} for unowned activator {:X}",
            acMessage.pPlayer->GetId(), acMessage.Packet.ActivatorId);
        return;
    }

    const CellIdComponent* pObjectCell = nullptr;
    auto objectView = m_world.view<FormIdComponent, ObjectComponent>();
    const auto iter = std::find_if(
        std::begin(objectView), std::end(objectView),
        [objectView, id = acMessage.Packet.Id](auto entity)
        {
            return objectView.get<FormIdComponent>(entity).Id == id;
        });

    if (iter != std::end(objectView))
    {
        const auto& objectComponent = objectView.get<ObjectComponent>(*iter);
        if (objectComponent.CurrentLockData.IsLocked)
        {
            spdlog::debug(
                "Rejected ActivateRequest from player {:X} on locked object {:x}:{:x}",
                acMessage.pPlayer->GetId(), acMessage.Packet.Id.ModId, acMessage.Packet.Id.BaseId);
            return;
        }
        pObjectCell = m_world.try_get<CellIdComponent>(*iter);
    }

    if (!IsPlayerInObjectScope(*acMessage.pPlayer, acMessage.Packet.CellId, pObjectCell))
    {
        spdlog::debug(
            "Rejected out-of-cell ActivateRequest from player {:X} for object {:x}:{:x}",
            acMessage.pPlayer->GetId(), acMessage.Packet.Id.ModId, acMessage.Packet.Id.BaseId);
        return;
    }

    NotifyActivate notifyActivate;
    notifyActivate.Id = acMessage.Packet.Id;
    notifyActivate.ActivatorId = acMessage.Packet.ActivatorId;
    notifyActivate.PreActivationOpenState = acMessage.Packet.PreActivationOpenState;

    for (auto pPlayer : m_world.GetPlayerManager())
    {
        if (pPlayer != acMessage.pPlayer && IsRecipientInObjectScope(*pPlayer, acMessage.Packet.CellId, pObjectCell))
        {
            pPlayer->Send(notifyActivate);
        }
    }
}

void ObjectService::OnEnvironmentalHit(const PacketEvent<EnvironmentalHitRequest>& acMessage) noexcept
{
    // RQ/STAB-030. The sender reports a hit that one of its own actors landed on a world object; the server never
    // simulates it. It authorizes the report, bounds its rate and relays it to the clients that share the cell.
    Player* pSender = acMessage.pPlayer;
    if (!pSender || (pSender->GetCapabilities() & kCapEnvironmentalHit) == 0)
        return;

    const EnvironmentalHitRequest& cPacket = acMessage.Packet;
    if (cPacket.Target == GameId{} || cPacket.CellId == GameId{})
        return;

    // The attacker must be the sender's player character or an actor the sender currently owns.
    const auto cAttackerEntity = static_cast<entt::entity>(cPacket.AttackerId);
    if (!m_world.valid(cAttackerEntity) || !m_world.all_of<CharacterComponent>(cAttackerEntity))
    {
        spdlog::debug("Rejected EnvironmentalHitRequest from player {:X} with invalid attacker {:X}", pSender->GetId(), cPacket.AttackerId);
        return;
    }
    const auto* pOwner = m_world.try_get<OwnerComponent>(cAttackerEntity);
    const bool cOwnsAttacker = (pSender->GetCharacter() == cAttackerEntity) || (pOwner && pOwner->GetOwner() == pSender);
    if (!cOwnsAttacker)
    {
        spdlog::debug("Rejected EnvironmentalHitRequest from player {:X} for unowned attacker {:X}", pSender->GetId(), cPacket.AttackerId);
        return;
    }

    if (!IsPlayerInObjectScope(*pSender, cPacket.CellId, nullptr))
    {
        spdlog::debug("Rejected out-of-cell EnvironmentalHitRequest from player {:X} for object {:x}:{:x}", pSender->GetId(), cPacket.Target.ModId, cPacket.Target.BaseId);
        return;
    }

    const uint64_t cNow = SteadyNowMs();
    const uint64_t cTargetKey = (static_cast<uint64_t>(cPacket.Target.ModId) << 32) | cPacket.Target.BaseId;

    // Entries are not removed on disconnect; when the table fills, every budget restarts, which only ever relaxes a flood.
    if (m_environmentalHitSenders.size() >= kMaxEnvironmentalHitSenders && m_environmentalHitSenders.find(pSender->GetId()) == m_environmentalHitSenders.end())
        m_environmentalHitSenders.clear();
    auto [senderIt, cInserted] = m_environmentalHitSenders.try_emplace(pSender->GetId());
    // The shared cooldown is consulted only after the sender passed its own budget. A sender can still hold up to
    // 3 s x its budget of the shared slots, so two flooding senders may delay legitimate roots for one cooldown.
    if (!senderIt->second.TryAdmit(cTargetKey, cNow))
    {
        spdlog::debug("Throttled EnvironmentalHitRequest from player {:X} for object {:x}:{:x}", pSender->GetId(), cPacket.Target.ModId, cPacket.Target.BaseId);
        return;
    }
    if (!m_environmentalHitTargets.TryAdmit(cTargetKey, cNow))
    {
        spdlog::debug("Coalesced EnvironmentalHitRequest from player {:X} for object {:x}:{:x}", pSender->GetId(), cPacket.Target.ModId, cPacket.Target.BaseId);
        return;
    }

    NotifyEnvironmentalHit notify;
    notify.Target = cPacket.Target;
    notify.AttackerId = cPacket.AttackerId;
    notify.Source = cPacket.Source;
    notify.Projectile = cPacket.Projectile;
    notify.Flags = EnvironmentalHit::SanitizeFlags(cPacket.Flags);

    for (auto pPlayer : m_world.GetPlayerManager())
    {
        if (pPlayer != pSender && (pPlayer->GetCapabilities() & kCapEnvironmentalHit) != 0 &&
            IsRecipientInObjectScope(*pPlayer, cPacket.CellId, nullptr))
        {
            pPlayer->Send(notify);
        }
    }
}

void ObjectService::OnLockChange(const PacketEvent<LockChangeRequest>& acMessage) const noexcept
{
    if (!acMessage.pPlayer || acMessage.Packet.Id == GameId{} || acMessage.Packet.CellId == GameId{})
        return;

    auto objectView = m_world.view<FormIdComponent, ObjectComponent>();
    const auto iter = std::find_if(
        std::begin(objectView), std::end(objectView),
        [objectView, id = acMessage.Packet.Id](auto entity)
        {
            const auto& formIdComponent = objectView.get<FormIdComponent>(entity);
            return formIdComponent.Id == id;
        });

    const CellIdComponent* pObjectCell = iter != std::end(objectView) ? m_world.try_get<CellIdComponent>(*iter) : nullptr;
    if (!IsPlayerInObjectScope(*acMessage.pPlayer, acMessage.Packet.CellId, pObjectCell))
    {
        spdlog::debug(
            "Rejected out-of-cell LockChangeRequest from player {:X} for object {:x}:{:x}",
            acMessage.pPlayer->GetId(), acMessage.Packet.Id.ModId, acMessage.Packet.Id.BaseId);
        return;
    }

    if (iter != std::end(objectView))
    {
        auto& objectComponent = objectView.get<ObjectComponent>(*iter);
        objectComponent.LastSenderId = acMessage.pPlayer->GetId();
        objectComponent.CurrentLockData.IsLocked = acMessage.Packet.IsLocked;
        objectComponent.CurrentLockData.LockLevel = acMessage.Packet.LockLevel;
    }

    NotifyLockChange notifyLockChange;
    notifyLockChange.Id = acMessage.Packet.Id;
    notifyLockChange.IsLocked = acMessage.Packet.IsLocked;
    notifyLockChange.LockLevel = acMessage.Packet.LockLevel;

    for (Player* pPlayer : m_world.GetPlayerManager())
    {
        if (pPlayer == acMessage.pPlayer)
            continue;

        if (IsRecipientInObjectScope(*pPlayer, acMessage.Packet.CellId, pObjectCell))
            pPlayer->Send(notifyLockChange);
    }
}

void ObjectService::OnScriptAnimationRequest(const PacketEvent<ScriptAnimationRequest>& acMessage) noexcept
{
    const auto& packet = acMessage.Packet;
    if (!acMessage.pPlayer || packet.FormID == 0 || packet.EventName.empty())
        return;

    NotifyScriptAnimation message{};
    message.FormID = packet.FormID;
    message.Animation = packet.Animation;
    message.EventName = packet.EventName;

    const auto& senderCell = acMessage.pPlayer->GetCellComponent();
    for (Player* pPlayer : m_world.GetPlayerManager())
    {
        if (pPlayer == acMessage.pPlayer)
            continue;

        if (senderCell && (!pPlayer->GetCellComponent() || !senderCell.IsInRange(pPlayer->GetCellComponent(), false)))
            continue;

        pPlayer->Send(message);
    }
}
