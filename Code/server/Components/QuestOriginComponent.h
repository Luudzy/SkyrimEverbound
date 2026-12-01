#pragma once

#ifndef TP_INTERNAL_COMPONENTS_GUARD
#error Include Components.h instead
#endif

#include <Structs/GameId.h>

/**
 * Canonical quest identity of a quest-created actor (QER pilot): (quest, alias, quest instance) plus the creation
 * generation. Separate from the server entity id, the local FormID, the simulation owner and narrative authority.
 */
struct QuestOriginComponent
{
    QuestOriginComponent(const GameId& aQuestId, uint32_t aAliasId, uint32_t aInstance, uint32_t aGeneration, uint32_t aRegistrantId = 0, uint32_t aRegistrantLocalRef = 0)
        : QuestId(aQuestId)
        , AliasId(aAliasId)
        , Instance(aInstance)
        , Generation(aGeneration)
        , RegistrantId(aRegistrantId)
        , RegistrantLocalRef(aRegistrantLocalRef)
    {
    }

    GameId QuestId;
    uint32_t AliasId;
    uint32_t Instance;   // quest execution instance (bumped when the quest is started or stopped)
    uint32_t Generation; // creation generation within an instance (bumped when a dead alias actor is legitimately respawned)
    uint32_t RegistrantId;       // player that registered this generation's local actor (0 = unknown)
    uint32_t RegistrantLocalRef; // that player's local reference id, only meaningful together with RegistrantId
    uint32_t PartyId = 0xFFFFFFFFu; // fixed at creation; kNoParty means the registrant session runs it solo
    bool Retired = false;          // a replacement holds the alias; this actor retains its original scope
};
