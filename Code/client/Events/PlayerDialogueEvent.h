#pragma once

struct PlayerDialogueEvent
{
    PlayerDialogueEvent(String aText, int32_t aIndex, uint32_t aSpeakerHandle)
        : Text(std::move(aText)), Index(aIndex), SpeakerHandle(aSpeakerHandle)
    {
    }

    String Text;
    int32_t Index;
    uint32_t SpeakerHandle;
    uint32_t TopicId{};
    uint32_t TopicInfoId{};
    uint32_t QuestId{};
    uint8_t QuestType{};
    bool IsNonSyncableQuest{false};
    bool Blocked{false};
};
