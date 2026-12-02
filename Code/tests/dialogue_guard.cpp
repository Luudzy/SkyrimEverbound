// Deterministic tests for Protagonist Mode guest dialogue commit policy (EVB-ENG-07).
#include <catch2/catch.hpp>

#include <DialogueGuard.h>

using namespace DialogueGuard;

TEST_CASE("DialogueGuard allows solo players, party leaders, and Protagonist Mode disabled", "[dialogue.guard]")
{
    Context ctx{};
    ctx.TopicFormId = 0x00012345u;
    ctx.QuestFormId = 0x0002610Cu; // MQ104
    ctx.QuestType = 1;             // MainQuest

    // Protagonist Mode off -> allow
    ctx.ProtagonistMode = false;
    ctx.InParty = true;
    ctx.IsLeader = false;
    CHECK(EvaluateGuestDialogue(ctx) == Decision::Allow);

    // Solo player -> allow even if Protagonist Mode is enabled on server
    ctx.ProtagonistMode = true;
    ctx.InParty = false;
    ctx.IsLeader = false;
    CHECK(EvaluateGuestDialogue(ctx) == Decision::Allow);

    // Party leader (protagonist) -> always allow
    ctx.InParty = true;
    ctx.IsLeader = true;
    CHECK(EvaluateGuestDialogue(ctx) == Decision::Allow);
}

TEST_CASE("DialogueGuard preserves guest commerce, services, misc/generic dialogue, and non-syncable quests", "[dialogue.guard]")
{
    Context ctx{};
    ctx.ProtagonistMode = true;
    ctx.InParty = true;
    ctx.IsLeader = false;

    // Generic / None quest dialogue (rumors, greetings, merchants, innkeepers, trainers) -> allow
    ctx.QuestFormId = 0x00013EB3u;
    ctx.QuestType = kQuestTypeNone;
    CHECK(EvaluateGuestDialogue(ctx) == Decision::Allow);

    // Miscellaneous quest dialogue -> allow
    ctx.QuestType = kQuestTypeMiscellaneous;
    CHECK(EvaluateGuestDialogue(ctx) == Decision::Allow);

    // Non-syncable quest -> allow
    ctx.QuestType = 8; // SideQuest
    ctx.IsNonSyncableQuest = true;
    CHECK(EvaluateGuestDialogue(ctx) == Decision::Allow);

    // Known commerce/barter topics nested inside faction or Civil War quests -> ALWAYS allow
    ctx.IsNonSyncableQuest = false;
    ctx.QuestType = 9; // CivilWar
    ctx.TopicFormId = kCwMerchantsVendorTopicId;
    CHECK(EvaluateGuestDialogue(ctx) == Decision::Allow);

    ctx.QuestType = 2; // MagesGuild
    ctx.TopicFormId = kCollegeEnthirVendorTopicId;
    CHECK(EvaluateGuestDialogue(ctx) == Decision::Allow);

    ctx.QuestType = 1; // MainQuest
    ctx.TopicFormId = kOfferServicesTopicId;
    CHECK(EvaluateGuestDialogue(ctx) == Decision::Allow);
}

TEST_CASE("DialogueGuard blocks in-party guest story/faction/DLC quest dialogue under Protagonist Mode", "[dialogue.guard]")
{
    Context ctx{};
    ctx.ProtagonistMode = true;
    ctx.InParty = true;
    ctx.IsLeader = false;
    ctx.TopicFormId = 0x00055555u;
    ctx.QuestFormId = 0x0002610Cu;

    for (uint8_t storyType : {uint8_t(1), uint8_t(2), uint8_t(3), uint8_t(4), uint8_t(5), uint8_t(7), uint8_t(8), uint8_t(9), uint8_t(10), uint8_t(11)})
    {
        ctx.QuestType = storyType;
        CHECK(EvaluateGuestDialogue(ctx) == Decision::BlockStoryQuest);
    }

    // No owning quest -> allow
    ctx.QuestFormId = 0;
    ctx.QuestType = 1;
    CHECK(EvaluateGuestDialogue(ctx) == Decision::Allow);
}
