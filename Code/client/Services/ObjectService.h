#pragma once

#include <Events/EventDispatcher.h>
#include <Games/Events.h>
#include <EnvironmentalHitPolicy.h>

#include <atomic>


struct ServerTimeSettings;
struct DisconnectedEvent;
struct World;
struct ActivateEvent;
struct TransportService;
struct NotifyActivate;
struct LockChangeEvent;
struct NotifyLockChange;
struct CellChangeEvent;
struct ScriptAnimationEvent;
struct AssignObjectsResponse;
struct NotifyScriptAnimation;
struct NotifyEnvironmentalHit;

/**
 * @brief Handles objects in the environment.
 */
class ObjectService final : public BSTEventSink<TESActivateEvent>, public BSTEventSink<TESHitEvent>, public BSTEventSink<TESDestructionStageChangedEvent>
{
public:
    ObjectService(World&, entt::dispatcher&, TransportService&);

private:
    void OnDisconnected(const DisconnectedEvent&) noexcept;
    void OnCellChange(const CellChangeEvent&) noexcept;
    void OnAssignObjectsResponse(const AssignObjectsResponse&) noexcept;
    void OnActivate(const ActivateEvent&) noexcept;
    void OnActivateNotify(const NotifyActivate&) noexcept;
    void OnLockChange(const LockChangeEvent&) noexcept;
    void OnLockChangeNotify(const NotifyLockChange&) noexcept;
    void OnScriptAnimationEvent(const ScriptAnimationEvent&) noexcept;
    void OnNotifyScriptAnimation(const NotifyScriptAnimation&) noexcept;

    BSTEventResult OnEvent(const TESActivateEvent*, const EventDispatcher<TESActivateEvent>*) override;

    // RQ/STAB-030. The native hit dispatcher calls this on whichever engine thread landed the hit, while it holds the
    // dispatcher; it only copies scalars and queues the decision onto the main thread.
    BSTEventResult OnEvent(const TESHitEvent*, const EventDispatcher<TESHitEvent>*) override;
    BSTEventResult OnEvent(const TESDestructionStageChangedEvent*, const EventDispatcher<TESDestructionStageChangedEvent>*) override;

    // Main thread. A hit is parked until the target is seen to change destruction stage, which proves that it is a
    // destructible that reacts to the hit; only then is the root reported.
    struct PendingRoot
    {
        uint32_t Attacker{};
        uint32_t Source{};
        uint32_t Projectile{};
        uint8_t Flags{};
    };
    void OnEnvironmentalHit(uint32_t aTargetId, uint32_t aAttackerId, uint32_t aSourceId, uint32_t aProjectileId, uint8_t aFlags, uint64_t aHitMs) noexcept;
    void OnDestructionStage(uint32_t aReferenceId, uint64_t aStageMs) noexcept;

public:
    // Called by World before it shuts its runner down. The engine keeps the hit and stage sinks registered (the native
    // removal routine is not verified for 1.7.104.0), so from here on they ignore every event instead of reaching a runner
    // that is being destroyed. Idempotent.
    void DetachEngineSinks() noexcept { m_engineSinksDetached.store(true, std::memory_order_release); }

private:
    void ReportEnvironmentalHit(uint32_t aTargetId, const PendingRoot& acRoot) noexcept;
    void OnEnvironmentalHitNotify(const NotifyEnvironmentalHit&) noexcept;

    entt::entity CreateObjectEntity(const uint32_t acFormId, const uint32_t acServerId, const bool aIsContainer) noexcept;

    World& m_world;
    TransportService& m_transport;

    entt::scoped_connection m_disconnectedConnection;
    entt::scoped_connection m_cellChangeConnection;
    entt::scoped_connection m_onActivateConnection;
    entt::scoped_connection m_activateConnection;
    entt::scoped_connection m_lockChangeConnection;
    entt::scoped_connection m_lockChangeNotifyConnection;
    entt::scoped_connection m_assignObjectConnection;
    entt::scoped_connection m_scriptAnimationConnection;
    entt::scoped_connection m_scriptAnimationNotifyConnection;
    entt::scoped_connection m_environmentalHitNotifyConnection;

    EnvironmentalHit::RootLimiter m_environmentalHitLimiter;
    // Targets that took a native hit (short settle window) and targets this client already replayed onto (retransmissions).
    std::atomic<bool> m_engineSinksDetached{false};
    EnvironmentalHit::RecentTargets m_nativeHits;
    EnvironmentalHit::RecentTargets m_replayedTargets;
    EnvironmentalHit::PendingRootTable<PendingRoot> m_pendingRoots;
};
