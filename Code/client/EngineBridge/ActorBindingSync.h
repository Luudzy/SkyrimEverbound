#pragma once

#include <ActorBindings.h>
#include <cstdint>
#include <entt/entt.hpp>
#include <unordered_map>

namespace EngineBridge
{
/**
 * @brief Synchronizes an ActorBindings::Registry with EnTT form/local/remote component signals.
 *
 * EnTT invokes on_destroy<T> before erasing T from its storage pool, so each removal handler passes its
 * RemovedKind so SyncEntity treats the departing component as absent immediately.
 */
template <typename TFormIdComponent, typename TLocalComponent, typename TRemoteComponent>
class EcsBindingSync
{
public:
    EcsBindingSync(entt::registry& aRegistry, ActorBindings::Registry& aBindings) noexcept
        : m_bindings(aBindings)
        , m_formAdded(aRegistry.on_construct<TFormIdComponent>().template connect<&EcsBindingSync::OnChanged>(this))
        , m_formUpdated(aRegistry.on_update<TFormIdComponent>().template connect<&EcsBindingSync::OnChanged>(this))
        , m_formRemoved(aRegistry.on_destroy<TFormIdComponent>().template connect<&EcsBindingSync::OnFormRemoved>(this))
        , m_localAdded(aRegistry.on_construct<TLocalComponent>().template connect<&EcsBindingSync::OnChanged>(this))
        , m_localUpdated(aRegistry.on_update<TLocalComponent>().template connect<&EcsBindingSync::OnChanged>(this))
        , m_localRemoved(aRegistry.on_destroy<TLocalComponent>().template connect<&EcsBindingSync::OnLocalRemoved>(this))
        , m_remoteAdded(aRegistry.on_construct<TRemoteComponent>().template connect<&EcsBindingSync::OnChanged>(this))
        , m_remoteUpdated(aRegistry.on_update<TRemoteComponent>().template connect<&EcsBindingSync::OnChanged>(this))
        , m_remoteRemoved(aRegistry.on_destroy<TRemoteComponent>().template connect<&EcsBindingSync::OnRemoteRemoved>(this))
    {
    }

    void ResetSession() noexcept
    {
        m_bindings.Reconnect();
        m_entityToServerId.clear();
        m_serverIdToEntity.clear();
    }

    void SyncNow(entt::registry& aRegistry, const entt::entity aEntity) noexcept
    {
        SyncEntity(aRegistry, aEntity, RemovedKind::None);
    }

private:
    enum class RemovedKind : uint8_t
    {
        None = 0,
        FormId,
        Local,
        Remote,
    };

    void OnChanged(entt::registry& aRegistry, const entt::entity aEntity) noexcept
    {
        SyncEntity(aRegistry, aEntity, RemovedKind::None);
    }

    void OnFormRemoved(entt::registry& aRegistry, const entt::entity aEntity) noexcept
    {
        SyncEntity(aRegistry, aEntity, RemovedKind::FormId);
    }

    void OnLocalRemoved(entt::registry& aRegistry, const entt::entity aEntity) noexcept
    {
        SyncEntity(aRegistry, aEntity, RemovedKind::Local);
    }

    void OnRemoteRemoved(entt::registry& aRegistry, const entt::entity aEntity) noexcept
    {
        SyncEntity(aRegistry, aEntity, RemovedKind::Remote);
    }

    void InvalidateIfOwned(const uint32_t aServerId, const uint32_t aEntityKey) noexcept
    {
        const auto ownerIt = m_serverIdToEntity.find(aServerId);
        if (ownerIt != m_serverIdToEntity.end() && ownerIt->second == aEntityKey)
        {
            m_bindings.Invalidate(aServerId);
            m_serverIdToEntity.erase(ownerIt);
        }
    }

    void SyncEntity(entt::registry& aRegistry, const entt::entity aEntity, const RemovedKind aRemoving) noexcept
    {
        const uint32_t cEntityKey = entt::to_integral(aEntity);
        const auto* pForm = aRemoving == RemovedKind::FormId ? nullptr : aRegistry.try_get<TFormIdComponent>(aEntity);
        const auto* pLocal = aRemoving == RemovedKind::Local ? nullptr : aRegistry.try_get<TLocalComponent>(aEntity);
        const auto* pRemote = aRemoving == RemovedKind::Remote ? nullptr : aRegistry.try_get<TRemoteComponent>(aEntity);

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
                InvalidateIfOwned(priorIt->second, cEntityKey);
                m_entityToServerId.erase(priorIt);
            }
            return;
        }

        if (priorIt != m_entityToServerId.end() && priorIt->second != serverId)
            InvalidateIfOwned(priorIt->second, cEntityKey);

        const auto ownerIt = m_serverIdToEntity.find(serverId);
        if (ownerIt != m_serverIdToEntity.end() && ownerIt->second != cEntityKey)
            m_entityToServerId.erase(ownerIt->second);

        m_entityToServerId[cEntityKey] = serverId;
        m_serverIdToEntity[serverId] = cEntityKey;
        m_bindings.SyncBinding(serverId, pForm->Id, epoch);
    }

    ActorBindings::Registry& m_bindings;
    std::unordered_map<uint32_t, uint32_t> m_entityToServerId;
    std::unordered_map<uint32_t, uint32_t> m_serverIdToEntity;

    entt::scoped_connection m_formAdded;
    entt::scoped_connection m_formUpdated;
    entt::scoped_connection m_formRemoved;
    entt::scoped_connection m_localAdded;
    entt::scoped_connection m_localUpdated;
    entt::scoped_connection m_localRemoved;
    entt::scoped_connection m_remoteAdded;
    entt::scoped_connection m_remoteUpdated;
    entt::scoped_connection m_remoteRemoved;
};
} // namespace EngineBridge
