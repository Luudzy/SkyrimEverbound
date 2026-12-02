#pragma once

#include "ActorBindingSync.h"
#include <ActorBindings.h>
#include <LifecycleRecorder.h>
#include <Components/FormIdComponent.h>
#include <Components/LocalComponent.h>
#include <Components/RemoteComponent.h>
#include <cstdint>
#include <functional>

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

    /**
     * @brief Validates session, entity, optional expected epoch (when non-zero), binding generation, fresh native
     * Actor* resolution, and operation readiness before invoking a bounded remote native operation, then revalidates
     * the ticket after the potentially reentrant call.
     */
    ActorBindings::Verdict ExecuteRemoteOperation(
        uint32_t aServerId, uint32_t aExpectedEpoch, ActorBindings::Operation aBindingOp, Lifecycle::Operation aLifeOp,
        const std::function<void(Actor*)>& acNativeOp) noexcept;

    /**
     * @brief Validates both rider and mount bindings, native readiness (EVB-ENG-06 CheckRemoteMountReadiness),
     * and fresh Actor* references before invoking a remote mount package, then revalidates both tickets post-call.
     */
    ActorBindings::Verdict ExecuteRemoteMount(
        uint32_t aRiderServerId, uint32_t aMountServerId,
        const std::function<void(Actor*, Actor*)>& acNativeOp) noexcept;

    /**
     * @brief Returns true when aServerId is still bound with the given binding generation and epoch.
     */
    [[nodiscard]] bool IsBindingCurrent(uint32_t aServerId, uint32_t aExpectedEpoch, uint32_t aGeneration) const noexcept;

private:
    void OnSessionReset(const ConnectedEvent&) noexcept;
    void OnSessionDisconnected(const DisconnectedEvent&) noexcept;

    World& m_world;
    ActorBindings::Registry m_registry;
    EcsBindingSync<FormIdComponent, LocalComponent, RemoteComponent> m_sync;

    entt::scoped_connection m_connectedConnection;
    entt::scoped_connection m_disconnectedConnection;
};
} // namespace EngineBridge
