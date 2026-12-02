#include <TiltedOnlinePCH.h>

#include "ActorBindingTracker.h"

#include <AI/AIProcess.h>
#include <Actor.h>
#include <ActorNativeGuard.h>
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
    , m_sync(aWorld, m_registry)
    , m_connectedConnection(aDispatcher.sink<ConnectedEvent>().connect<&ActorBindingTracker::OnSessionReset>(this))
    , m_disconnectedConnection(aDispatcher.sink<DisconnectedEvent>().connect<&ActorBindingTracker::OnSessionDisconnected>(this))
{
}

void ActorBindingTracker::OnSessionReset(const ConnectedEvent&) noexcept
{
    m_sync.ResetSession();
}

void ActorBindingTracker::OnSessionDisconnected(const DisconnectedEvent&) noexcept
{
    m_sync.ResetSession();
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

    const bool cHas3D = pActor->GetNiNode() != nullptr;
    // Verified 1.7.104.0 lock-free probe (EVB-ENG-06, ID 39856: middleHigh ? *(middleHigh + 0x250) : nullptr).
    const bool cHasPhysics = pActor->currentProcess && pActor->currentProcess->GetCharController() != nullptr;
    m_registry.SetReady(aServerId, ActorBindings::kLocalBinding, true);
    m_registry.SetReady(aServerId, ActorBindings::kHas3D, cHas3D);
    m_registry.SetReady(aServerId, ActorBindings::kPhysics, cHasPhysics);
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
            "Applying death state {} to remote actor {:X}, server id: {:X}, epoch: {}, binding_gen: {}, physics: {}, sit: {}, fly: {}, knock: {}, position: ({:.0f}, {:.0f}, {:.0f})",
            aIsDead, pActor->formID, aServerId, aExpectedEpoch, cTicket->BindingGeneration, cHasPhysics ? 1 : 0,
            pActor->actorState.GetSitSleepState(), pActor->actorState.GetFlyState(), pActor->actorState.GetKnockState(),
            pActor->position.x, pActor->position.y, pActor->position.z);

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

bool ActorBindingTracker::IsBindingCurrent(
    const uint32_t aServerId, const uint32_t aExpectedEpoch, const uint32_t aGeneration) const noexcept
{
    const auto cTicket = m_registry.Capture(aServerId);
    if (!cTicket || aGeneration == 0 || cTicket->BindingGeneration != aGeneration)
        return false;
    if (aExpectedEpoch != 0 && cTicket->OwnershipEpoch != aExpectedEpoch)
        return false;
    return true;
}

ActorBindings::Verdict ActorBindingTracker::ExecuteRemoteOperation(
    const uint32_t aServerId, const uint32_t aExpectedEpoch, const ActorBindings::Operation aBindingOp,
    const Lifecycle::Operation aLifeOp, const std::function<void(Actor*)>& acNativeOp) noexcept
{
    const auto cTicket = m_registry.Capture(aServerId);
    if (!cTicket)
    {
        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::PendingCancelled, Lifecycle::Phase::Point, aServerId, Lifecycle::kUnknown, aExpectedEpoch,
            static_cast<uint32_t>(aLifeOp), static_cast<uint32_t>(ActorBindings::Verdict::UnknownEntity), 0);
        return ActorBindings::Verdict::UnknownEntity;
    }

    if (aExpectedEpoch != 0 && cTicket->OwnershipEpoch != aExpectedEpoch)
    {
        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::PendingCancelled, Lifecycle::Phase::Point, aServerId, Lifecycle::kUnknown, aExpectedEpoch,
            static_cast<uint32_t>(aLifeOp), static_cast<uint32_t>(ActorBindings::Verdict::StaleEpoch), cTicket->BindingGeneration);
        return ActorBindings::Verdict::StaleEpoch;
    }

    const uint32_t cFormId = m_registry.FormIdFor(aServerId).value_or(0);
    Actor* pActor = cFormId != 0 ? Cast<Actor>(TESForm::GetById(cFormId)) : nullptr;
    if (!pActor)
    {
        m_registry.SetReady(aServerId, ActorBindings::kLocalBinding | ActorBindings::kHas3D | ActorBindings::kPhysics, false);
        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::PendingCancelled, Lifecycle::Phase::Point, aServerId, cFormId, cTicket->OwnershipEpoch,
            static_cast<uint32_t>(aLifeOp), static_cast<uint32_t>(ActorBindings::Verdict::NotReady), cTicket->BindingGeneration);
        return ActorBindings::Verdict::NotReady;
    }

    const bool cHas3D = pActor->GetNiNode() != nullptr;
    const bool cHasPhysics = pActor->currentProcess && pActor->currentProcess->GetCharController() != nullptr;
    m_registry.SetReady(aServerId, ActorBindings::kLocalBinding, true);
    m_registry.SetReady(aServerId, ActorBindings::kHas3D, cHas3D);
    m_registry.SetReady(aServerId, ActorBindings::kPhysics, cHasPhysics);
    m_registry.SetDead(aServerId, pActor->IsDead());

    const auto cPreVerdict = m_registry.Validate(*cTicket, aBindingOp);
    if (cPreVerdict != ActorBindings::Verdict::Ok)
    {
        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::PendingCancelled, Lifecycle::Phase::Point, aServerId, cFormId, cTicket->OwnershipEpoch,
            static_cast<uint32_t>(aLifeOp), static_cast<uint32_t>(cPreVerdict), cTicket->BindingGeneration);
        return cPreVerdict;
    }

    {
        Lifecycle::NativeScope scope(aLifeOp, aServerId, cFormId, cTicket->OwnershipEpoch, cTicket->BindingGeneration);
        acNativeOp(pActor);
    }

    const auto cPostVerdict = m_registry.Validate(*cTicket, aBindingOp);
    if (cPostVerdict != ActorBindings::Verdict::Ok)
    {
        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::PendingCancelled, Lifecycle::Phase::Point, aServerId, cFormId, cTicket->OwnershipEpoch,
            static_cast<uint32_t>(aLifeOp), static_cast<uint32_t>(cPostVerdict), cTicket->BindingGeneration);
        return cPostVerdict;
    }

    return ActorBindings::Verdict::Ok;
}

ActorBindings::Verdict ActorBindingTracker::ExecuteRemoteMount(
    const uint32_t aRiderServerId, const uint32_t aMountServerId,
    const std::function<void(Actor*, Actor*)>& acNativeOp) noexcept
{
    const auto cRiderTicket = m_registry.Capture(aRiderServerId);
    const auto cMountTicket = m_registry.Capture(aMountServerId);
    if (!cRiderTicket || !cMountTicket)
    {
        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::PendingCancelled, Lifecycle::Phase::Point, aRiderServerId, Lifecycle::kUnknown, 0,
            static_cast<uint32_t>(Lifecycle::Operation::MoveActor), static_cast<uint32_t>(ActorBindings::Verdict::UnknownEntity),
            cRiderTicket ? cRiderTicket->BindingGeneration : 0);
        return ActorBindings::Verdict::UnknownEntity;
    }

    const uint32_t cRiderFormId = m_registry.FormIdFor(aRiderServerId).value_or(0);
    const uint32_t cMountFormId = m_registry.FormIdFor(aMountServerId).value_or(0);
    Actor* pRider = cRiderFormId != 0 ? Cast<Actor>(TESForm::GetById(cRiderFormId)) : nullptr;
    Actor* pMount = cMountFormId != 0 ? Cast<Actor>(TESForm::GetById(cMountFormId)) : nullptr;
    if (!pRider || !pMount)
    {
        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::PendingCancelled, Lifecycle::Phase::Point, aRiderServerId, cRiderFormId, cRiderTicket->OwnershipEpoch,
            static_cast<uint32_t>(Lifecycle::Operation::MoveActor), static_cast<uint32_t>(ActorBindings::Verdict::NotReady),
            cRiderTicket->BindingGeneration);
        return ActorBindings::Verdict::NotReady;
    }

    const bool cRiderHas3D = pRider->GetNiNode() != nullptr;
    const bool cMountHas3D = pMount->GetNiNode() != nullptr;
    const bool cRiderPhysics = pRider->currentProcess && pRider->currentProcess->GetCharController() != nullptr;
    const bool cMountPhysics = pMount->currentProcess && pMount->currentProcess->GetCharController() != nullptr;
    m_registry.SetReady(aRiderServerId, ActorBindings::kLocalBinding, true);
    m_registry.SetReady(aRiderServerId, ActorBindings::kHas3D, cRiderHas3D);
    m_registry.SetReady(aRiderServerId, ActorBindings::kPhysics, cRiderPhysics);
    m_registry.SetDead(aRiderServerId, pRider->IsDead());
    m_registry.SetReady(aMountServerId, ActorBindings::kLocalBinding, true);
    m_registry.SetReady(aMountServerId, ActorBindings::kHas3D, cMountHas3D);
    m_registry.SetReady(aMountServerId, ActorBindings::kPhysics, cMountPhysics);
    m_registry.SetDead(aMountServerId, pMount->IsDead());

    const auto cRiderPre = m_registry.Validate(*cRiderTicket, ActorBindings::Operation::MoveTo);
    if (cRiderPre != ActorBindings::Verdict::Ok)
        return cRiderPre;
    const auto cMountPre = m_registry.Validate(*cMountTicket, ActorBindings::Operation::MoveTo);
    if (cMountPre != ActorBindings::Verdict::Ok)
        return cMountPre;

    const auto cMountReadiness = ActorNativeGuard::CheckRemoteMountReadiness(
        pRider->IsDead(), pMount->IsDead(), cRiderHas3D, cMountHas3D,
        pRider->actorState.GetSitSleepState(), pRider->actorState.GetKnockState());
    if (cMountReadiness != ActorNativeGuard::MountReadiness::Ready)
    {
        spdlog::debug(
            "Deferred/skipped remote mount for rider {:X} onto mount {:X}: readiness={} sit={} knock={} gen={}",
            aRiderServerId, aMountServerId, static_cast<uint32_t>(cMountReadiness),
            pRider->actorState.GetSitSleepState(), pRider->actorState.GetKnockState(), cRiderTicket->BindingGeneration);
        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::PendingCancelled, Lifecycle::Phase::Point, aRiderServerId, cRiderFormId, cRiderTicket->OwnershipEpoch,
            static_cast<uint32_t>(Lifecycle::Operation::MoveActor), static_cast<uint32_t>(ActorBindings::Verdict::NotReady),
            cRiderTicket->BindingGeneration);
        return ActorBindings::Verdict::NotReady;
    }

    {
        Lifecycle::NativeScope scope(
            Lifecycle::Operation::MoveActor, aRiderServerId, cRiderFormId, cRiderTicket->OwnershipEpoch, cRiderTicket->BindingGeneration);
        acNativeOp(pRider, pMount);
    }

    const auto cRiderPost = m_registry.Validate(*cRiderTicket, ActorBindings::Operation::MoveTo);
    if (cRiderPost != ActorBindings::Verdict::Ok)
    {
        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::PendingCancelled, Lifecycle::Phase::Point, aRiderServerId, cRiderFormId, cRiderTicket->OwnershipEpoch,
            static_cast<uint32_t>(Lifecycle::Operation::MoveActor), static_cast<uint32_t>(cRiderPost), cRiderTicket->BindingGeneration);
        return cRiderPost;
    }

    const auto cMountPost = m_registry.Validate(*cMountTicket, ActorBindings::Operation::MoveTo);
    if (cMountPost != ActorBindings::Verdict::Ok)
    {
        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::PendingCancelled, Lifecycle::Phase::Point, aMountServerId, cMountFormId, cMountTicket->OwnershipEpoch,
            static_cast<uint32_t>(Lifecycle::Operation::MoveActor), static_cast<uint32_t>(cMountPost), cMountTicket->BindingGeneration);
        return cMountPost;
    }

    return ActorBindings::Verdict::Ok;
}
} // namespace EngineBridge
