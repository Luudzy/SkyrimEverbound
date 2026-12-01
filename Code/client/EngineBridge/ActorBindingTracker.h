#pragma once

#include <ActorBindings.h>
#include <cstdint>
#include <functional>
#include <unordered_map>

struct World;
struct Actor;
struct ConnectedEvent;
struct DisconnectedEvent;

namespace EngineBridge
{
/**
 * @brief Synchronizes ActorBindings::Registry with client ECS bindings and gates bounded native operations.
 *
 * Pilot scope: remote death-state synchronization (ApplyDeathState / Kill / Resurrect) and LifecycleRecorder
 * binding-generation telemetry. Never retains raw Actor pointers across asynchronous boundaries.
 */
class ActorBindingTracker
{
public:
    ActorBindingTracker(World& aWorld, entt::dispatcher& aDispatcher) noexcept;
    ~ActorBindingTracker() noexcept = default;

    TP_NOCOPYMOVE(ActorBindingTracker);

    [[nodiscard]] uint32_t GetGeneration(uint32_t aServerId) const noexcept;
    [[nodiscard]] uint32_t GetSession() const noexcept { return m_registry.Session(); }

    /**
     * @brief Validates session, entity, epoch, binding generation, native reference validity, and readiness
     * before applying a remote death state transition, then revalidates the ticket after the reentrant native call.
     */
    ActorBindings::Verdict ExecuteRemoteDeathState(
        uint32_t aServerId, uint32_t aExpectedEpoch, bool aIsDead, const std::function<void(Actor*)>& acNativeOp) noexcept;

private:
    void OnSessionReset(const ConnectedEvent&) noexcept;
    void OnSessionDisconnected(const DisconnectedEvent&) noexcept;
    void OnBindingChanged(entt::registry& aRegistry, entt::entity aEntity) noexcept;
    void OnBindingRemoved(entt::registry& aRegistry, entt::entity aEntity) noexcept;
    void SyncEntity(entt::registry& aRegistry, entt::entity aEntity) noexcept;

    World& m_world;
    ActorBindings::Registry m_registry;
    std::unordered_map<uint32_t, uint32_t> m_entityToServerId;

    entt::scoped_connection m_connectedConnection;
    entt::scoped_connection m_disconnectedConnection;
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
