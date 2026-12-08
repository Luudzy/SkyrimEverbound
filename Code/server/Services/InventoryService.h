#pragma once

#include <Events/PacketEvent.h>
#include <Game/InventoryTransferSession.h>

struct World;
struct UpdateEvent;
struct PlayerLeaveEvent;
struct RequestObjectInventoryChanges;
struct RequestInventoryChanges;
struct RequestInventoryTransfer;
struct RequestInventoryTransferRecovery;
struct InventoryTransferApplied;
struct RequestInventorySnapshot;
struct RequestEquipmentChanges;
struct DrawWeaponRequest;
struct InventoryCorrectionApplied;
struct PlayerLeaveCellEvent;

/**
 * @brief Relays inventory/equipment changes and updates the server side state.
 */
class InventoryService
{
public:
    InventoryService(World& aWorld, entt::dispatcher& aDispatcher);

    /**
     * @brief Relays inventory changes to other clients and updates server side inventories.
     */
    void OnInventoryChanges(const PacketEvent<RequestInventoryChanges>& acMessage) noexcept;
    /**
     * @brief Relays equipment changes to other clients and updates server side equipment.
     */
    void OnEquipmentChanges(const PacketEvent<RequestEquipmentChanges>& acMessage) noexcept;
    /**
     * @brief Relays weapon draw changes to other clients and updates server side weapon draw state.
     */
    void OnWeaponDrawnRequest(const PacketEvent<DrawWeaponRequest>& acMessage) noexcept;

private:
    void OnInventoryTransfer(const PacketEvent<RequestInventoryTransfer>& acEvent) noexcept;
    void OnInventoryTransferRecovery(const PacketEvent<RequestInventoryTransferRecovery>& acEvent) noexcept;
    void OnInventoryTransferApplied(const PacketEvent<InventoryTransferApplied>& acEvent) noexcept;
    void OnInventorySnapshotRequest(const PacketEvent<RequestInventorySnapshot>& acEvent) noexcept;
    void OnPlayerLeave(const PlayerLeaveEvent& acEvent) noexcept;

    void OnUpdate(const UpdateEvent&) noexcept;
    void OnCorrectionApplied(const PacketEvent<InventoryCorrectionApplied>& acEvent) noexcept;

    World& m_world;
    InventoryTransferArchive m_transferArchive;
    entt::scoped_connection m_updateConnection;
    entt::scoped_connection m_playerLeaveConnection;
    entt::scoped_connection m_correctionAppliedConnection;

    entt::scoped_connection m_inventorySnapshotConnection;

    entt::scoped_connection m_inventoryChangeConnection;
    entt::scoped_connection m_inventoryTransferConnection;
    entt::scoped_connection m_inventoryTransferRecoveryConnection;
    entt::scoped_connection m_inventoryTransferAppliedConnection;
    entt::scoped_connection m_equipmentChangeConnection;
    entt::scoped_connection m_drawWeaponConnection;
};
