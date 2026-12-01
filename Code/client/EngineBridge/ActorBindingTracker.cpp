#include <TiltedOnlinePCH.h>

#include "ActorBindingTracker.h"

#include <Actor.h>
#include <Components/FormIdComponent.h>
#include <Components/LocalComponent.h>
#include <Components/RemoteComponent.h>
#include <Events/ConnectedEvent.h>
#include <Events/DisconnectedEvent.h>
#include <Games/ActorExtension.h>
#include <LifecycleRecorder.h>
#include <World.h>

namespace EngineBridge
{
ActorBindingTracker::ActorBindingTracker(World& aWorld, entt::dispatcher& aDispatcher) noexcept
    : m_world(aWorld)
    , m_connectedConnection(aDispatcher.sink<ConnectedEvent>().connect<&ActorBindingTracker::OnSessionReset>(this))
    , m_disconnectedConnection(aDispatcher.sink<DisconnectedEvent>().connect<&ActorBindingTracker::OnSessionDisconnected>(this))
    , m_formAdded(aWorld.on_construct<FormIdComponent>().connect<&ActorBindingTracker::OnBindingChanged>(this))
    , m_formUpdated(aWorld.on_update<FormIdComponent>().connect<&ActorBindingTracker::OnBindingChanged>(this))
    , m_formRemoved(aWorld.on_destroy<FormIdComponent>().connect<&ActorBindingTracker::OnBindingRemoved>(this))
    , m_localAdded(aWorld.on_construct<LocalComponent>().connect<&ActorBindingTracker::OnBindingChanged>(this))
    , m_localUpdated(aWorld.on_update<LocalComponent>().connect<&ActorBindingTracker::OnBindingChanged>(this))
    , m_localRemoved(aWorld.on_destroy<LocalComponent>().connect<&ActorBindingTracker::OnBindingRemoved>(this))
    , m_remoteAdded(aWorld.on_construct<RemoteComponent>().connect<&ActorBindingTracker::OnBindingChanged>(this))
    , m_remoteUpdated(aWorld.on_update<RemoteComponent>().connect<&ActorBindingTracker::OnBindingChanged>(this))
    , m_remoteRemoved(aWorld.on_destroy<RemoteComponent>().connect<&ActorBindingTracker::OnBindingRemoved>(this))
{
}

void ActorBindingTracker::OnSessionReset(const ConnectedEvent&) noexcept
{
    m_registry.Reconnect();
    m_entityToServerId.clear();
}

void ActorBindingTracker::OnSessionDisconnected(const DisconnectedEvent&) noexcept
{
    m_registry.Reconnect();
    m_entityToServerId.clear();
}

void ActorBindingTracker::OnBindingChanged(entt::registry& aRegistry, const entt::entity aEntity) noexcept
{
    SyncEntity(aRegistry, aEntity);
}

void ActorBindingTracker::OnBindingRemoved(entt::registry& aRegistry, const entt::entity aEntity) noexcept
{
    SyncEntity(aRegistry, aEntity);
}

void ActorBindingTracker::SyncEntity(entt::registry& aRegistry, const entt::entity aEntity) noexcept
{
    const uint32_t cEntityKey = entt::to_integral(aEntity);
    const auto* pForm = aRegistry.try_get<FormIdComponent>(aEntity);
    const auto* pLocal = aRegistry.try_get<LocalComponent>(aEntity);
    const auto* pRemote = aRegistry.try_get<RemoteComponent>(aEntity);

    uint32_t serverId = 0;
    uint32_t epoch = 0;
    if (pLocal)
    {
        serverId = pLocal->Id;
        epoch = pLocal->OwnershipEpoch;
    }
    else if (pRemote)
    {
        serverId = pRemote->Id;
        epoch = pRemote->OwnershipEpoch;
    }

    const auto priorIt = m_entityToServerId.find(cEntityKey);
    if (!pForm || pForm->Id == 0 || epoch == 0 || (!pLocal && !pRemote))
    {
        if (priorIt != m_entityToServerId.end())
        {
            m_registry.Invalidate(priorIt->second);
            m_entityToServerId.erase(priorIt);
        }
        return;
    }

    if (priorIt != m_entityToServerId.end() && priorIt->second != serverId)
        m_registry.Invalidate(priorIt->second);

    m_entityToServerId[cEntityKey] = serverId;
    m_registry.SyncBinding(serverId, pForm->Id, epoch);
}

uint32_t ActorBindingTracker::GetGeneration(const uint32_t aServerId) const noexcept
{
    return m_registry.GenerationFor(aServerId);
}

ActorBindings::Verdict ActorBindingTracker::ExecuteRemoteDeathState(
    const uint32_t aServerId, const uint32_t aExpectedEpoch, const bool aIsDead,
    const std::function<void(Actor*)>& acNativeOp) noexcept
{
    const auto cLifeOp = aIsDead ? Lifecycle::Operation::Kill : Lifecycle::Operation::Resurrect;
    const auto cBindingOp = ActorBindings::Operation::ApplyDeathState;

    const auto cTicket = m_registry.Capture(aServerId);
    if (!cTicket)
    {
        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::PendingCancelled, Lifecycle::Phase::Point, aServerId, Lifecycle::kUnknown, aExpectedEpoch,
            static_cast<uint32_t>(cLifeOp), static_cast<uint32_t>(ActorBindings::Verdict::UnknownEntity), 0);
        return ActorBindings::Verdict::UnknownEntity;
    }

    if (aExpectedEpoch == 0 || cTicket->OwnershipEpoch != aExpectedEpoch)
    {
        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::PendingCancelled, Lifecycle::Phase::Point, aServerId, Lifecycle::kUnknown, aExpectedEpoch,
            static_cast<uint32_t>(cLifeOp), static_cast<uint32_t>(ActorBindings::Verdict::StaleEpoch), cTicket->BindingGeneration);
        return ActorBindings::Verdict::StaleEpoch;
    }

    const auto cFormIdOpt = m_registry.FormIdFor(aServerId);
    const uint32_t cFormId = cFormIdOpt.value_or(0);
    Actor* pActor = cFormId != 0 ? Cast<Actor>(TESForm::GetById(cFormId)) : nullptr;
    if (!pActor)
    {
        m_registry.SetReady(aServerId, ActorBindings::kLocalBinding | ActorBindings::kHas3D, false);
        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::PendingCancelled, Lifecycle::Phase::Point, aServerId, cFormId, aExpectedEpoch,
            static_cast<uint32_t>(cLifeOp), static_cast<uint32_t>(ActorBindings::Verdict::NotReady), cTicket->BindingGeneration);
        return ActorBindings::Verdict::NotReady;
    }

    ActorExtension* pExtension = pActor->GetExtension();
    // Players must never be killed through remote NPC death synchronization.
    if (!pExtension || pExtension->IsPlayer())
        return ActorBindings::Verdict::Ok;

    m_registry.SetReady(aServerId, ActorBindings::kLocalBinding, true);
    m_registry.SetReady(aServerId, ActorBindings::kHas3D, pActor->GetNiNode() != nullptr);
    m_registry.SetDead(aServerId, pActor->IsDead());

    const auto cPreVerdict = m_registry.Validate(*cTicket, cBindingOp);
    if (cPreVerdict != ActorBindings::Verdict::Ok)
    {
        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::PendingCancelled, Lifecycle::Phase::Point, aServerId, cFormId, aExpectedEpoch,
            static_cast<uint32_t>(cLifeOp), static_cast<uint32_t>(cPreVerdict), cTicket->BindingGeneration);
        return cPreVerdict;
    }

    if (pActor->IsDead() != aIsDead)
    {
        spdlog::info(
            "Applying death state {} to remote actor {:X}, server id: {:X}, epoch: {}, binding_gen: {}, position: ({:.0f}, {:.0f}, {:.0f})",
            aIsDead, pActor->formID, aServerId, aExpectedEpoch, cTicket->BindingGeneration, pActor->position.x, pActor->position.y, pActor->position.z);

        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::DeathState, Lifecycle::Phase::Point, aServerId, cFormId, aExpectedEpoch, aIsDead ? 1u : 0u, 1, cTicket->BindingGeneration);
        {
            Lifecycle::NativeScope scope(cLifeOp, aServerId, cFormId, aExpectedEpoch, cTicket->BindingGeneration);
            acNativeOp(pActor);
        }

        // Revalidate after the potentially reentrant native call; never use pActor or ECS references without checking.
        const auto cPostVerdict = m_registry.Validate(*cTicket, cBindingOp);
        if (cPostVerdict != ActorBindings::Verdict::Ok)
        {
            Lifecycle::Recorder::Get().Record(
                Lifecycle::Event::PendingCancelled, Lifecycle::Phase::Point, aServerId, cFormId, aExpectedEpoch,
                static_cast<uint32_t>(cLifeOp), static_cast<uint32_t>(cPostVerdict), cTicket->BindingGeneration);
            spdlog::debug(
                "Actor {:X} binding changed during reentrant death-state call (epoch {}, gen {}, verdict {})",
                aServerId, aExpectedEpoch, cTicket->BindingGeneration, static_cast<uint32_t>(cPostVerdict));
            return cPostVerdict;
        }

        Actor* pPostActor = Cast<Actor>(TESForm::GetById(cFormId));
        m_registry.SetDead(aServerId, pPostActor ? pPostActor->IsDead() : aIsDead);
    }

    return ActorBindings::Verdict::Ok;
}
} // namespace EngineBridge
