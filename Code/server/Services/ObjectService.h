#pragma once

#include <Events/PacketEvent.h>
#include <EnvironmentalHitPolicy.h>

#include <unordered_map>

struct World;
struct PlayerLeaveCellEvent;
struct ActivateRequest;
struct EnvironmentalHitRequest;
struct LockChangeRequest;
struct AssignObjectsRequest;
struct ScriptAnimationRequest;

/**
 * @brief Manages (interactive) objects and relays interactions with said objects.
 */
class ObjectService
{
public:
    ObjectService(World& aWorld, entt::dispatcher& aDispatcher);

private:
    void OnPlayerLeaveCellEvent(const PlayerLeaveCellEvent& acEvent) noexcept;
    void OnAssignObjectsRequest(const PacketEvent<AssignObjectsRequest>&) noexcept;
    void OnActivate(const PacketEvent<ActivateRequest>&) const noexcept;
    void OnLockChange(const PacketEvent<LockChangeRequest>&) const noexcept;
    void OnEnvironmentalHit(const PacketEvent<EnvironmentalHitRequest>&) noexcept;
    void OnScriptAnimationRequest(const PacketEvent<ScriptAnimationRequest>&) noexcept;

    World& m_world;

    // RQ/STAB-030: one budget per sender, plus one shared cooldown so that simultaneous hits by two players on the
    // same target produce a single relayed root.
    std::unordered_map<uint32_t, EnvironmentalHit::RootLimiter> m_environmentalHitSenders;
    EnvironmentalHit::RootLimiter m_environmentalHitTargets{EnvironmentalHit::kMaxBudget};

    entt::scoped_connection m_leaveCellConnection;
    entt::scoped_connection m_assignObjectConnection;
    entt::scoped_connection m_activateConnection;
    entt::scoped_connection m_lockChangeConnection;
    entt::scoped_connection m_environmentalHitConnection;
    entt::scoped_connection m_scriptAnimationConnection;
};
