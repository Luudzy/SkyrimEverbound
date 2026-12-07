#pragma once

#include <chrono>
#include <cstdint>

#include <InventoryCausalOrder.h>
#include <Messages/RequestInventoryChanges.h>

struct World;
struct TransportService;

struct UpdateEvent;
struct NotifyObjectInventoryChanges;
struct NotifyInventoryChanges;
struct InventoryChangeEvent;
struct EquipmentChangeEvent;
struct NotifyEquipmentChanges;
struct NotifyInventorySnapshot;
struct NotifyCausalInventoryCorrection;
struct DisconnectedEvent;
struct InventoryBindingState;

/**
 * @brief Manages inventories of actors and containers.
 *
 * The initial contents of actor inventories are synced through spawn messages through CharacterService
 * @see CharacterService
 * The initial contents of container inventories are synced through the ObjectService
 * @see ObjectService
 * The InventoryService manages any changes to both the current equipment of actors,
 * and the contents of both actor and object inventories.
 */
struct InventoryService
{
    InventoryService(World& aWorld, entt::dispatcher& aDispatcher, TransportService& aTransport) noexcept;
    ~InventoryService() noexcept = default;

    TP_NOCOPYMOVE(InventoryService);

    /**
     * @brief Check weapon state.
     * @see RunWeaponStateUpdates
     */
    void OnUpdate(const UpdateEvent& acUpdateEvent) noexcept;
    /**
     * @brief Sends out inventory changes made by the local client.
     */
    void OnInventoryChangeEvent(const InventoryChangeEvent& acEvent) noexcept;
    /**
     * @brief Sends out equipment changes made by the local client.
     */
    void OnEquipmentChangeEvent(const EquipmentChangeEvent& acEvent) noexcept;

    /**
     * @brief Applies inventory changes sent by the server.
     */
    void OnNotifyInventoryChanges(const NotifyInventoryChanges& acMessage) noexcept;
    /**
     * @brief Applies equipment changes sent by the server.
     */
    void OnNotifyEquipmentChanges(const NotifyEquipmentChanges& acMessage) noexcept;

private:
    /**
     * Checks whether local actors their weapon draw states have changed,
     * and if so, send the new states to the server.
     */
    void RunWeaponStateUpdates() noexcept;
    void RunEquipmentRecovery() noexcept;
    void ReportFenceStats() noexcept;

    // Identifies the binding a queued request was made for; a recreated binding has a newer CreatedAt.
    struct QueuedInventoryBinding
    {
        entt::entity Entity;
        uint32_t ServerId;
        uint32_t OwnershipEpoch;
        uint64_t CreatedAt;
    };
    using InventoryOutbox = InventoryCausalOrder::OrderedOutbox<RequestInventoryChanges, QueuedInventoryBinding>;

    InventoryBindingState* ResolveQueuedBinding(const QueuedInventoryBinding& acQueued) noexcept;
    bool TrySendInventoryChange(const RequestInventoryChanges& acRequest) noexcept;
    void FlushInventoryOutbox() noexcept;
    void OnDisconnected(const DisconnectedEvent&) noexcept;
    void OnInventorySnapshot(const NotifyInventorySnapshot& acMessage) noexcept;
    void OnCausalInventoryCorrection(const NotifyCausalInventoryCorrection& acMessage) noexcept;

    World& m_world;
    entt::dispatcher& m_dispatcher;
    TransportService& m_transport;

    uint32_t m_nextRecoveryCookie{1};
    uint64_t m_reportedFenceTimeouts{};
    uint64_t m_reportedFenceHolds{};
    uint64_t m_reportedFenceWaits{};
    std::chrono::steady_clock::time_point m_nextFenceReport{};
    std::chrono::steady_clock::time_point m_nextFenceSummary{};
    std::chrono::steady_clock::time_point m_nextRecoveryRequest{};
    entt::scoped_connection m_snapshotConnection;
    entt::scoped_connection m_causalCorrectionConnection;
    entt::scoped_connection m_updateConnection;
    entt::scoped_connection m_inventoryConnection;
    entt::scoped_connection m_equipmentConnection;
    entt::scoped_connection m_inventoryChangeConnection;
    entt::scoped_connection m_equipmentChangeConnection;
    entt::scoped_connection m_disconnectedConnection;
    InventoryOutbox m_inventoryOutbox;
    uint64_t m_unrepresentableOperation{};
};
