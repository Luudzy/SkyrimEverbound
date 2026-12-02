#include "MenuTopicManager.h"

#include <Events/PlayerDialogueEvent.h>
#include <TESObjectREFR.h>
#include <DialogueGuard.h>
#include <Forms/TESQuest.h>
#include <Services/QuestService.h>
#include <cstdlib>

namespace
{
bool IsProtagonistDialogueBlockEnabled() noexcept
{
    static const bool s_enabled = []() noexcept
    {
        char buf[8]{};
        const DWORD len = GetEnvironmentVariableA("TP_PROTAGONIST_DIALOGUE_BLOCK", buf, static_cast<DWORD>(sizeof(buf)));
        return len == 1 && buf[0] == '1';
    }();
    return s_enabled;
}
} // namespace

TP_THIS_FUNCTION(TPlayDialogueOption, bool, MenuTopicManager, int32_t aIndex);
static TPlayDialogueOption* RealPlayDialogueOption = nullptr;

MenuTopicManager* MenuTopicManager::Get() noexcept
{
    POINTER_SKYRIMSE(MenuTopicManager*, s_singleton, 401099);
    return *s_singleton.Get();
}

bool MenuTopicManager::IsPlayerDialogueSpeaker(const TESObjectREFR* apSpeaker) noexcept
{
    if (!apSpeaker)
        return false;

    const auto* pManager = Get();
    // lastSpeaker survives menu closure; using it here would also capture
    // subsequent ambient speech from a remotely owned NPC.
    return pManager && pManager->IsCurrentSpeaker(apSpeaker->GetHandle());
}

bool TP_MAKE_THISCALL(HookPlayDialogueOption, MenuTopicManager, int32_t aIndex)
{
    if (apThis->pOptions && aIndex >= 0)
    {
        const auto* pEntry = &apThis->pOptions->entry;
#ifndef TP_SKYRIM_1_6_1170
        // 1.7.104 PlayDialogueOption skips the head before indexing in this mode.
        if (apThis->skipFirstOption)
            pEntry = pEntry->next;
#endif
        for (int32_t i = 0; pEntry && i < aIndex; ++i)
            pEntry = pEntry->next;

        if (pEntry && pEntry->data && pEntry->data->text)
        {
            const auto* pOption = pEntry->data;
            PlayerDialogueEvent event(pOption->text, aIndex, apThis->speaker.handle.iBits);
#ifndef TP_SKYRIM_1_6_1170
            if (pOption->pTopic && Cast<TESTopic>(pOption->pTopic))
                event.TopicId = pOption->pTopic->formID;
            if (pOption->pTopicInfo && Cast<TESTopicInfo>(pOption->pTopicInfo))
                event.TopicInfoId = pOption->pTopicInfo->formID;
            if (auto* pQuest = pOption->pOwnerQuest ? Cast<TESQuest>(pOption->pOwnerQuest) : nullptr)
            {
                event.QuestId = pQuest->formID;
                event.QuestType = static_cast<uint8_t>(pQuest->type);
                event.IsNonSyncableQuest = QuestService::IsNonSyncableQuest(pQuest);
            }
#endif
            auto& world = World::Get();
            const auto& party = world.GetPartyService();
            const DialogueGuard::Context guardCtx{
                world.GetTransport().IsConnected() && world.GetServerSettings().ProtagonistMode,
                party.IsInParty(),
                party.IsLeader(),
                event.TopicId,
                event.QuestId,
                event.QuestType,
                event.IsNonSyncableQuest,
            };
            const bool cWouldBlock = DialogueGuard::EvaluateGuestDialogue(guardCtx) == DialogueGuard::Decision::BlockStoryQuest;
            const bool cEnforceBlock = cWouldBlock && IsProtagonistDialogueBlockEnabled();
            event.Blocked = cEnforceBlock;

            world.GetRunner().Trigger(std::move(event));

            if (cEnforceBlock)
            {
                // Verified 1.7.104.0 abort boundary (EVB-ENG-07): ID 51509 ignores ID 35269's return value and
                // invokes ID 35283 immediately. Clearing pSelectedOption (+0x18) forces ID 35283 onto its clean
                // early-exit path without re-executing a previous topic selection or closing the dialogue menu.
                apThis->pSelectedOption = nullptr;
                return false;
            }
        }
    }

    return TiltedPhoques::ThisCall(RealPlayDialogueOption, apThis, aIndex);
}

static TiltedPhoques::Initializer s_menuTopicHooks(
    []()
    {
        POINTER_SKYRIMSE(TPlayDialogueOption, s_playDialogueOption, 35269);

        RealPlayDialogueOption = s_playDialogueOption.Get();

        TP_HOOK(&RealPlayDialogueOption, HookPlayDialogueOption);
    });
