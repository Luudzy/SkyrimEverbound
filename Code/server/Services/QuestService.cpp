#include <GameServer.h>
#include <Components.h>

#include <World.h>
#include <Services/QuestService.h>

#include <Messages/RequestQuestUpdate.h>
#include <Messages/NotifyQuestUpdate.h>

#include <QuestEntityRegistry.h>
#include <Setting.h>
namespace
{
Console::Setting bEnableMiscQuestSync{"Gameplay:bEnableMiscQuestSync", "(Experimental) Syncs miscellaneous quests when possible", false};
Console::Setting bProtagonistMode{
    "Gameplay:bProtagonistMode", "Required in Everbound. Only the party leader can progress shared quests.",
    true, Console::SettingsFlags::kLocked};

}

bool QuestService::IsProtagonistModeEnabled() noexcept
{
    return bProtagonistMode;
}

QuestService::QuestService(World& aWorld, entt::dispatcher& aDispatcher)
    : m_world(aWorld)
{
    if (!bProtagonistMode)
    {
        // INI and command-line settings are loaded before the service exists.
        bProtagonistMode.StoreValue(bProtagonistMode, true);
        spdlog::warn("Protagonist mode is required; ignoring the disabled startup setting.");
    }
    m_questUpdateConnection = aDispatcher.sink<PacketEvent<RequestQuestUpdate>>().connect<&QuestService::OnQuestChanges>(this);
}

uint32_t QuestService::GetMq104Instance(const Player& acPlayer) const noexcept
{
    const auto& partyId = acPlayer.GetParty().JoinedPartyId;
    if (partyId)
    {
        if (const auto* pParty = m_world.GetPartyService().GetById(*partyId))
            return pParty->Mq104Run.GetCurrentOrPendingInstance();
    }

    return acPlayer.GetQuestLogComponent().SoloMq104Run.GetCurrentOrPendingInstance();
}

void QuestService::OnQuestChanges(const PacketEvent<RequestQuestUpdate>& acMessage) noexcept
{
    const auto& message = acMessage.Packet;

    auto* pPlayer = acMessage.pPlayer;

    // Protagonist mode: a guest in a party cannot advance the story on their own. The update is dropped before it
    // touches the quest log or reaches the party. Leaders and players outside a party can progress normally.
    if (m_world.GetPartyService().IsPlayerInParty(pPlayer) && !m_world.GetPartyService().IsPlayerLeader(pPlayer))
    {
        spdlog::info("Protagonist mode: ignored quest update from guest player {}, quest: {:X} status: {} stage: {}", pPlayer->GetId(), message.Id.LogFormat(), message.Status, message.Stage);
        return;
    }

    auto& questComponent = pPlayer->GetQuestLogComponent();
    PartyService::Party* pParty = m_world.GetPartyService().GetPlayerParty(pPlayer);
    if (message.Id == GameId{0, QuestEntityRegistry::kMq104QuestFormId})
    {
        auto& run = pParty ? pParty->Mq104Run : questComponent.SoloMq104Run;
        if (message.Status == RequestQuestUpdate::Started && !run.Running)
        {
            ++run.Instance;
            run.Running = true;
        }
        else if (message.Status == RequestQuestUpdate::Stopped)
            run.Running = false;
    }

    auto& entries = questComponent.QuestContent.Entries;

    auto questIt = std::find_if(entries.begin(), entries.end(), [&message](const auto& e) { return e.Id == message.Id; });

    NotifyQuestUpdate notify{};
    notify.Id = message.Id;
    notify.Stage = message.Stage;
    notify.Status = message.Status;
    notify.ClientQuestType = message.ClientQuestType;

    if (notify.ClientQuestType == 0 ||  notify.ClientQuestType == 6) // Types None or Miscellaneous. Hard-coded to avoid client header file.
    {
        if (!bEnableMiscQuestSync)
            return;
        spdlog::debug("{}: syncing type none/misc quest to party, gameId {:X} questStage {} questStatus {} questType {}",
                     __FUNCTION__, notify.Id.LogFormat(), notify.Stage, notify.Status, notify.ClientQuestType);
    }

    if (message.Status == RequestQuestUpdate::Started || message.Status == RequestQuestUpdate::StageUpdate)
    {
        // in order to prevent bugs when a quest is in progress
        // and being updated we add it as a new quest record to
        // maintain a proper remote questlog state.
        if (questIt == entries.end())
        {
            auto& newQuest = entries.emplace_back();
            newQuest.Id = message.Id;
            newQuest.Stage = message.Stage;

            if (message.Status == RequestQuestUpdate::Started)
            {
                spdlog::debug("Started quest: {:X} stage: {}", message.Id.LogFormat(), message.Stage);

                notify.Status = NotifyQuestUpdate::Started;
            }
            else
            {
                notify.Status = NotifyQuestUpdate::StageUpdate;
            }
        }
        else
        {
            spdlog::debug("Updated quest: {:X}, stage: {}", message.Id.LogFormat(), message.Stage);

            auto& record = *questIt;
            record.Id = message.Id;
            record.Stage = message.Stage;

            notify.Status = NotifyQuestUpdate::StageUpdate;
        }
    }
    else if (message.Status == RequestQuestUpdate::Stopped)
    {
        spdlog::debug("Stopped quest: {:X}, stage: {}", message.Id.LogFormat(), message.Stage);

        if (questIt != entries.end())
            entries.erase(questIt);
        else
            spdlog::warn("Unable to delete quest object {:X}", message.Id.LogFormat());

        if (message.Status == RequestQuestUpdate::Stopped)
        {
            const uint32_t cPartyId = pPlayer->GetParty().JoinedPartyId.value_or(Dormancy::kNoParty);
            m_world.GetCharacterService().PurgeDormantQuestCorpses(message.Id, cPartyId, pPlayer->GetId());
        }

        notify.Status = NotifyQuestUpdate::Stopped;
    }

    const auto& partyComponent = acMessage.pPlayer->GetParty();
    if (!pParty)
        return;

    // Party members' scripts often reach the same stage on their own, only relay it once
    if (message.Status == RequestQuestUpdate::StageUpdate)
    {
        if (!pParty->QuestStages[message.Id].insert(message.Stage).second)
        {
            spdlog::debug("Dropped duplicate quest stage from player {}, quest: {:X}, stage: {}", pPlayer->GetId(), message.Id.LogFormat(), message.Stage);
            return;
        }
    }
    else
    {
        // A started quest has run none of its stages yet, a stopped one may run them again when restarted
        pParty->QuestStages.erase(message.Id);
    }

    GameServer::Get()->SendToParty(notify, partyComponent, acMessage.GetSender());
}
