#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>

#include <InventoryCausalOrder.h>
#include <Messages/RequestInventoryChanges.h>
#include <Messages/InventoryTransfer.h>

struct World;
struct TransportService;

struct UpdateEvent;
struct ConnectedEvent;
struct NotifyObjectInventoryChanges;
struct NotifyInventoryChanges;
struct InventoryChangeEvent;
struct InventoryTransferEvent;
struct EquipmentChangeEvent;
struct NotifyEquipmentChanges;
struct NotifyInventorySnapshot;
struct NotifyCausalInventoryCorrection;
struct NotifyInventoryTransferResult;
struct NotifyInventoryTransferObservation;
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
     * @brief Sends out paired atomic inventory transfers (ADR-0017) made by the local client.
     */
    void OnInventoryTransferEvent(const InventoryTransferEvent& acEvent) noexcept;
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
        entt::entity Entity{entt::null};
        uint32_t ServerId{};
        uint32_t OwnershipEpoch{};
        uint64_t CreatedAt{};
    };

    struct QueuedTransferData
    {
        RequestInventoryTransfer Request{};
        InventoryTransfer::SessionToken SessionToken{};
        uint32_t SourceFormId{};
        uint32_t DestFormId{};
        uint32_t CapturedQuantity{};
        bool IsWithdraw{};
        QueuedInventoryBinding SharedBinding{};
        uint64_t SharedNativeInstanceId{};
    };

    struct QueuedInventoryItem
    {
        bool IsTransfer{false};
        RequestInventoryChanges Change{};
        QueuedTransferData Transfer{};
    };

    struct ActiveTransferState
    {
        enum class Phase
        {
            AwaitingResult,
            AwaitingReceiptAdmission
        };

        Phase CurrentPhase{Phase::AwaitingResult};
        QueuedInventoryBinding PlayerBinding{};
        QueuedTransferData Data{};
        InventoryTransferApplied Receipt{};
        std::chrono::steady_clock::time_point NextRetryAt{};
        uint8_t ResendCount{0};
    };

    struct PendingRecoveryState
    {
        InventoryTransfer::SessionToken OriginalSession{};
        RequestInventoryTransfer OriginalRequest{};
        uint32_t CapturedQuantity{};
        bool IsWithdraw{};
        uint64_t ReservedSyncOperationId{};
        std::chrono::steady_clock::time_point NextRetryAt{};
        uint8_t Attempts{0};
    };

    struct RetainedObservation
    {
        InventoryTransfer::Endpoint Binding{};
        Inventory::Entry Stack{};
        InventoryTransfer::StackState State{};
    };

    // ADR17-F1: After reconnect, CharacterService::OnConnected already uploaded the pre-compensation
    // local player inventory to the new server session. Any non-zero player delta applied by
    // cross-session recovery must also be sent to the new server session in OperationId order.
    struct PendingNewSessionPlayerSync
    {
        Inventory::Entry Stack{};
        int32_t Delta{};
        uint64_t OperationId{};
    };

    using InventoryOutbox = InventoryCausalOrder::OrderedOutbox<QueuedInventoryItem, QueuedInventoryBinding>;

    InventoryBindingState* ResolveQueuedBinding(const QueuedInventoryBinding& acQueued) noexcept;
    bool HasPendingLocalMutationForEndpoint(uint32_t aServerId, uint32_t aOwnershipEpoch, uint32_t aFormId) const noexcept;
    int64_t ComputePendingSharedDelta(uint32_t aSharedFormId, const Inventory::Entry& acStack) const noexcept;
    void ReconcileSharedEndpoint(uint32_t aServerId, uint32_t aOwnershipEpoch, const Inventory::Entry& acStack,
                                 const InventoryTransfer::StackState& acAuthoritative,
                                 const QueuedInventoryBinding* apExpectedBinding, uint64_t aExpectedNativeInstanceId) noexcept;
    void ApplyPlayerDeltaCompensation(const Inventory::Entry& acStack, int32_t aDelta) noexcept;
    void QueueNewSessionPlayerSync(const Inventory::Entry& acStack, int32_t aDelta, uint64_t aReservedOperationId) noexcept;
    void ReverseLocalSharedEndpointDelta(const QueuedTransferData& acData) noexcept;
    void RetainObservation(const InventoryTransfer::Endpoint& acBinding, const Inventory::Entry& acStack,
                           const InventoryTransfer::StackState& acState) noexcept;
    void DrainRetainedObservations() noexcept;
    void FlushInventoryOutbox() noexcept;
    void OnConnected(const ConnectedEvent&) noexcept;
    void OnDisconnected(const DisconnectedEvent&) noexcept;
    void OnInventorySnapshot(const NotifyInventorySnapshot& acMessage) noexcept;
    void OnCausalInventoryCorrection(const NotifyCausalInventoryCorrection& acMessage) noexcept;
    void OnNotifyInventoryTransferResult(const NotifyInventoryTransferResult& acMessage) noexcept;
    void OnNotifyInventoryTransferObservation(const NotifyInventoryTransferObservation& acMessage) noexcept;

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
    entt::scoped_connection m_transferResultConnection;
    entt::scoped_connection m_transferObservationConnection;
    entt::scoped_connection m_updateConnection;
    entt::scoped_connection m_inventoryConnection;
    entt::scoped_connection m_inventoryTransferConnection;
    entt::scoped_connection m_equipmentConnection;
    entt::scoped_connection m_inventoryChangeConnection;
    entt::scoped_connection m_equipmentChangeConnection;
    entt::scoped_connection m_connectedConnection;
    entt::scoped_connection m_disconnectedConnection;
    InventoryOutbox m_inventoryOutbox;
    std::optional<ActiveTransferState> m_activeTransfer;
    std::optional<PendingRecoveryState> m_pendingRecoveryTransfer;
    std::deque<PendingNewSessionPlayerSync> m_pendingNewSessionPlayerSync;
    std::deque<RetainedObservation> m_retainedObservations;
};
