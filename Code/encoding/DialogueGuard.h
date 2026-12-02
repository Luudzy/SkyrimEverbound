#pragma once

#include <cstdint>

namespace DialogueGuard
{
// Mirrors TESQuest::Type numeric values from Code/client/Games/Skyrim/Forms/TESQuest.h.
inline constexpr uint8_t kQuestTypeNone = 0;
inline constexpr uint8_t kQuestTypeMiscellaneous = 6;

// Verified Skyrim.esm commerce/barter topics (REQ-PROTAGONISTA-E-SYNC.md & Misc.bsa ShowBarterMenu PEX audit)
// that may live under faction or Civil War quests and must ALWAYS remain usable by guests.
inline constexpr uint32_t kOfferServicesTopicId = 0x0007F6BBu;
inline constexpr uint32_t kCwMerchantsVendorTopicId = 0x00024847u;
inline constexpr uint32_t kCollegeEnthirVendorTopicId = 0x0006BC28u;

enum class Decision : uint8_t
{
    Allow = 0,
    BlockStoryQuest
};

struct Context
{
    bool ProtagonistMode{false};
    bool InParty{false};
    bool IsLeader{false};
    uint32_t TopicFormId{0};
    uint32_t QuestFormId{0};
    uint8_t QuestType{kQuestTypeNone};
    bool IsNonSyncableQuest{false};
};

[[nodiscard]] inline constexpr bool IsKnownCommerceTopic(const uint32_t aTopicFormId) noexcept
{
    return aTopicFormId == kOfferServicesTopicId || aTopicFormId == kCwMerchantsVendorTopicId ||
           aTopicFormId == kCollegeEnthirVendorTopicId;
}

[[nodiscard]] inline constexpr bool IsStoryQuestType(const uint8_t aQuestType) noexcept
{
    return aQuestType != kQuestTypeNone && aQuestType != kQuestTypeMiscellaneous;
}

/**
 * @brief Classifies whether a dialogue option chosen by a client player should proceed or be blocked
 * under Protagonist Mode. Preserves solo play, leader authority, commerce/services, and ordinary guest dialogue.
 */
[[nodiscard]] inline constexpr Decision EvaluateGuestDialogue(const Context& acCtx) noexcept
{
    if (!acCtx.ProtagonistMode || !acCtx.InParty || acCtx.IsLeader)
        return Decision::Allow;

    if (IsKnownCommerceTopic(acCtx.TopicFormId))
        return Decision::Allow;

    if (acCtx.QuestFormId == 0 || acCtx.IsNonSyncableQuest)
        return Decision::Allow;

    if (!IsStoryQuestType(acCtx.QuestType))
        return Decision::Allow;

    return Decision::BlockStoryQuest;
}
} // namespace DialogueGuard
