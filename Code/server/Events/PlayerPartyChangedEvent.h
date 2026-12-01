#pragma once

#include <cstdint>

struct Player;

struct PlayerPartyChangedEvent
{
    PlayerPartyChangedEvent(Player* apPlayer, uint32_t aOldPartyId, uint32_t aNewPartyId, bool aIsDisconnecting = false) noexcept
        : pPlayer(apPlayer)
        , OldPartyId(aOldPartyId)
        , NewPartyId(aNewPartyId)
        , IsDisconnecting(aIsDisconnecting)
    {
    }

    Player* pPlayer;
    uint32_t OldPartyId;
    uint32_t NewPartyId;
    bool IsDisconnecting;
};
