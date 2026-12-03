#include <TiltedOnlinePCH.h>

#include <cmath>
#include <Services/ActorValueService.h>
#include <EngineBridge/ActorBindingTracker.h>
#include <ActorNativeGuard.h>
#include <LifecycleRecorder.h>
#include <World.h>
#include <Forms/ActorValueInfo.h>
#include <Games/References.h>
#include <Components.h>

#include <Events/UpdateEvent.h>
#include <Events/ActorRemovedEvent.h>
#include <Events/ConnectedEvent.h>
#include <Events/DisconnectedEvent.h>
#include <Events/HealthChangeEvent.h>

#include <Messages/NotifyActorValueChanges.h>
#include <Messages/RequestActorValueChanges.h>
#include <Messages/NotifyActorMaxValueChanges.h>
#include <Messages/RequestActorMaxValueChanges.h>
#include <Messages/NotifyHealthChangeBroadcast.h>
#include <Messages/RequestHealthChangeBroadcast.h>
#include <Messages/NotifyDeathStateChange.h>
#include <Messages/RequestDeathStateChange.h>

#include <misc/ActorValueOwner.h>

ActorValueService::ActorValueService(World& aWorld, entt::dispatcher& aDispatcher, TransportService& aTransport) noexcept
    : m_world(aWorld)
    , m_dispatcher(aDispatcher)
    , m_transport(aTransport)
{
    m_world.on_construct<LocalComponent>().connect<&ActorValueService::OnLocalComponentAdded>(this);
    m_dispatcher.sink<DisconnectedEvent>().connect<&ActorValueService::OnDisconnected>(this);
    m_dispatcher.sink<ActorRemovedEvent>().connect<&ActorValueService::OnActorRemoved>(this);
    m_dispatcher.sink<UpdateEvent>().connect<&ActorValueService::OnUpdate>(this);
    m_dispatcher.sink<NotifyActorValueChanges>().connect<&ActorValueService::OnActorValueChanges>(this);
    m_dispatcher.sink<NotifyActorMaxValueChanges>().connect<&ActorValueService::OnActorMaxValueChanges>(this);
    m_dispatcher.sink<HealthChangeEvent>().connect<&ActorValueService::OnHealthChange>(this);
    m_dispatcher.sink<NotifyHealthChangeBroadcast>().connect<&ActorValueService::OnHealthChangeBroadcast>(this);
    m_dispatcher.sink<NotifyDeathStateChange>().connect<&ActorValueService::OnDeathStateChange>(this);
}

void ActorValueService::CreateActorValuesComponent(const entt::entity aEntity, Actor* apActor) noexcept
{
    auto& actorValuesComponent = m_world.emplace_or_replace<ActorValuesComponent>(aEntity);

    for (int i = 0; i < ActorValueInfo::kActorValueCount; i++)
    {
        float value = apActor->GetActorValue(i);
        actorValuesComponent.CurrentActorValues.ActorValuesList.insert({i, value});
        float maxValue = apActor->GetActorPermanentValue(i);
        actorValuesComponent.CurrentActorValues.ActorMaxValuesList.insert({i, maxValue});
    }
}

void ActorValueService::OnLocalComponentAdded(entt::registry& aRegistry, const entt::entity aEntity) noexcept
{
    const auto& formIdComponent = aRegistry.get<FormIdComponent>(aEntity);
    Actor* pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));

    if (pActor != NULL)
    {
        auto& localComponent = aRegistry.get<LocalComponent>(aEntity);
        localComponent.IsDead = pActor->IsDead();
        localComponent.IsWeaponDrawn = pActor->actorState.IsWeaponDrawn();
        CreateActorValuesComponent(aEntity, pActor);
    }
}

void ActorValueService::OnDisconnected(const DisconnectedEvent& acEvent) noexcept
{
    m_smallHealthChanges.clear();
    // TODO: this crashes sometimes, no clue why
    m_world.clear<ActorValuesComponent>();
}

void ActorValueService::OnActorRemoved(const ActorRemovedEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    auto view = m_world.view<FormIdComponent>();
    const uint32_t formId = acEvent.FormId;

    const auto it = std::find_if(
        std::begin(view), std::end(view),
        [view, formId](auto entity)
        {
            const auto& formIdComponent = view.get<FormIdComponent>(entity);

            return formIdComponent.Id == formId;
        });

    if (it != std::end(view))
        m_world.remove<ActorValuesComponent>(*it);
}

void ActorValueService::OnUpdate(const UpdateEvent& acEvent) noexcept
{
    RunSmallHealthUpdates();
    RunDeathStateUpdates();
    RunActorValuesUpdates();
}

void ActorValueService::BroadcastActorValues() noexcept
{
    if (!m_transport.IsConnected())
        return;

    auto view = m_world.view<FormIdComponent, LocalComponent, ActorValuesComponent>();

    for (auto entity : view)
    {
        auto& formIdComponent = view.get<FormIdComponent>(entity);
        auto* pForm = TESForm::GetById(formIdComponent.Id);
        auto* pActor = Cast<Actor>(pForm);

        if (!pActor)
            continue;

        auto& localComponent = view.get<LocalComponent>(entity);
        auto& actorValuesComponent = view.get<ActorValuesComponent>(entity);

        RequestActorValueChanges requestValueChanges;
        requestValueChanges.Id = localComponent.Id;
        requestValueChanges.OwnershipEpoch = localComponent.OwnershipEpoch;
        RequestActorMaxValueChanges requestMaxValueChanges;
        requestMaxValueChanges.Id = localComponent.Id;
        requestMaxValueChanges.OwnershipEpoch = localComponent.OwnershipEpoch;

        bool isPlayer = pActor->GetExtension() && pActor->GetExtension()->IsPlayer();

        for (int i = 0; i < ActorValueInfo::kActorValueCount; i++)
        {
            if (isPlayer && i == ActorValueInfo::kDragonSouls)
                continue;
            
            float newValue = pActor->GetActorValue(i);
            float oldValue = actorValuesComponent.CurrentActorValues.ActorValuesList[i];
            if (newValue != oldValue)
            {
                requestValueChanges.Values.insert({i, newValue});
                actorValuesComponent.CurrentActorValues.ActorValuesList[i] = newValue;
            }

            float newMaxValue = pActor->GetActorPermanentValue(i);
            float oldMaxValue = actorValuesComponent.CurrentActorValues.ActorMaxValuesList[i];
            if (newMaxValue != oldMaxValue)
            {
                requestMaxValueChanges.Values.insert({i, newMaxValue});
                actorValuesComponent.CurrentActorValues.ActorMaxValuesList[i] = newMaxValue;
            }
        }

        if (requestValueChanges.Values.size() > 0)
        {
            m_transport.Send(requestValueChanges);
        }

        if (requestMaxValueChanges.Values.size() > 0)
        {
            m_transport.Send(requestMaxValueChanges);
        }
    }
}

void ActorValueService::OnHealthChange(const HealthChangeEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    auto view = m_world.view<FormIdComponent>();

    const auto hitteeIt = std::find_if(std::begin(view), std::end(view), [id = acEvent.HitteeId, view](entt::entity entity) { return view.get<FormIdComponent>(entity).Id == id; });

    if (hitteeIt == std::end(view))
    {
        spdlog::warn("Health change event form id component not found, form id: {:X}", acEvent.HitteeId);
        return;
    }

    std::optional<uint32_t> serverIdRes = Utils::GetServerId(*hitteeIt);
    if (!serverIdRes.has_value())
    {
        spdlog::error("{}: failed to find server id", __FUNCTION__);
        return;
    }

    uint32_t serverId = serverIdRes.value();

    if (acEvent.DeltaHealth > -1.0f && acEvent.DeltaHealth < 1.0f)
    {
        if (m_smallHealthChanges.find(serverId) == m_smallHealthChanges.end())
            m_smallHealthChanges[serverId] = acEvent.DeltaHealth;
        else
            m_smallHealthChanges[serverId] += acEvent.DeltaHealth;
        return;
    }

    RequestHealthChangeBroadcast requestHealthChange;
    requestHealthChange.Id = serverId;
    requestHealthChange.DeltaHealth = acEvent.DeltaHealth;

    m_transport.Send(requestHealthChange);

    spdlog::debug("Sent out delta health through collection: {:X}:{:f}", serverId, acEvent.DeltaHealth);
}

void ActorValueService::RunSmallHealthUpdates() noexcept
{
    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenUpdates = 250ms;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSendTimePoint < cDelayBetweenUpdates)
        return;

    lastSendTimePoint = now;

    if (!m_smallHealthChanges.empty())
    {
        for (auto& value : m_smallHealthChanges)
        {
            RequestHealthChangeBroadcast requestHealthChange;
            requestHealthChange.Id = value.first;
            requestHealthChange.DeltaHealth = value.second;

            m_transport.Send(requestHealthChange);

            spdlog::debug("Sent out delta health through timer, {:X}:{:f}", value.first, value.second);
        }

        m_smallHealthChanges.clear();
    }
}

void ActorValueService::RunDeathStateUpdates() noexcept
{
    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenUpdates = 250ms;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSendTimePoint < cDelayBetweenUpdates)
        return;

    lastSendTimePoint = now;

    auto localView = m_world.view<FormIdComponent, LocalComponent>();

    for (auto entity : localView)
    {
        const auto& formIdComponent = localView.get<FormIdComponent>(entity);
        Actor* const pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
        if (!pActor)
            continue;

        auto& localComponent = localView.get<LocalComponent>(entity);

        bool isDead = pActor->IsDead();
        if (isDead != localComponent.IsDead)
        {
            localComponent.IsDead = isDead;

            // The position is logged so a corpse that ends up elsewhere on another client can be measured (STAB-026).
            spdlog::info("Sending death state {} for local actor {:X}, server id: {:X}, position: ({:.0f}, {:.0f}, {:.0f})", isDead, pActor->formID, localComponent.Id,
                         pActor->position.x, pActor->position.y, pActor->position.z);
            Lifecycle::Recorder::Get().Record(Lifecycle::Event::DeathState, Lifecycle::Phase::Point, localComponent.Id, pActor->formID, localComponent.OwnershipEpoch, isDead ? 1u : 0u, 0);

            RequestDeathStateChange requestChange;
            requestChange.Id = localComponent.Id;
            requestChange.OwnershipEpoch = localComponent.OwnershipEpoch;
            requestChange.IsDead = isDead;

            m_transport.Send(requestChange);
        }
    }
}

void ActorValueService::RunActorValuesUpdates() noexcept
{
    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenUpdates = 1000ms;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSendTimePoint < cDelayBetweenUpdates)
        return;

    lastSendTimePoint = now;

    BroadcastActorValues();
}

void ActorValueService::OnHealthChangeBroadcast(const NotifyHealthChangeBroadcast& acMessage) const noexcept
{
    if (!std::isfinite(acMessage.DeltaHealth))
    {
        spdlog::warn("{}: ignoring non-finite health delta for server id {:X}", __FUNCTION__, acMessage.Id);
        return;
    }

    Actor* pActor = Utils::GetByServerId<Actor>(acMessage.Id);
    if (!pActor)
    {
        auto pendingView = m_world.view<RemoteComponent, WaitingFor3D>();
        for (const auto entity : pendingView)
        {
            if (pendingView.get<RemoteComponent>(entity).Id != acMessage.Id)
                continue;

            auto& waiting = pendingView.get<WaitingFor3D>(entity);
            auto& values = waiting.SpawnRequest.InitialActorValues.ActorValuesList;
            const auto health = values.find(ActorValueInfo::kHealth);
            if (health != values.end())
            {
                const float cNextHealth = health->second + acMessage.DeltaHealth;
                if (std::isfinite(cNextHealth))
                {
                    values[ActorValueInfo::kHealth] = cNextHealth;
                    waiting.MarkSnapshotChanged();
                }
            }
            return;
        }

        spdlog::error("{}: could not find actor server id {:X}", __FUNCTION__, acMessage.Id);
        return;
    }

    const uint32_t cFormId = pActor->formID;
    const float cCurrentHealth = pActor->GetActorValue(ActorValueInfo::kHealth);
    const float newHealth = cCurrentHealth + acMessage.DeltaHealth;
    if (!std::isfinite(newHealth))
        return;

    // Capture pre-call identity and remote role before any potentially reentrant ForceActorValue call.
    GamePtr<Actor> actorRef(pActor);
    ActorExtension* pPreExt = pActor->GetExtension();
    const bool cWasRemote = pPreExt && pPreExt->IsRemote();
    const bool cWasPlayer = pPreExt && pPreExt->IsPlayer();
    const bool cWasEssential = pActor->IsEssentialEx();
    const bool cWasDead = pActor->IsDead();
    auto& bindings = m_world.GetActorBindings();
    const uint32_t cPreSession = bindings.GetSession();
    const uint32_t cPreGen = bindings.GetGeneration(acMessage.Id);
    uint32_t preEpoch = 0;

    // Check WaitingFor3D BEFORE ForceActorValue: calling ForceActorValue(DAMAGE, kHealth, <= 0)
    // before 3D is loaded invokes KillImpl with Get3D() == nullptr (skipping Havok ragdoll and
    // leaving the corpse standing upright). Fold delta into WaitingFor3D instead.
    if (cWasRemote)
    {
        auto remoteView = m_world.view<RemoteComponent>();
        for (const auto entity : remoteView)
        {
            const auto& remote = remoteView.get<RemoteComponent>(entity);
            if (remote.Id == acMessage.Id)
            {
                preEpoch = remote.OwnershipEpoch;
                if (WaitingFor3D* pWaiting = m_world.try_get<WaitingFor3D>(entity))
                {
                    auto& avList = pWaiting->SpawnRequest.InitialActorValues.ActorValuesList;
                    const auto it = avList.find(ActorValueInfo::kHealth);
                    const float cBaseHealth = it != avList.end() ? it->second : cCurrentHealth;
                    const float cDeferredHealth = cBaseHealth + acMessage.DeltaHealth;
                    if (std::isfinite(cDeferredHealth))
                    {
                        avList[ActorValueInfo::kHealth] = ActorNativeGuard::ClampRemoteHealthBeforeForce(
                            cWasPlayer, cWasEssential, cWasDead, cDeferredHealth);
                        pWaiting->MarkSnapshotChanged();
                        if (ActorNativeGuard::ShouldKillRemoteOnZeroHealth(
                                cWasPlayer, cWasEssential, cWasDead, cDeferredHealth))
                        {
                            pWaiting->SpawnRequest.IsDead = true;
                        }
                    }
                    return;
                }
                break;
            }
        }
    }

    // Verified 1.7.104.0 Actor::RestoreActorValue (0x1406c5220) invokes Actor::HandleHealthDamage (0x1406cc3d0)
    // whenever ForceMode::DAMAGE lowers kHealth. Clamp essential remote NPCs and remote players above 0 before
    // ForceActorValue so the engine cannot put them into unrecoverable remote bleedout (#645), and only open
    // g_forceAnimation when a remote kill is explicitly authorized.
    const float cForceHealth = cWasRemote
        ? ActorNativeGuard::ClampRemoteHealthBeforeForce(cWasPlayer, cWasEssential, cWasDead, newHealth)
        : newHealth;
    extern thread_local bool g_forceAnimation;
    const bool cPrevForceAnimation = g_forceAnimation;
    if (cWasRemote && ActorNativeGuard::ShouldKillRemoteOnZeroHealth(cWasPlayer, cWasEssential, cWasDead, cForceHealth))
        g_forceAnimation = true;
    pActor->ForceActorValue(ActorValueOwner::ForceMode::DAMAGE, ActorValueInfo::kHealth, cForceHealth);
    g_forceAnimation = cPrevForceAnimation;

    // Re-resolve after potentially reentrant ForceActorValue before touching Actor* or killing.
    pActor = Cast<Actor>(TESForm::GetById(cFormId));
    if (!pActor || pActor != *actorRef)
        return;

    const float health = pActor->GetActorValue(ActorValueInfo::kHealth);
    ActorExtension* pExtension = pActor->GetExtension();
    if (!pExtension || pExtension->IsRemote() != cWasRemote)
        return;

    // Players and essential NPCs must never be force-killed by a zero-HP broadcast (#645).
    if (ActorNativeGuard::ShouldKillRemoteOnZeroHealth(
            pExtension->IsPlayer(), pActor->IsEssentialEx(), pActor->IsDead(), health))
    {
        if (cWasRemote)
        {
            if (preEpoch == 0 || bindings.GetSession() != cPreSession ||
                !bindings.IsBindingCurrent(acMessage.Id, preEpoch, cPreGen))
                return;

            entt::entity matchedEntity = entt::null;
            auto view = m_world.view<RemoteComponent>();
            for (const auto entity : view)
            {
                const auto& remote = view.get<RemoteComponent>(entity);
                if (remote.Id == acMessage.Id && remote.OwnershipEpoch == preEpoch)
                {
                    matchedEntity = entity;
                    break;
                }
            }
            if (matchedEntity == entt::null)
                return;

            if (WaitingFor3D* pWaiting = m_world.try_get<WaitingFor3D>(matchedEntity))
            {
                pWaiting->SpawnRequest.IsDead = true;
                pWaiting->MarkSnapshotChanged();
                return;
            }

            bindings.ExecuteRemoteDeathState(
                acMessage.Id, preEpoch, true, [](Actor* apActor) { apActor->Kill(); });
            return;
        }

        if (bindings.GetSession() != cPreSession || (cPreGen != 0 && bindings.GetGeneration(acMessage.Id) != cPreGen))
            return;

        Lifecycle::NativeScope scope(Lifecycle::Operation::Kill, acMessage.Id, cFormId, Lifecycle::kUnknown, cPreGen);
        pActor->Kill();
    }
}

void ActorValueService::OnActorValueChanges(const NotifyActorValueChanges& acMessage) const noexcept
{
    auto view = m_world.view<RemoteComponent>();

    const auto itor = std::find_if(std::begin(view), std::end(view), [&acMessage, view](entt::entity entity)
    {
        const auto& remote = view.get<RemoteComponent>(entity);
        return remote.Id == acMessage.Id && acMessage.OwnershipEpoch != 0 && remote.OwnershipEpoch == acMessage.OwnershipEpoch;
    });

    if (itor == std::end(view))
        return;

    auto* pWaiting = m_world.try_get<WaitingFor3D>(*itor);
    const auto* pForm = m_world.try_get<FormIdComponent>(*itor);
    if (!pWaiting && !pForm)
        return;
    const uint32_t cFormId = pForm ? pForm->Id : 0;
    const uint32_t cGeneration = m_world.GetActorBindings().GetGeneration(acMessage.Id);

    for (const auto& [key, value] : acMessage.Values)
    {
        // Syncing dragon souls triggers "Dragon soul collected" event
        if (key == ActorValueInfo::kDragonSouls || key == ActorValueInfo::kHealth)
            continue;
        if (key >= static_cast<uint32_t>(ActorValueInfo::kActorValueCount) || !std::isfinite(value))
        {
            spdlog::warn("{}: ignoring invalid actor value key={} value={} for server id {:X}", __FUNCTION__, key, value, acMessage.Id);
            continue;
        }
        if (pWaiting)
        {
            pWaiting->SpawnRequest.InitialActorValues.ActorValuesList[key] = value;
            pWaiting->MarkSnapshotChanged();
            continue;
        }
        if (cGeneration != 0 && !m_world.GetActorBindings().IsBindingCurrent(acMessage.Id, acMessage.OwnershipEpoch, cGeneration))
            return;

        Actor* const pActor = Cast<Actor>(TESForm::GetById(cFormId));
        if (!pActor)
            return;

        spdlog::debug("Actor value update, server ID: {:X}, key: {}, value: {}", acMessage.Id, key, value);

        if (key == ActorValueInfo::kStamina || key == ActorValueInfo::kMagicka || key == ActorValueInfo::kHealth)
        {
            pActor->ForceActorValue(ActorValueOwner::ForceMode::DAMAGE, key, value);
            continue;
        }
        pActor->SetActorValue(key, value);
    }
}

void ActorValueService::OnActorMaxValueChanges(const NotifyActorMaxValueChanges& acMessage) const noexcept
{
    auto view = m_world.view<RemoteComponent>();

    const auto it = std::find_if(std::begin(view), std::end(view), [&acMessage, view](entt::entity entity)
    {
        const auto& remote = view.get<RemoteComponent>(entity);
        return remote.Id == acMessage.Id && acMessage.OwnershipEpoch != 0 && remote.OwnershipEpoch == acMessage.OwnershipEpoch;
    });

    if (it == std::end(view))
        return;

    auto* pWaiting = m_world.try_get<WaitingFor3D>(*it);
    const auto* pForm = m_world.try_get<FormIdComponent>(*it);
    if (!pWaiting && !pForm)
        return;
    const uint32_t cFormId = pForm ? pForm->Id : 0;
    const uint32_t cGeneration = m_world.GetActorBindings().GetGeneration(acMessage.Id);

    for (const auto& [key, value] : acMessage.Values)
    {
        if (key == ActorValueInfo::kDragonSouls)
            continue;
        if (key >= static_cast<uint32_t>(ActorValueInfo::kActorValueCount) || !std::isfinite(value))
        {
            spdlog::warn("{}: ignoring invalid max actor value key={} value={} for server id {:X}", __FUNCTION__, key, value, acMessage.Id);
            continue;
        }
        if (pWaiting)
        {
            pWaiting->SpawnRequest.InitialActorValues.ActorMaxValuesList[key] = value;
            pWaiting->MarkSnapshotChanged();
            continue;
        }
        if (cGeneration != 0 && !m_world.GetActorBindings().IsBindingCurrent(acMessage.Id, acMessage.OwnershipEpoch, cGeneration))
            return;

        Actor* pActor = Cast<Actor>(TESForm::GetById(cFormId));
        if (!pActor)
            return;

        spdlog::debug("Actor max value update, server ID: {:X}, key: {}, value: {}", acMessage.Id, key, value);

        pActor->ForceActorValue(ActorValueOwner::ForceMode::PERMANENT, key, value);
    }
}

void ActorValueService::OnDeathStateChange(const NotifyDeathStateChange& acMessage) const noexcept
{
    auto view = m_world.view<RemoteComponent>();

    const auto it = std::find_if(std::begin(view), std::end(view), [&acMessage, view](entt::entity entity)
    {
        const auto& remote = view.get<RemoteComponent>(entity);
        return remote.Id == acMessage.Id && acMessage.OwnershipEpoch != 0 && remote.OwnershipEpoch == acMessage.OwnershipEpoch;
    });

    if (it == std::end(view))
    {
        const auto cEntity = Utils::FindEntityByServerId(acMessage.Id);
        spdlog::info(
            "Dropped death state {} for server id {:X} at epoch {}, entity found: {}, has form id: {}, waiting for 3D: {}", acMessage.IsDead, acMessage.Id, acMessage.OwnershipEpoch,
            cEntity.has_value(), cEntity && m_world.all_of<FormIdComponent>(*cEntity), cEntity && m_world.all_of<WaitingFor3D>(*cEntity));
        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::PendingCancelled, Lifecycle::Phase::Point, acMessage.Id, Lifecycle::kUnknown, acMessage.OwnershipEpoch,
            static_cast<uint32_t>(acMessage.IsDead ? Lifecycle::Operation::Kill : Lifecycle::Operation::Resurrect),
            static_cast<uint32_t>(cEntity ? ActorBindings::Verdict::StaleEpoch : ActorBindings::Verdict::UnknownEntity),
            m_world.GetActorBindings().GetGeneration(acMessage.Id));
        return;
    }

    if (WaitingFor3D* pWaiting = m_world.try_get<WaitingFor3D>(*it))
    {
        // Defer Kill()/Respawn() until 3D is loaded so 1.7.104.0 Actor::KillImpl activates Havok ragdoll.
        pWaiting->SpawnRequest.IsDead = acMessage.IsDead;
        if (!acMessage.IsDead)
        {
            auto& values = pWaiting->SpawnRequest.InitialActorValues.ActorValuesList;
            const auto health = values.find(ActorValueInfo::kHealth);
            if (health != values.end() && health->second <= 0.f)
                values.erase(health);
        }
        pWaiting->MarkSnapshotChanged();
        return;
    }

    m_world.GetActorBindings().ExecuteRemoteDeathState(
        acMessage.Id, acMessage.OwnershipEpoch, acMessage.IsDead,
        [isDead = acMessage.IsDead](Actor* apActor)
        {
            isDead ? apActor->Kill() : apActor->Respawn();
        });
}
