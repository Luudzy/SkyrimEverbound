#include "Player.h"
#include <GameServer.h>

#include <ChatSanitize.h>

static uint32_t GenerateId()
{
    // NOTE(Vince): Start counting like a MAD man at 1, so we can pass this value to lua without
    // having to add 1 to it
    static constinit std::atomic<uint32_t> s_counter{1};
    return s_counter.fetch_add(1);
}

Player::Player(ConnectionId_t aConnectionId)
    : m_id(GenerateId())
    , m_connectionId(aConnectionId)
{
}

Player::Player(Player&& aRhs) noexcept
    : m_id{std::exchange(aRhs.m_id, 0)}
    , m_connectionId{std::exchange(aRhs.m_connectionId, 0)}
    , m_character{std::exchange(aRhs.m_character, std::nullopt)}
    , m_mods{std::exchange(aRhs.m_mods, {})}
    , m_modIds{std::exchange(aRhs.m_modIds, {})}
    , m_discordId{std::exchange(aRhs.m_discordId, 0)}
    , m_endpoint{std::exchange(aRhs.m_endpoint, {})}
    , m_username{std::exchange(aRhs.m_username, {})}
    , m_party{std::exchange(aRhs.m_party, {})}
    , m_questLog{std::exchange(aRhs.m_questLog, {})}
    , m_cell{std::exchange(aRhs.m_cell, {})}
    , m_capabilities{std::exchange(aRhs.m_capabilities, 0)}
    , m_lastInventoryOperation{std::exchange(aRhs.m_lastInventoryOperation, 0)}
    , m_inventoryTransfers{std::move(aRhs.m_inventoryTransfers)}
    , m_pendingInventoryCorrections{std::move(aRhs.m_pendingInventoryCorrections)}
    , m_nextInventorySnapshotRequest{std::exchange(aRhs.m_nextInventorySnapshotRequest, {})}
    , m_nextPlayerRespawn{std::exchange(aRhs.m_nextPlayerRespawn, {})}
    , m_recentOperationOrder{std::move(aRhs.m_recentOperationOrder)}
    , m_recentOperationSet{std::move(aRhs.m_recentOperationSet)}
{
}

bool Player::TryConsumeInventorySnapshotBudget() noexcept
{
    const auto now = std::chrono::steady_clock::now();
    if (now < m_nextInventorySnapshotRequest)
        return false;

    m_nextInventorySnapshotRequest = now + std::chrono::seconds(1);
    return true;
}

bool Player::TryConsumePlayerRespawnCooldown() noexcept
{
    const auto now = std::chrono::steady_clock::now();
    if (now < m_nextPlayerRespawn)
        return false;

    m_nextPlayerRespawn = now + std::chrono::seconds(4);
    return true;
}

CellIdComponent& Player::GetCellComponent() noexcept
{
    return m_cell;
}

const CellIdComponent& Player::GetCellComponent() const noexcept
{
    return m_cell;
}

QuestLogComponent& Player::GetQuestLogComponent() noexcept
{
    return m_questLog;
}

const QuestLogComponent& Player::GetQuestLogComponent() const noexcept
{
    return m_questLog;
}

void Player::SetDiscordId(uint64_t aDiscordId) noexcept
{
    m_discordId = aDiscordId;
}

void Player::SetEndpoint(String aEndpoint) noexcept
{
    m_endpoint = std::move(aEndpoint);
}

void Player::SetUsername(String aUsername) noexcept
{
    // Every path that names a player (authentication, Lua SetUsername) goes through here, so the relayed name is bounded
    // once for chat, NotifyPlayerJoined, NotifyPlayerLeft and party lists (EVB-REV-NET0304-01 F1).
    const size_t cLength = Chat::Utf8PrefixLength({aUsername.data(), aUsername.size()}, Chat::kMaxPlayerNameBytes);
    if (cLength < aUsername.size())
    {
        spdlog::warn("Truncated the {} byte username of player {} to {} bytes", aUsername.size(), m_id, cLength);
        aUsername.resize(cLength);
    }

    m_username = std::move(aUsername);
}

void Player::SetMods(Vector<String> aMods) noexcept
{
    m_mods = std::move(aMods);
}

void Player::SetModIds(Vector<uint16_t> aModIds) noexcept
{
    m_modIds = std::move(aModIds);
}

void Player::SetCharacter(entt::entity aCharacter) noexcept
{
    m_character = aCharacter;
}

void Player::SetStringCacheId(uint32_t aStringCacheId) noexcept
{
    m_stringCacheId = aStringCacheId;
}

void Player::SetLevel(uint16_t aLevel) noexcept
{
    m_level = aLevel;
}

void Player::SetCellComponent(const CellIdComponent& aCellComponent) noexcept
{
    m_cell = aCellComponent;
}

bool Player::Send(const ServerMessage& acServerMessage, const TiltedPhoques::EPacketFlags aPacketFlags) const
{
    return GameServer::Get()->Send(GetConnectionId(), acServerMessage, aPacketFlags);
}
