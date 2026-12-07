#include <TiltedOnlinePCH.h>

#include <cmath>
#include <limits>
#include <Services/ActorValueService.h>
#include <EngineBridge/ActorBindingTracker.h>
#include <ActorNativeGuard.h>
#include <LifecycleRecorder.h>
#include <World.h>
#include <AI/AIProcess.h>
#include <Misc/MiddleProcess.h>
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
    // AUD-CMB-02: a new owner (spawn or ownership transfer) publishes its health once after kOwnerHealthSettleMs, so
    // copies that drifted under the previous owner converge on the new authority without waiting for another change.
    actorValuesComponent.LastHealthChange = std::chrono::steady_clock::now();
    actorValuesComponent.HealthSettled = false;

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
    if (aRegistry.all_of<PendingRemoteDeath>(aEntity))
        aRegistry.remove<PendingRemoteDeath>(aEntity);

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
    m_lastLocalHealthChange.clear();
    m_lethalHitCredit.clear();
    m_world.clear<PendingRemoteDeath>();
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
    {
        m_world.remove<ActorValuesComponent>(*it);
        if (m_world.all_of<PendingRemoteDeath>(*it))
            m_world.remove<PendingRemoteDeath>(*it);
    }
}

void ActorValueService::OnUpdate(const UpdateEvent& acEvent) noexcept
{
    RunSmallHealthUpdates();
    RunDeathStateUpdates();
    RunPendingRemoteDeaths(acEvent.Delta * 1000.0);
    RunActorValuesUpdates();

    // Forget quiet periods that have elapsed; a missing entry reads as quiet.
    const auto cNow = std::chrono::steady_clock::now();
    if (cNow >= m_nextHealthChangePrune)
    {
        m_nextHealthChangePrune = cNow + std::chrono::seconds(5);
        for (auto it = m_lastLocalHealthChange.begin(); it != m_lastLocalHealthChange.end();)
        {
            if (cNow - it->second >= std::chrono::milliseconds(ActorNativeGuard::kRemoteHealthQuietMs))
                it = m_lastLocalHealthChange.erase(it);
            else
                ++it;
        }
        for (auto it = m_lethalHitCredit.begin(); it != m_lethalHitCredit.end();)
        {
            if (cNow - it->second >= std::chrono::milliseconds(ActorNativeGuard::kLethalHitCreditMs))
                it = m_lethalHitCredit.erase(it);
            else
                ++it;
        }
    }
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

        const auto cNow = std::chrono::steady_clock::now();
        bool healthChanged = false;
        bool healthSettledTriggered = false;
        for (int i = 0; i < ActorValueInfo::kActorValueCount; i++)
        {
            if (isPlayer && i == ActorValueInfo::kDragonSouls)
                continue;
            
            float newValue = pActor->GetActorValue(i);
            float oldValue = actorValuesComponent.CurrentActorValues.ActorValuesList[i];
            if (newValue != oldValue)
            {
                requestValueChanges.Values.insert({i, newValue});
                if (i == ActorValueInfo::kHealth)
                    healthChanged = true;
            }
            else if (i == ActorValueInfo::kHealth &&
                     ActorNativeGuard::ShouldSendSettledHealth(
                         actorValuesComponent.HealthSettled,
                         std::chrono::duration_cast<std::chrono::milliseconds>(cNow - actorValuesComponent.LastHealthChange).count()))
            {
                // AUD-CMB-02: one fresh absolute after the last change lets remote copies re-anchor.
                requestValueChanges.Values.insert({i, newValue});
                healthSettledTriggered = true;
            }

            float newMaxValue = pActor->GetActorPermanentValue(i);
            float oldMaxValue = actorValuesComponent.CurrentActorValues.ActorMaxValuesList[i];
            if (newMaxValue != oldMaxValue)
                requestMaxValueChanges.Values.insert({i, newMaxValue});
        }

        // QA-DEF-01 (EVR-01 sibling): commit cached values and HealthSettled only after transport admission,
        // so a refused value/re-anchor broadcast is retried instead of leaving remote copies permanently drifted.
        if (!requestValueChanges.Values.empty() && m_transport.Send(requestValueChanges))
        {
            for (const auto& [cKey, cValue] : requestValueChanges.Values)
                actorValuesComponent.CurrentActorValues.ActorValuesList[cKey] = cValue;
            if (healthChanged)
            {
                actorValuesComponent.LastHealthChange = cNow;
                actorValuesComponent.HealthSettled = false;
            }
            else if (healthSettledTriggered)
            {
                actorValuesComponent.HealthSettled = true;
            }
        }

        if (!requestMaxValueChanges.Values.empty() && m_transport.Send(requestMaxValueChanges))
        {
            for (const auto& [cKey, cValue] : requestMaxValueChanges.Values)
                actorValuesComponent.CurrentActorValues.ActorMaxValuesList[cKey] = cValue;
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
    if (m_world.all_of<RemoteComponent>(*hitteeIt))
    {
        // A hit by the local player on a remote actor changed its copy here before its owner saw it (AUD-CMB-02).
        RecordLocalHealthChange(serverId);
        if (acEvent.FlooredLethalHit)
            m_lethalHitCredit[serverId] = std::chrono::steady_clock::now();
    }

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

    if (!m_transport.IsConnected() || m_smallHealthChanges.empty())
        return;

    // QA-DEF-04 (EVR-01 sibling): erase only admitted fractional health deltas so transient
    // transport refusals do not silently drop accumulated DoT/poison/bleed damage.
    for (auto it = m_smallHealthChanges.begin(); it != m_smallHealthChanges.end();)
    {
        RequestHealthChangeBroadcast requestHealthChange;
        requestHealthChange.Id = it->first;
        requestHealthChange.DeltaHealth = it->second;

        if (m_transport.Send(requestHealthChange))
        {
            spdlog::debug("Sent out delta health through timer, {:X}:{:f}", it->first, it->second);
            it = m_smallHealthChanges.erase(it);
        }
        else
        {
            ++it;
        }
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
            RequestDeathStateChange requestChange;
            requestChange.Id = localComponent.Id;
            requestChange.OwnershipEpoch = localComponent.OwnershipEpoch;
            requestChange.IsDead = isDead;

            // EVR-01: a refused transition stays pending and is offered again on the next 250 ms poll; the server only
            // learns of states it admitted, so the mark advances only then.
            const bool cAdmitted = m_transport.Send(requestChange);
            localComponent.IsDead = ActorNativeGuard::NextSentDeathState(localComponent.IsDead, isDead, cAdmitted);
            if (!cAdmitted)
            {
                spdlog::debug("Death state {} for local actor {:X}, server id: {:X} was not admitted; retrying", isDead, pActor->formID, localComponent.Id);
                continue;
            }

            // The position is logged so a corpse that ends up elsewhere on another client can be measured (STAB-026).
            spdlog::info("Sending death state {} for local actor {:X}, server id: {:X}, position: ({:.0f}, {:.0f}, {:.0f})", isDead, pActor->formID, localComponent.Id,
                         pActor->position.x, pActor->position.y, pActor->position.z);
            Lifecycle::Recorder::Get().Record(Lifecycle::Event::DeathState, Lifecycle::Phase::Point, localComponent.Id, pActor->formID, localComponent.OwnershipEpoch, isDead ? 1u : 0u, 0);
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

void ActorValueService::OnHealthChangeBroadcast(const NotifyHealthChangeBroadcast& acMessage) noexcept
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
            // EVB-REV-CMB-01 F1: the same floor as a loaded copy; the spawn applies this value when 3D loads.
            RecordLocalHealthChange(acMessage.Id);
            if (ActorNativeGuard::FoldPendingRemoteHealth(waiting.SpawnRequest.InitialActorValues.ActorValuesList, ActorValueInfo::kHealth, nullptr,
                                                          waiting.SpawnRequest.IsDead, acMessage.DeltaHealth))
                waiting.MarkSnapshotChanged();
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
    const bool cWasDead = pActor->IsDead();
    auto& bindings = m_world.GetActorBindings();
    const uint32_t cPreSession = bindings.GetSession();
    const uint32_t cPreGen = bindings.GetGeneration(acMessage.Id);

    if (cWasRemote)
    {
        RecordLocalHealthChange(acMessage.Id);
        // AUD-CMB-01: the owner decides this actor's death and replicates it as NotifyDeathStateChange (epoch fenced,
        // deferred until 3D like below). A delta only moves the copy's health and never to zero, so the order in which
        // deltas arrive here cannot kill a copy whose owner keeps it alive. See ActorNativeGuard::RemoteHealthAfterChange.
        auto remoteView = m_world.view<RemoteComponent>();
        for (const auto entity : remoteView)
        {
            const auto& remote = remoteView.get<RemoteComponent>(entity);
            if (remote.Id != acMessage.Id)
                continue;

            // Check WaitingFor3D BEFORE ForceActorValue: calling ForceActorValue(DAMAGE, kHealth, <= 0)
            // before 3D is loaded invokes KillImpl with Get3D() == nullptr (skipping Havok ragdoll and
            // leaving the corpse standing upright). Fold delta into WaitingFor3D instead.
            if (WaitingFor3D* pWaiting = m_world.try_get<WaitingFor3D>(entity))
            {
                if (ActorNativeGuard::FoldPendingRemoteHealth(pWaiting->SpawnRequest.InitialActorValues.ActorValuesList, ActorValueInfo::kHealth,
                                                              &cCurrentHealth, cWasDead || pWaiting->SpawnRequest.IsDead, acMessage.DeltaHealth))
                    pWaiting->MarkSnapshotChanged();
                return;
            }
            break;
        }

        // Verified 1.7.104.0 Actor::RestoreActorValue (0x1406c5220) invokes Actor::HandleHealthDamage (0x1406cc3d0)
        // whenever ForceMode::DAMAGE lowers kHealth, so the floor is applied before the call. No forced animation is
        // opened: a remote death runs through Actor::Kill() from NotifyDeathStateChange, which opens it itself.
        pActor->ForceActorValue(ActorValueOwner::ForceMode::DAMAGE, ActorValueInfo::kHealth,
                                ActorNativeGuard::RemoteHealthAfterChange(cWasDead, newHealth));
        return;
    }

    pActor->ForceActorValue(ActorValueOwner::ForceMode::DAMAGE, ActorValueInfo::kHealth, newHealth);

    // Re-resolve after potentially reentrant ForceActorValue before touching Actor* or killing.
    pActor = Cast<Actor>(TESForm::GetById(cFormId));
    if (!pActor || pActor != *actorRef)
        return;

    const float health = pActor->GetActorValue(ActorValueInfo::kHealth);
    ActorExtension* pExtension = pActor->GetExtension();
    if (!pExtension || pExtension->IsRemote())
        return;

    // EVB-REV-CMB-01 F5: a received delta may have moved copies even when the owner's own health did not change (for
    // example a heal capped here), so re-arm the settled absolute.
    if (const auto cEntity = Utils::FindEntityByServerId(acMessage.Id))
    {
        if (auto* pValues = m_world.try_get<ActorValuesComponent>(*cEntity))
        {
            pValues->LastHealthChange = std::chrono::steady_clock::now();
            pValues->HealthSettled = false;
        }
    }

    // This client owns the actor: it decides death, and RunDeathStateUpdates replicates the transition.
    // Players and essential NPCs must never be force-killed by a zero-HP broadcast (#645).
    if (!ActorNativeGuard::ShouldKillRemoteOnZeroHealth(pExtension->IsPlayer(), pActor->IsEssentialEx(), pActor->IsDead(), health))
        return;

    if (bindings.GetSession() != cPreSession || (cPreGen != 0 && bindings.GetGeneration(acMessage.Id) != cPreGen))
        return;

    Lifecycle::NativeScope scope(Lifecycle::Operation::Kill, acMessage.Id, cFormId, Lifecycle::kUnknown, cPreGen);
    pActor->Kill();
}

void ActorValueService::OnActorValueChanges(const NotifyActorValueChanges& acMessage) noexcept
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
        if (key == ActorValueInfo::kDragonSouls)
            continue;
        if (key == ActorValueInfo::kHealth)
        {
            ApplyOwnerHealth(acMessage.Id, acMessage.OwnershipEpoch, pWaiting, cFormId, cGeneration, value);
            continue;
        }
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

        if (key == ActorValueInfo::kStamina || key == ActorValueInfo::kMagicka)
        {
            pActor->ForceActorValue(ActorValueOwner::ForceMode::DAMAGE, key, value);
            continue;
        }
        pActor->SetActorValue(key, value);
    }
}

int64_t ActorValueService::MsSinceLocalHealthChange(uint32_t aServerId) const noexcept
{
    const auto it = m_lastLocalHealthChange.find(aServerId);
    if (it == m_lastLocalHealthChange.end())
        return std::numeric_limits<int64_t>::max();
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - it->second).count();
}

void ActorValueService::RecordLocalHealthChange(uint32_t aServerId) noexcept
{
    m_lastLocalHealthChange[aServerId] = std::chrono::steady_clock::now();
}

void ActorValueService::ApplyOwnerHealth(
    uint32_t aServerId, uint32_t aOwnershipEpoch, WaitingFor3D* apWaiting, uint32_t aFormId, uint32_t aGeneration, float aOwnerHealth) noexcept
{
    if (!std::isfinite(aOwnerHealth))
        return;
    const int64_t cQuietMs = MsSinceLocalHealthChange(aServerId);

    if (apWaiting)
    {
        auto& avList = apWaiting->SpawnRequest.InitialActorValues.ActorValuesList;
        const auto it = avList.find(ActorValueInfo::kHealth);
        const float cCurrent = it != avList.end() ? it->second : aOwnerHealth + 2.f * ActorNativeGuard::kRemoteHealthTolerance;
        if (ActorNativeGuard::ShouldReanchorRemoteHealth(apWaiting->SpawnRequest.IsDead, cCurrent, aOwnerHealth, cQuietMs))
        {
            avList[ActorValueInfo::kHealth] = ActorNativeGuard::RemoteHealthAfterChange(false, aOwnerHealth);
            apWaiting->MarkSnapshotChanged();
        }
        return;
    }

    if (aGeneration != 0 && !m_world.GetActorBindings().IsBindingCurrent(aServerId, aOwnershipEpoch, aGeneration))
        return;
    Actor* const pActor = Cast<Actor>(TESForm::GetById(aFormId));
    if (!pActor || !pActor->GetExtension() || !pActor->GetExtension()->IsRemote())
        return;

    const float cCurrent = pActor->GetActorValue(ActorValueInfo::kHealth);
    if (!ActorNativeGuard::ShouldReanchorRemoteHealth(pActor->IsDead(), cCurrent, aOwnerHealth, cQuietMs))
        return;

    spdlog::debug("Re-anchoring remote health of {:X} from {} to owner value {}", aServerId, cCurrent, aOwnerHealth);
    // Raising health goes through the same native call; the floor keeps a living copy above zero (owner-driven death).
    pActor->ForceActorValue(ActorValueOwner::ForceMode::DAMAGE, ActorValueInfo::kHealth,
                            ActorNativeGuard::RemoteHealthAfterChange(false, aOwnerHealth));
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

bool ActorValueService::ConsumeLethalHitCredit(const uint32_t aServerId, const bool aIsDead) noexcept
{
    bool credit = false;
    if (const auto it = m_lethalHitCredit.find(aServerId); it != m_lethalHitCredit.end())
    {
        const int64_t cMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - it->second).count();
        if (aIsDead && ActorNativeGuard::ShouldCreditLocalKiller(true, cMs))
            credit = true;
        m_lethalHitCredit.erase(it);
    }
    return credit;
}

void ActorValueService::RunPendingRemoteDeaths(const double aDeltaMs) noexcept
{
    if (!m_transport.IsConnected())
        return;

    Vector<entt::entity> entities;
    auto view = m_world.view<PendingRemoteDeath>();
    entities.reserve(view.size());
    for (const entt::entity entity : view)
        entities.push_back(entity);

    auto& bindings = m_world.GetActorBindings();
    for (const entt::entity entity : entities)
    {
        if (!m_world.valid(entity))
            continue;
        auto* pPending = m_world.try_get<PendingRemoteDeath>(entity);
        if (!pPending)
            continue;

        const auto* pForm = m_world.try_get<FormIdComponent>(entity);
        const auto* pRemote = m_world.try_get<RemoteComponent>(entity);
        if (!pForm || !pRemote || m_world.all_of<LocalComponent>(entity) || m_world.all_of<WaitingFor3D>(entity) ||
            bindings.GetSession() != pPending->Session ||
            !bindings.IsBindingCurrent(pRemote->Id, pPending->OwnershipEpoch, pPending->BindingGeneration) ||
            pRemote->OwnershipEpoch != pPending->OwnershipEpoch)
        {
            m_world.remove<PendingRemoteDeath>(entity);
            continue;
        }

        Actor* pActor = Cast<Actor>(TESForm::GetById(pForm->Id));
        if (!pActor || !pActor->GetExtension()->IsRemote())
        {
            m_world.remove<PendingRemoteDeath>(entity);
            continue;
        }
        if (pPending->NativeInstanceId != 0 &&
            !ActorNativeGuard::IsSameNativeInstance(pActor->GetExtension()->GetInstanceId(), pPending->NativeInstanceId))
        {
            m_world.remove<PendingRemoteDeath>(entity);
            continue;
        }
        if (pActor->IsDead())
        {
            m_world.remove<PendingRemoteDeath>(entity);
            continue;
        }

        const bool cHas3D = pActor->GetNiNode() != nullptr;
        const bool cHasProcess = pActor->currentProcess != nullptr;
        const int8_t cProcessLevel = cHasProcess ? pActor->currentProcess->movementType : -1;
        const bool cHasMiddleProcess = cHasProcess && pActor->currentProcess->middleProcess != nullptr;
        const bool cHasReadyGraph = pActor->animationGraphHolder.IsReady();
        const bool cPendingLeveledConform =
            pActor->GetExtension()->Reconciliation != ActorExtension::ReconciliationStage::None;

        const auto cDecision = ActorNativeGuard::DecideRemoteCorpseKillReadiness(
            cHas3D, cHasProcess, cProcessLevel, cHasMiddleProcess, cHasReadyGraph, cPendingLeveledConform,
            aDeltaMs, pPending->ReadyWaitMs);
        if (cDecision == ActorNativeGuard::RemoteCorpseKillDecision::Defer)
            continue;

        if (cDecision == ActorNativeGuard::RemoteCorpseKillDecision::FallbackTimeout)
        {
            spdlog::warn(
                "Deferred remote death for {:X} (server {:X}, epoch {}) timed out after {:.0f} ms waiting for readiness "
                "(has3D={}, process={}, level={}, middle={}, graph={}); applying fallback Kill()",
                pForm->Id, pRemote->Id, pPending->OwnershipEpoch, pPending->ReadyWaitMs,
                cHas3D, cHasProcess, static_cast<int>(cProcessLevel), cHasMiddleProcess, cHasReadyGraph);
        }

        const uint32_t cServerId = pRemote->Id;
        const uint32_t cEpoch = pPending->OwnershipEpoch;
        const bool cCreditLocalKiller = ActorNativeGuard::ShouldCreditDeferredRemoteKiller(
            pPending->CreditLocalKiller, pPending->OwnershipEpoch, cEpoch);

        // Remove PendingRemoteDeath BEFORE calling native Kill() so reentrant callbacks cannot re-enter.
        m_world.remove<PendingRemoteDeath>(entity);

        Actor* pKiller = cCreditLocalKiller ? PlayerCharacter::Get() : nullptr;
        bindings.ExecuteRemoteDeathState(
            cServerId, cEpoch, true,
            [pKiller](Actor* apActor)
            {
                apActor->Kill(pKiller);
            });
    }
}

void ActorValueService::OnDeathStateChange(const NotifyDeathStateChange& acMessage) noexcept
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

    // EVB-REV-CMB-01 F3 & Astra C3: consume local killer credit once, even if death defers into WaitingFor3D or PendingRemoteDeath.
    const bool cCreditLocalKiller = ConsumeLethalHitCredit(acMessage.Id, acMessage.IsDead);

    if (WaitingFor3D* pWaiting = m_world.try_get<WaitingFor3D>(*it))
    {
        // Defer Kill()/Respawn() until 3D is loaded so 1.7.104.0 Actor::KillImpl activates Havok ragdoll.
        pWaiting->SpawnRequest.IsDead = acMessage.IsDead;
        if (acMessage.IsDead)
        {
            if (cCreditLocalKiller)
            {
                pWaiting->CreditLocalKiller = true;
                pWaiting->KillerCreditEpoch = acMessage.OwnershipEpoch;
            }
        }
        else
        {
            pWaiting->CreditLocalKiller = false;
            pWaiting->KillerCreditEpoch = 0;
            auto& values = pWaiting->SpawnRequest.InitialActorValues.ActorValuesList;
            const auto health = values.find(ActorValueInfo::kHealth);
            if (health != values.end() && health->second <= 0.f)
                values.erase(health);
        }
        pWaiting->MarkSnapshotChanged();
        return;
    }

    if (!acMessage.IsDead)
    {
        if (m_world.all_of<PendingRemoteDeath>(*it))
            m_world.remove<PendingRemoteDeath>(*it);
    }
    else if (const auto* pForm = m_world.try_get<FormIdComponent>(*it))
    {
        if (Actor* pActor = Cast<Actor>(TESForm::GetById(pForm->Id)))
        {
            const bool cInstanceMatch = pForm->NativeInstanceId == 0 ||
                ActorNativeGuard::IsSameNativeInstance(pActor->GetExtension()->GetInstanceId(), pForm->NativeInstanceId);
            if (cInstanceMatch && ActorNativeGuard::ShouldDeferRemoteDeathWithout3D(
                    true, pActor->GetExtension()->IsRemote(), pActor->IsDead(), pActor->GetNiNode() != nullptr))
            {
                auto& bindings = m_world.GetActorBindings();
                const uint32_t cGen = bindings.GetGeneration(acMessage.Id);
                const uint32_t cSession = bindings.GetSession();
                if (cGen != 0)
                {
                    auto* pExisting = m_world.try_get<PendingRemoteDeath>(*it);
                    const bool cSamePending = pExisting &&
                        pExisting->OwnershipEpoch == acMessage.OwnershipEpoch &&
                        pExisting->BindingGeneration == cGen &&
                        pExisting->Session == cSession &&
                        pExisting->NativeInstanceId == pForm->NativeInstanceId;
                    if (cSamePending)
                    {
                        pExisting->CreditLocalKiller = pExisting->CreditLocalKiller || cCreditLocalKiller;
                        return;
                    }
                    auto& pending = m_world.emplace_or_replace<PendingRemoteDeath>(*it);
                    pending.OwnershipEpoch = acMessage.OwnershipEpoch;
                    pending.BindingGeneration = cGen;
                    pending.Session = cSession;
                    pending.NativeInstanceId = pForm->NativeInstanceId;
                    pending.CreditLocalKiller = cCreditLocalKiller;
                    pending.ReadyWaitMs = 0.0;
                    spdlog::info(
                        "Deferred remote death for {:X} (server {:X}, epoch {}, gen {}) because 3D is currently unloaded (Astra C2)",
                        pForm->Id, acMessage.Id, acMessage.OwnershipEpoch, cGen);
                    return;
                }
            }
        }
    }

    Actor* pKiller = cCreditLocalKiller ? PlayerCharacter::Get() : nullptr;

    m_world.GetActorBindings().ExecuteRemoteDeathState(
        acMessage.Id, acMessage.OwnershipEpoch, acMessage.IsDead,
        [isDead = acMessage.IsDead, pKiller](Actor* apActor)
        {
            isDead ? apActor->Kill(pKiller) : apActor->Respawn();
        });
}
