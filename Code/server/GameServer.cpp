#include <Components.h>
#include <GameServer.h>
#include <Services/QuestService.h>
#include <Packet.hpp>

#include <Events/CharacterRemoveEvent.h>
#include <Events/OwnershipTransferEvent.h>
#include <Events/PacketEvent.h>
#include <Events/PlayerJoinEvent.h>
#include <Events/PlayerLeaveCellEvent.h>
#include <Events/PlayerLeaveEvent.h>
#include <Events/UpdateEvent.h>
#include <steam/isteamnetworkingutils.h>

#include <Messages/AuthenticationResponse.h>
#include <Messages/ClientMessageFactory.h>
#include <Messages/NotifyPlayerJoined.h>
#include <Messages/NotifyPlayerLeft.h>
#include <Messages/NotifySettingsChange.h>
#include <Messages/NotifyServerShutdown.h>
#include <ModDiagnostics.h>
#include <PreAuthGate.h>
#include <Protocol.h>
#include <SendBuffer.h>
#include <console/ConsoleRegistry.h>
#include <limits>
#include <resources/ResourceCollection.h>

#ifdef _WIN32
#include <bcrypt.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/random.h>
#include <unistd.h>
#endif

namespace
{
bool FillSecureRandomBytes(void* apBuffer, size_t aSize) noexcept
{
#ifdef _WIN32
    return BCryptGenRandom(nullptr, static_cast<PUCHAR>(apBuffer), static_cast<ULONG>(aSize), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#else
    auto* pOut = static_cast<uint8_t*>(apBuffer);
    size_t offset = 0;
    while (offset < aSize)
    {
        const ssize_t cRead = getrandom(pOut + offset, aSize - offset, 0);
        if (cRead > 0)
        {
            offset += static_cast<size_t>(cRead);
            continue;
        }
        if (cRead < 0 && errno == EINTR)
            continue;
        const int cFd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
        if (cFd < 0)
            return false;
        while (offset < aSize)
        {
            const ssize_t cUr = read(cFd, pOut + offset, aSize - offset);
            if (cUr > 0)
                offset += static_cast<size_t>(cUr);
            else if (cUr < 0 && errno == EINTR)
                continue;
            else
            {
                close(cFd);
                return false;
            }
        }
        close(cFd);
    }
    return true;
#endif
}

bool GenerateTransferSessionToken(PlayerManager& aPlayers, InventoryTransfer::SessionToken& aOut) noexcept
{
    for (int attempt = 0; attempt < 16; ++attempt)
    {
        uint64_t words[3]{};
        if (!FillSecureRandomBytes(words, sizeof(words)))
            return false;
        InventoryTransfer::SessionToken candidate{words[0], words[1], words[2]};
        if (!candidate.IsValid())
            continue;
        bool collision = false;
        for (const Player* pExisting : aPlayers)
        {
            if (pExisting && pExisting->GetTransferSessionToken().SessionId == candidate.SessionId)
            {
                collision = true;
                break;
            }
        }
        if (!collision)
        {
            aOut = candidate;
            return true;
        }
    }
    return false;
}
} // namespace

constexpr size_t kMaxServerNameLength = 128u;

// -- Cvars --
Console::Setting uServerPort{"GameServer:uPort", "Which port to host the server on", 10578u};
Console::Setting uMaxPlayerCount{"GameServer:uMaxPlayerCount", "Maximum number of players allowed on the server (going over the default of 8 is not recommended)", 8u};
Console::Setting bPremiumTickrate{"GameServer:bPremiumMode", "Server tick rate: 60 updates per second if true, 30 if false", true};

Console::StringSetting sServerName{"GameServer:sServerName", "Name that shows up in the server list", "Dedicated Together Server"};
Console::StringSetting sAdminPassword{"GameServer:sAdminPassword", "Password for server admins. Joining with it gives admin rights. Leave empty to disable", ""};
Console::StringSetting sPassword{"GameServer:sPassword", "Password players need to join the server. Leave empty to let anyone join", ""};
Console::Setting bAnnounceServer{"LiveServices:bAnnounceServer", "Whether to list the server on the public server list", false};

// Gameplay
// TODO: to make this easier for users, use game names for difficulty instead of int
Console::Setting uDifficulty{"Gameplay:uDifficulty", "Difficulty for all players: 0 Novice, 1 Apprentice, 2 Adept, 3 Expert, 4 Master, 5 Legendary", 4u};
Console::Setting bEnableGreetings{"Gameplay:bEnableGreetings", "Enables NPC greetings (disabled by default since they can be spammy with dialogue sync)", false};
Console::Setting bEnablePvp{"Gameplay:bEnablePvp", "Enables pvp", false};
Console::Setting bSyncPlayerHomes{"Gameplay:bSyncPlayerHomes", "Sync chests and displays in player homes and other NoResetZones", false};
Console::Setting bEnableDeathSystem{"Gameplay:bEnableDeathSystem", "Enables the custom multiplayer death system. Only disable it if you use another mod that replaces death", true};
Console::Setting uTimeScale{"Gameplay:uTimeScale", "How many seconds pass ingame for every real second (0 to 1000). Changing this can make the game unstable", 20u};
Console::Setting bSyncPlayerCalendar{"Gameplay:bSyncPlayerCalendar", "Syncs up all player calendars to be the same day, month, and year. This uses the date of the player with the furthest ahead date at connection.", false};
Console::Setting bAutoPartyJoin{"Gameplay:bAutoPartyJoin", "Join parties automatically, as long as there is only one party in the server", true};
// ModPolicy Stuff
Console::Setting bEnableModCheck{"ModPolicy:bEnableModCheck", "Refuse clients whose mods do not match Data/loadorder.txt", false, Console::SettingsFlags::kLocked};
Console::Setting bAllowSKSE{"ModPolicy:bAllowSKSE", "Allow players using SKSE to join. Applies even when bEnableModCheck is off", true, Console::SettingsFlags::kLocked};
Console::Setting bAllowMO2{"ModPolicy:bAllowMO2", "Allow players using Mod Organizer 2 to join. Applies even when bEnableModCheck is off", true, Console::SettingsFlags::kLocked};

// -- Commands --
Console::Command<> TogglePremium(
    "TogglePremium", "Toggle Premium Tickrate on/off",
    [](Console::ArgStack&)
    {
        bPremiumTickrate = !bPremiumTickrate;
        spdlog::get("ConOut")->info("Premium Tickrate has been {}.", bPremiumTickrate == true ? "enabled" : "disabled");
    });

Console::Command<> TogglePvp(
    "TogglePvp", "Toggle PvP on/off",
    [](Console::ArgStack&)
    {
        bEnablePvp = !bEnablePvp;
        spdlog::get("ConOut")->info("PvP has been {}.", bEnablePvp == true ? "enabled" : "disabled");
        GameServer::Get()->UpdateSettings();
    });

Console::Command<int64_t> SetDifficulty(
    "SetDifficulty", "Set server difficulty (0 being Novice and 5 being Legendary; default is 4)",
    [](Console::ArgStack& aStack)
    {
        auto aDiff = aStack.Pop<int64_t>();

        if (aDiff < 0 || aDiff > 5)
        {
            spdlog::warn(
                "Game difficulty is invalid (should be from 0 to 5, "
                "current value is {}), setting difficulty to 4 (master).",
                aDiff);

            aDiff = 4;
        }

        uDifficulty = (uint32_t)aDiff;

        GameServer::Get()->UpdateSettings();
        spdlog::get("ConOut")->info("Difficulty has been set to {}.", aDiff);
    });

Console::Command<> ShowVersion("version", "Show the version the server was compiled with", [](Console::ArgStack&) { spdlog::get("ConOut")->info("Server " BUILD_COMMIT); });

Console::Command<> CrashServer(
    "crash", "Crashes the server, don't use!",
    [](Console::ArgStack&)
    {
        int* i = 0;
        *i = 42;
    });

Console::Command<> ShowMoPoStatus(
    "ShowMOPOStats", "Shows the status of ModPolicy",
    [](Console::ArgStack&)
    {
        auto formatStatus = [](bool aToggle)
        {
            return aToggle ? "yes" : "no";
        };

        spdlog::get("ConOut")->info("Modcheck enabled: {}\nSKSE allowed: {}\nMO2 allowed: {}", formatStatus(bEnableModCheck), formatStatus(bAllowSKSE), formatStatus(bAllowMO2));
    });

// -- Constants --
constexpr char kBypassMoPoWarning[]{"ModCheck is disabled. This can lead to desync and other oddities. Make sure you know what you are doing. We "
                                    "may not be able to assist you if ModCheck was disabled."};

constexpr char kMopoRecordsMissing[]{"Failed to start: ModPolicy's ModCheck is enabled, but no mods are installed. Players won't be able "
                                     "to join! Please create a Data/ directory, and put a \"loadorder.txt\" file in there."
                                     "Check the wiki, which can be found on skyrim-together.com, for more details."};

constexpr char kCalendarSyncWarning[]{"Calendar sync is enabled. We generally do not recommend that you use this feature."
                                      "Calendar sync can cause the calendar to jump ahead or behind, which might mess up the timing of quests."
                                      "If you disable this feature again (which is the default setting), the days will still progress, but the"
                                      "exact date will differ slightly between clients (which has no impact on gameplay)."};

static uint16_t GetUserTickRate()
{
    return bPremiumTickrate ? 60 : 30;
}

static bool IsMoPoActive()
{
    return bEnableModCheck;
}

ServerSettings GetSettings()
{
    ServerSettings settings{};
    settings.Difficulty = uDifficulty.value_as<uint8_t>();
    settings.GreetingsEnabled = bEnableGreetings;
    settings.PvpEnabled = bEnablePvp;
    settings.SyncPlayerHomes = bSyncPlayerHomes;
    settings.DeathSystemEnabled = bEnableDeathSystem;
    settings.SyncPlayerCalendar = bSyncPlayerCalendar;
    settings.AutoPartyJoin = bAutoPartyJoin;
    settings.ProtagonistMode = QuestService::IsProtagonistModeEnabled();
    return settings;
}

GameServer::GameServer(Console::ConsoleRegistry& aConsole) noexcept
    : m_lastFrameTime(std::chrono::high_resolution_clock::now())
    , m_startTime(std::chrono::high_resolution_clock::now())
    , m_commands(aConsole)
    , m_requestStop(false)
{
    BASE_ASSERT(s_pInstance == nullptr, "Server instance already exists?");
    s_pInstance = this;

    auto port = uServerPort.value_as<uint16_t>();
    while (!Host(port, GetUserTickRate()))
    {
        spdlog::warn("Port {} is already in use, trying {}", port, port + 1);
        port++;
    }

    if (uDifficulty.value_as<uint8_t>() > 5)
    {
        spdlog::warn(
            "Game difficulty is invalid (should be from 0 to 5, current value is {}), setting difficulty to 4 "
            "(master).",
            uDifficulty.value_as<uint8_t>());

        uDifficulty = 4;
    }

    if (!bEnableDeathSystem)
    {
        spdlog::warn("The multiplayer death system is disabled on this server. We recommend that you ONLY do this if you have"
                     " a mod that replaces the vanilla death system. You should only disable our death system if you"
                     " absolutely know what you are doing!");
    }

    m_isPasswordProtected = strcmp(sPassword.value(), "") != 0;

    UpdateInfo();
    spdlog::info("Server {} started on port {}", BUILD_COMMIT, GetPort());
    UpdateTitle();

    m_pWorld = MakeUnique<World>();

    BindMessageHandlers();
    UpdateTimeScale();

    m_pResources = MakeUnique<Resources::ResourceCollection>();
}

GameServer::~GameServer()
{
    s_pInstance = nullptr;
}

GameServer* GameServer::Get() noexcept
{
    return s_pInstance;
}

bool GameServer::IsPublicServer() const noexcept
{
    return bAnnounceServer;
}

bool GameServer::AllowsAutoPartyJoin() const noexcept
{
    return bAutoPartyJoin && !IsPublicServer();
}

void GameServer::Initialize()
{
    if (!CheckMoPo())
        return;

    if (bSyncPlayerCalendar)
        spdlog::warn(kCalendarSyncWarning);

    BindServerCommands();
    m_pWorld->GetScriptService().Initialize(*m_pResources);
}

void GameServer::Kill()
{
    spdlog::info("Server shutdown requested");
    m_requestStop = true;
}

bool GameServer::CheckMoPo()
{
    if (!bEnableModCheck)
    {
        // TODO: re-enable this warning when mopo has good ui and the line endings problem is fixed
        // spdlog::warn(kBypassMoPoWarning);
    }
    // Server is not aware of any installed mods.
    else if (!m_pWorld->GetRecordCollection())
    {
        spdlog::error(kMopoRecordsMissing);
        Kill();
        return false;
    }
    else
        spdlog::info("ModPolicy is active");
    return true;
}

void GameServer::BindMessageHandlers()
{
    auto handlerGenerator = [this](auto& x)
    {
        using T = typename std::remove_reference_t<decltype(x)>::Type;

        m_messageHandlers[T::Opcode] = [this](UniquePtr<ClientMessage>& apMessage, ConnectionId_t aConnectionId)
        {
            auto* pPlayer = m_pWorld->GetPlayerManager().GetByConnectionId(aConnectionId);

            if (!pPlayer)
            {
                spdlog::error("Connection {:x} is not associated with a player.", aConnectionId);
                Kick(aConnectionId);
                return;
            }

            const auto pRealMessage = CastUnique<T>(std::move(apMessage));

            m_pWorld->GetDispatcher().trigger(PacketEvent<T>(pRealMessage.get(), pPlayer));
        };

        return false;
    };

    ClientMessageFactory::Visit(handlerGenerator);

    // Override authentication request
    m_messageHandlers[AuthenticationRequest::Opcode] = [this](UniquePtr<ClientMessage>& apMessage, ConnectionId_t aConnectionId)
    {
        const auto pRealMessage = CastUnique<AuthenticationRequest>(std::move(apMessage));
        HandleAuthenticationRequest(aConnectionId, pRealMessage);
    };
}

void GameServer::BindServerCommands()
{
    m_commands.RegisterCommand<>(
        "uptime", "Show how long the server has been running for",
        [this](Console::ArgStack&)
        {
            Uptime uptime = GetUptime();
            spdlog::get("ConOut")->info("Server uptime: {}w {}d {}h {}m", uptime.weeks, uptime.days, uptime.hours, uptime.minutes);
        });

    m_commands.RegisterCommand<>(
        "players", "List all players on this server",
        [&](Console::ArgStack&)
        {
            auto out = spdlog::get("ConOut");
            uint32_t count = m_pWorld->GetPlayerManager().Count();
            if (count == 0)
            {
                out->warn("No players on here. Invite some friends!");
                return;
            }

            out->info("<------Players-({})--->", count);
            for (Player* pPlayer : m_pWorld->GetPlayerManager())
            {
                out->info("{}: {}", pPlayer->GetId(), pPlayer->GetUsername().c_str());
            }
        });

    m_commands.RegisterCommand<>(
        "mods", "List all installed mods on this server",
        [&](Console::ArgStack&)
        {
            auto out = spdlog::get("ConOut");
            auto& mods = m_pWorld->ctx().at<ModsComponent>().GetServerMods();
            if (mods.size() == 0)
            {
                out->warn("No mods installed");
                return;
            }

            out->info("<------Mods-({})--->", mods.size());
            for (auto& it : mods)
            {
                out->info(it.first);
            }
        });

    m_commands.RegisterCommand<>(
        "resources", "List all loaded resources on the server",
        [&](Console::ArgStack&)
        {
            auto out = spdlog::get("ConOut");
            if (!m_pResources || m_pResources->GetManifests().size() == 0)
            {
                out->warn("No resources loaded");
                return;
            }

            out->info("<------Resources-({})--->", m_pResources->GetManifests().size());
            m_pResources->ForEachManifest([&](const auto& aManifest) { out->info("{} -> {}", aManifest.Name.c_str(), aManifest.Description.c_str()); });
        });

    m_commands.RegisterCommand<>("quit", "Stop the server", [&](Console::ArgStack&) { Kill(); });

    m_commands.RegisterCommand<int64_t, int64_t>(
        "SetTime", "Set ingame hour and minute",
        [&](Console::ArgStack& aStack)
        {
            auto out = spdlog::get("ConOut");

            auto hour = aStack.Pop<int64_t>();
            auto minute = aStack.Pop<int64_t>();
            auto timescale = m_pWorld->GetCalendarService().GetTimeScale();

            bool time_set_successfully = m_pWorld->GetCalendarService().SetTime(hour, minute, timescale);

            if (time_set_successfully)
            {
                out->info("Time set to {:02}:{:02}", hour, minute);
            }
            else
            {
                out->error("Hour must be between 0-23 and minute must be between 0-59");
            }
        });

    m_commands.RegisterCommand<int64_t, int64_t, int64_t>(
        "SetDate", "Set ingame day, month, and year",
        [&](Console::ArgStack& aStack)
        {
            auto out = spdlog::get("ConOut");

            auto day = aStack.Pop<int64_t>();
            auto month = aStack.Pop<int64_t>();
            auto year = aStack.Pop<int64_t>();

            bool time_set_successfully = m_pWorld->GetCalendarService().SetDate(day, month, year);

            if (time_set_successfully)
            {
                out->info("Time set to {:02}/{:02}:{:02}", month, day, year);
            }
            else
            {
                out->error("Day must be between 0 and 31, month must be between 0 and 11, and year must be between 0 and 999.");
            }
        });

    m_commands.RegisterCommand<std::string>(
        "AddAdmin", "Add admin privileges to player",
        [&](Console::ArgStack& aStack)
        {
            auto out = spdlog::get("ConOut");

            const auto& cUsername = aStack.Pop<String>();
            if (GetAdminByUsername(cUsername))
            {
                out->info("{} is already an admin", cUsername.c_str());
                return;
            }

            auto* pPlayer = PlayerManager::Get()->GetByUsername(cUsername);
            if (pPlayer)
            {
                AddAdminSession(pPlayer->GetConnectionId());
                out->info("{} admin privileges added", cUsername.c_str());
            }
            else
            {
                // retry after sanitizing username
                String backupUsername = SanitizeUsername(cUsername);
                pPlayer = PlayerManager::Get()->GetByUsername(backupUsername);

                if (pPlayer)
                {
                    AddAdminSession(pPlayer->GetConnectionId());
                    out->info("{} admin privileges added", cUsername.c_str());
                }
                else
                {
                    out->warn("{} is not a valid player", backupUsername.c_str());
                }
            }
        });
    m_commands.RegisterCommand<std::string>(
        "RemoveAdmin", "Remove admin privileges from player",
        [&](Console::ArgStack& aStack)
        {
            auto out = spdlog::get("ConOut");

            const auto& cUsername = aStack.Pop<String>();
            auto* pPlayer = GetAdminByUsername(cUsername);

            if (pPlayer)
            {
                RemoveAdminSession(pPlayer->GetConnectionId());
                out->info("{} admin privileges revoked", cUsername.c_str());
            }
            else
            {
                // retry after sanitizing username
                String backupUsername = SanitizeUsername(cUsername);
                pPlayer = GetAdminByUsername(backupUsername);

                if (pPlayer)
                {
                    RemoveAdminSession(pPlayer->GetConnectionId());
                    out->info("{} admin privileges revoked", cUsername.c_str());
                }
                else
                {
                    out->warn("{} is not an admin", backupUsername.c_str());
                }
            }
        });
    m_commands.RegisterCommand<>(
        "admins", "List all admins",
        [&](Console::ArgStack&)
        {
            auto out = spdlog::get("ConOut");
            if (m_adminSessions.size() == 0)
            {
                out->warn("No admins");
                return;
            }

            String output = "Admins: ";
            bool _first = true;

            for (const auto& cAdminSession : m_adminSessions)
            {
                auto* pPlayer = PlayerManager::Get()->GetByConnectionId(cAdminSession);

                if (!pPlayer)
                {
                    out->error("Admin session not found: {}", cAdminSession);
                    continue;
                }

                const auto& cUsername = pPlayer->GetUsername();

                if (_first)
                {
                    _first = false;
                }
                else
                {
                    output += ", ";
                }
                output += cUsername;
            }

            out->info("{}", output.c_str());
        });
}

/* Update Info fields from user facing CVARS.*/
void GameServer::UpdateInfo()
{
    const String cServerName = sServerName.c_str();

    if (cServerName.length() > kMaxServerNameLength)
    {
        spdlog::error("sServerName is longer than the limit of {} characters/bytes, and has been cut short", kMaxServerNameLength);
        m_info.name = cServerName.substr(0U, kMaxServerNameLength);
    }
    else
    {
        m_info.name = cServerName;
    }

    m_info.desc = "";
    m_info.icon_url = "";
    m_info.tagList = "";
    m_info.tick_rate = GetUserTickRate();
}

void GameServer::UpdateTimeScale()
{
    auto timescale = uTimeScale.value_as<float>();

    bool timescale_set_successfully = m_pWorld->GetCalendarService().SetTimeScale(timescale);

    if (!timescale_set_successfully)
    {
        spdlog::warn("TimeScale is invalid (should be from 0 to 1000, current value is {}), setting TimeScale to 20 (default)", timescale);

        uTimeScale = 20u;
    }
}

void GameServer::OnUpdate()
{
    const auto cNow = std::chrono::high_resolution_clock::now();
    const auto cDelta = cNow - m_lastFrameTime;
    m_lastFrameTime = cNow;

    const auto cDeltaSeconds = std::chrono::duration_cast<std::chrono::duration<float>>(cDelta).count();

    auto& dispatcher = m_pWorld->GetDispatcher();

    // During the shutdown grace only the network is drained; gameplay systems no longer run or send.
    if (!m_requestStop)
        dispatcher.trigger(UpdateEvent{cDeltaSeconds});

    if (m_requestStop)
        UpdateShutdown(std::chrono::steady_clock::now());
}

void GameServer::UpdateShutdown(std::chrono::steady_clock::time_point aNow)
{
    if (!m_shutdownStarted)
    {
        m_shutdownStarted = true;
        for (const Player* pPlayer : m_pWorld->GetPlayerManager())
        {
            if (pPlayer->GetCapabilities() & kCapServerShutdownNotice)
                m_pendingShutdownNotices.push_back(pPlayer->GetConnectionId());
        }

        m_shutdownDeadline = m_pendingShutdownNotices.empty() ? aNow : aNow + kShutdownGrace;
    }

    if (aNow >= m_shutdownDeadline)
    {
        spdlog::info("Shutdown notice admitted for {} client(s)", m_admittedShutdownNotices);
        Close();
        return;
    }

    // Retry local refusals while the original grace window is open.
    NotifyServerShutdown notice;
    notice.GraceMs = static_cast<uint32_t>(kShutdownGrace.count());
    std::erase_if(m_pendingShutdownNotices, [this, &notice](ConnectionId_t aConnectionId)
    {
        if (!IsAlive(aConnectionId))
            return true;
        if (!Send(aConnectionId, notice))
            return false;

        ++m_admittedShutdownNotices;
        return true;
    });
}

void GameServer::OnConsume(const void* apData, const uint32_t aSize, const ConnectionId_t aConnectionId)
{
    ViewBuffer buf((uint8_t*)apData, aSize);

    // AUD-NET-03: a connection without a player has not authenticated. Every handler except authentication drops such
    // messages anyway (see the handler wrapper above), so do not decode them at all: decoding is the only place an
    // unauthenticated peer could make the server allocate in proportion to a forged element count.
    if (m_pWorld->GetPlayerManager().GetByConnectionId(aConnectionId) == nullptr)
    {
        if (!Protocol::IsPreAuthPacketAllowed(apData, aSize))
            return;
    }

    Buffer::Reader reader(&buf);

    const ClientMessageFactory factory;
    auto pMessage = factory.Extract(reader);
    if (!pMessage)
    {
        spdlog::error("Couldn't parse packet from {:x}", aConnectionId);
        return;
    }

    const auto cOpcode = pMessage->GetOpcode();
    // Leave authentication to its existing shutdown rejection path.
    if (m_requestStop && cOpcode != kAuthenticationRequest)
        return;
    m_messageHandlers[cOpcode](pMessage, aConnectionId);
}

void GameServer::OnConnection(const ConnectionId_t aHandle)
{
    spdlog::info("Connection received {:x}", aHandle);
    UpdateTitle();
}

void GameServer::OnDisconnection(const ConnectionId_t aConnectionId, EDisconnectReason aReason)
{
    m_adminSessions.erase(aConnectionId);

    auto* pPlayer = m_pWorld->GetPlayerManager().GetByConnectionId(aConnectionId);

    spdlog::info("Connection ended {:x} - '{}' disconnected", aConnectionId, (pPlayer != NULL ? pPlayer->GetUsername().c_str() : "NULL"));

    m_pWorld->GetScriptService().HandlePlayerQuit(aConnectionId, aReason);

    // Keep ECS owner pointers valid until World teardown. Disconnects during the
    // network drain must not transfer actors or fan out gameplay leave events.
    if (m_requestStop)
        return;

    if (pPlayer)
    {
        if (const auto& cell = pPlayer->GetCellComponent())
        {
            const auto oldCell = cell.Cell;
            pPlayer->SetCellComponent(CellIdComponent{{}, {}, {}});
            m_pWorld->GetDispatcher().trigger(PlayerLeaveCellEvent(oldCell));
        }

        m_pWorld->GetDispatcher().trigger(PlayerLeaveEvent(pPlayer));

        NotifyPlayerLeft notify{};
        notify.PlayerId = pPlayer->GetId();
        notify.Username = pPlayer->GetUsername();
        SendToPlayers(notify);

        // entt::null, not entity 0: 0 is a valid entity, so a player without a character would destroy it.
        entt::entity playerCharacter = entt::null;
        if (const auto cCharacter = pPlayer->GetCharacter())
            playerCharacter = *cCharacter;

        // Cleanup all entities that we own
        auto ownerView = m_pWorld->view<OwnerComponent>();
        for (auto entity : ownerView)
        {
            if (entity == playerCharacter)
            {
                m_pWorld->GetDispatcher().enqueue(CharacterRemoveEvent(World::ToInteger(entity)));
                continue;
            }

            const auto& [ownerComponent] = ownerView.get(entity);
            if (ownerComponent.GetOwner() == pPlayer)
            {
                m_pWorld->GetDispatcher().enqueue(OwnershipTransferEvent(entity));
            }
        }

        m_pWorld->GetDispatcher().update();

        m_pWorld->GetPlayerManager().Remove(pPlayer);
    }

    UpdateTitle();
}

namespace
{
struct ScopedSendBuffer
{
    static constexpr size_t kBufferSize = 1 << 20;

    ScopedSendBuffer() noexcept
    {
        thread_local SendBuffer::FixedScratchBuffer s_scratch(kBufferSize);
        thread_local bool s_inUse = false;

        if (!s_inUse)
        {
            s_inUse = true;
            m_pInUseFlag = &s_inUse;
            m_pBuffer = &s_scratch;
        }
        else
        {
            m_fallback = std::make_unique<SendBuffer::FixedScratchBuffer>(kBufferSize);
            m_pBuffer = m_fallback.get();
        }
    }

    ~ScopedSendBuffer() noexcept
    {
        if (m_pInUseFlag)
            *m_pInUseFlag = false;
    }

    SendBuffer::FixedScratchBuffer& Get() noexcept { return *m_pBuffer; }

private:
    SendBuffer::FixedScratchBuffer* m_pBuffer = nullptr;
    bool* m_pInUseFlag = nullptr;
    std::unique_ptr<SendBuffer::FixedScratchBuffer> m_fallback;
};

std::optional<uint32_t> SerializeServerMessage(SendBuffer::FixedScratchBuffer& aBuffer, const ServerMessage& acServerMessage) noexcept
{
    size_t writtenSize = 0;
    if (!aBuffer.Serialize(acServerMessage, writtenSize) || writtenSize == 0 ||
        writtenSize > std::numeric_limits<uint32_t>::max())
    {
        spdlog::error("Server message with opcode {} could not be serialized within the {} byte send limit",
                      static_cast<uint32_t>(acServerMessage.GetOpcode()), ScopedSendBuffer::kBufferSize);
        return std::nullopt;
    }
    return static_cast<uint32_t>(writtenSize);
}
} // namespace

bool GameServer::Send(const ConnectionId_t aConnectionId, const ServerMessage& acServerMessage, const TiltedPhoques::EPacketFlags aPacketFlags) const
{
    ScopedSendBuffer sendBuffer;
    const auto cSize = SerializeServerMessage(sendBuffer.Get(), acServerMessage);
    if (!cSize)
        return false;
    TiltedPhoques::PacketView packet(reinterpret_cast<char*>(sendBuffer.Get().GetData()), *cSize);
    return Server::Send(aConnectionId, &packet, aPacketFlags);
}

void GameServer::SendToLoaded(const ServerMessage& acServerMessage) const
{
    std::optional<ScopedSendBuffer> sendBuffer;
    std::optional<TiltedPhoques::PacketView> packet;
    for (Player* pPlayer : m_pWorld->GetPlayerManager())
    {
        if (!pPlayer->GetCellComponent())
            continue;
        if (!packet)
        {
            sendBuffer.emplace();
            const auto cSize = SerializeServerMessage(sendBuffer->Get(), acServerMessage);
            if (!cSize)
                return;
            packet.emplace(reinterpret_cast<char*>(sendBuffer->Get().GetData()), *cSize);
        }
        Server::Send(pPlayer->GetConnectionId(), &(*packet), TiltedPhoques::kReliable);
    }
}

void GameServer::SendToPlayers(const ServerMessage& acServerMessage, const Player* apExcludedPlayer) const
{
    std::optional<ScopedSendBuffer> sendBuffer;
    std::optional<TiltedPhoques::PacketView> packet;
    for (Player* pPlayer : m_pWorld->GetPlayerManager())
    {
        if (pPlayer == apExcludedPlayer)
            continue;
        if (!packet)
        {
            sendBuffer.emplace();
            const auto cSize = SerializeServerMessage(sendBuffer->Get(), acServerMessage);
            if (!cSize)
                return;
            packet.emplace(reinterpret_cast<char*>(sendBuffer->Get().GetData()), *cSize);
        }
        Server::Send(pPlayer->GetConnectionId(), &(*packet), TiltedPhoques::kReliable);
    }
}

// NOTE: this doesn't check objects in range, only characters in range.
bool GameServer::SendToPlayersInRange(const ServerMessage& acServerMessage, const entt::entity acOrigin, const Player* apExcludedPlayer) const
{
    if (!m_pWorld->valid(acOrigin))
    {
        spdlog::error("Entity is invalid: {:X}", World::ToInteger(acOrigin));
        return false;
    }

    const auto view = m_pWorld->view<CellIdComponent>();
    const auto it = view.find(acOrigin);

    if (it == view.end())
    {
        spdlog::warn("Cell component not found for entity {:X}", World::ToInteger(acOrigin));
        return false;
    }

    const auto& cellComponent = view.get<CellIdComponent>(*it);

    bool isDragon = false;
    if (const auto* characterComponent = m_pWorld->try_get<CharacterComponent>(acOrigin))
        isDragon = characterComponent->IsDragon();

    std::optional<ScopedSendBuffer> sendBuffer;
    std::optional<TiltedPhoques::PacketView> packet;
    for (Player* pPlayer : m_pWorld->GetPlayerManager())
    {
        if (pPlayer != apExcludedPlayer && cellComponent.IsInRange(pPlayer->GetCellComponent(), isDragon) &&
            m_pWorld->IsInActorNarrativeScope(acOrigin, *pPlayer))
        {
            if (!packet)
            {
                sendBuffer.emplace();
                const auto cSize = SerializeServerMessage(sendBuffer->Get(), acServerMessage);
                if (!cSize)
                    return false;
                packet.emplace(reinterpret_cast<char*>(sendBuffer->Get().GetData()), *cSize);
            }
            Server::Send(pPlayer->GetConnectionId(), &(*packet), TiltedPhoques::kReliable);
        }
    }

    return true;
}

void GameServer::SendToParty(const ServerMessage& acServerMessage, const PartyComponent& acPartyComponent, const Player* apExcludeSender) const
{
    if (!acPartyComponent.JoinedPartyId.has_value())
    {
        spdlog::warn("Party does not exist, canceling broadcast.");
        return;
    }

    std::optional<ScopedSendBuffer> sendBuffer;
    std::optional<TiltedPhoques::PacketView> packet;
    for (Player* pPlayer : m_pWorld->GetPlayerManager())
    {
        if (pPlayer == apExcludeSender)
            continue;

        const auto& partyComponent = pPlayer->GetParty();
        if (partyComponent.JoinedPartyId == acPartyComponent.JoinedPartyId)
        {
            if (!packet)
            {
                sendBuffer.emplace();
                const auto cSize = SerializeServerMessage(sendBuffer->Get(), acServerMessage);
                if (!cSize)
                    return;
                packet.emplace(reinterpret_cast<char*>(sendBuffer->Get().GetData()), *cSize);
            }
            Server::Send(pPlayer->GetConnectionId(), &(*packet), TiltedPhoques::kReliable);
        }
    }
}

void GameServer::SendToPartyInRange(const ServerMessage& acServerMessage, const PartyComponent& acPartyComponent, const entt::entity acOrigin, const Player* apExcludeSender) const
{
    if (!acPartyComponent.JoinedPartyId.has_value())
    {
        spdlog::warn("Party does not exist, canceling broadcast.");
        return;
    }

    const auto view = m_pWorld->view<CellIdComponent>();
    const auto it = view.find(acOrigin);

    if (it == view.end())
    {
        spdlog::warn("Cell component not found for entity {:X}", World::ToInteger(acOrigin));
        return;
    }

    const auto& cellComponent = view.get<CellIdComponent>(*it);

    std::optional<ScopedSendBuffer> sendBuffer;
    std::optional<TiltedPhoques::PacketView> packet;
    for (Player* pPlayer : m_pWorld->GetPlayerManager())
    {
        if (pPlayer == apExcludeSender)
            continue;

        if (!cellComponent.IsInRange(pPlayer->GetCellComponent(), false))
            continue;

        if (pPlayer->GetParty().JoinedPartyId != acPartyComponent.JoinedPartyId)
            continue;

        if (!packet)
        {
            sendBuffer.emplace();
            const auto cSize = SerializeServerMessage(sendBuffer->Get(), acServerMessage);
            if (!cSize)
                return;
            packet.emplace(reinterpret_cast<char*>(sendBuffer->Get().GetData()), *cSize);
        }
        Server::Send(pPlayer->GetConnectionId(), &(*packet), TiltedPhoques::kReliable);
    }
}

bool GameServer::ValidateAuthParams(ConnectionId_t aConnectionId, const UniquePtr<AuthenticationRequest>& acRequest)
{
    return false;
}

void GameServer::HandleAuthenticationRequest(const ConnectionId_t aConnectionId, const UniquePtr<AuthenticationRequest>& acRequest)
{
    const auto info = GetConnectionInfo(aConnectionId);

    char remoteAddress[48]{};
    info.m_addrRemote.ToString(remoteAddress, 48, false);

    // Shutdown already announced: admitting a client now would accept it and close right after, without notice.
    if (m_requestStop)
    {
        spdlog::info("Connection {:x} '{}' rejected: server is shutting down.", aConnectionId, remoteAddress);
        Kick(aConnectionId);
        return;
    }

    // A connection authenticates once. A repeated request used to reach PlayerManager::Create, which returns
    // nullptr for an existing connection, and crashed the server. Reject it before it touches any state
    // (admin sessions, mod registry, players).
    if (m_pWorld->GetPlayerManager().GetByConnectionId(aConnectionId) != nullptr)
    {
        spdlog::warn("Connection {:x} '{}' sent a duplicate authentication request - Kicked.", aConnectionId, remoteAddress);
        Kick(aConnectionId);
        return;
    }

    AuthenticationResponse serverResponse;
    serverResponse.Version = BUILD_COMMIT;

    using RT = AuthenticationResponse::ResponseType;
    auto sendKick = [&](const RT type)
    {
        serverResponse.Type = type;
        Send(aConnectionId, serverResponse);
        // the previous message is a lingering kick, it still gets delivered.
        Kick(aConnectionId);
    };
#if 1
    // to make our testing life a bit easier.
    if (acRequest->Version != BUILD_COMMIT)
    {
        spdlog::info("New player {:x} '{}' tried to connect with client {} - Version mismatch", aConnectionId, remoteAddress, acRequest->Version.c_str());
        sendKick(RT::kWrongVersion);
        return;
    }
#endif

    if (m_pWorld->GetPlayerManager().Count() >= uMaxPlayerCount.value_as<uint32_t>())
    {
        sendKick(RT::kServerFull);
        return;
    }

    bool skseProblem = !bAllowSKSE && acRequest->SKSEActive;
    bool mo2Problem = !bAllowMO2 && acRequest->MO2Active;

    if (skseProblem || mo2Problem)
    {
        TiltedPhoques::String response;
        if (skseProblem)
            response += "SKSE ";
        if (mo2Problem)
            response += "MO2 ";

        spdlog::info("New player {:x} '{}' tried to connect, but {}{} disallowed - Kicked.", aConnectionId, remoteAddress, response.c_str(), skseProblem && mo2Problem ? "are" : "is");

        serverResponse.SKSEActive = acRequest->SKSEActive;
        serverResponse.MO2Active = acRequest->MO2Active;
        sendKick(RT::kClientModsDisallowed);
        return;
    }

    bool adminPasswordUsed = acRequest->Token == sAdminPassword.value() && !sAdminPassword.empty();

    // check if the proper server password was supplied.
    if (acRequest->Token == sPassword.value() || adminPasswordUsed)
    {
        if (adminPasswordUsed)
        {
            m_adminSessions.insert(aConnectionId);
            spdlog::warn("New admin session for {:x} '{}'", aConnectionId, remoteAddress);
        }

        Mods& responseList = serverResponse.UserMods;
        auto& modsComponent = m_pWorld->ctx().at<ModsComponent>();

        if (IsMoPoActive())
        {
            Vector<String> serverModNames;
            serverModNames.reserve(modsComponent.GetServerMods().size());
            for (const auto& entry : modsComponent.GetServerMods())
                serverModNames.push_back(entry.first);

            auto report = ModDiagnostics::ComputeModPolicyMismatch(serverModNames, acRequest->UserMods.ModList);
            if (report.HasMismatch())
            {
                if (!report.ExtraOnClient.empty())
                {
                    const String cExtraText = ModDiagnostics::FormatModEntriesPreview(report.ExtraOnClient);
                    spdlog::info("ModPolicy: refusing connection {:x} due to {} extra client plugin(s): {}", aConnectionId, report.ExtraOnClient.size(), cExtraText.c_str());
                }
                if (!report.MissingOnClient.empty())
                {
                    const String cMissingText = ModDiagnostics::FormatModEntriesPreview(report.MissingOnClient);
                    spdlog::info("ModPolicy: refusing connection {:x} due to {} missing required plugin(s): {}", aConnectionId, report.MissingOnClient.size(), cMissingText.c_str());
                }
                if (report.TruncatedCount > 0)
                {
                    spdlog::warn("ModPolicy: truncated mismatch report for {:x} by {} entry(ies) (sending {} entries)",
                                 aConnectionId, report.TruncatedCount, report.WireEntries.size());
                }

                serverResponse.UserMods.ModList = std::move(report.WireEntries);
                sendKick(RT::kModsMismatch);
                return;
            }
        }

        // Note: to lower traffic we only send the mod ids the user can fix in order as other ids will lead to a
        // null form id anyway
        Vector<String> playerMods;
        Vector<uint16_t> playerModsIds;

        size_t i = 0;
        for (auto& mod : acRequest->UserMods.ModList)
        {
            const uint32_t id = mod.IsLite ? modsComponent.AddLite(mod.Filename) : modsComponent.AddStandard(mod.Filename);

            Mods::Entry entry;
            entry.Filename = mod.Filename;
            entry.Id = static_cast<uint16_t>(id);
            entry.IsLite = mod.IsLite;

            playerMods.push_back(mod.Filename);
            playerModsIds.push_back(entry.Id);
            responseList.ModList.push_back(entry);
        }

        Player* pPlayer = m_pWorld->GetPlayerManager().Create(aConnectionId);
        if (!pPlayer)
        {
            spdlog::error("Could not create a player for connection {:x} '{}' - Kicked.", aConnectionId, remoteAddress);
            Kick(aConnectionId);
            return;
        }

        pPlayer->SetEndpoint(remoteAddress);
        pPlayer->SetDiscordId(acRequest->DiscordId);
        pPlayer->SetUsername(std::move(acRequest->Username));
        pPlayer->SetMods(playerMods);
        pPlayer->SetModIds(playerModsIds);
        pPlayer->SetLevel(acRequest->Level);
        // ADR-0012 / ADR-0017: the session may use only what both peers support and satisfy prerequisites.
        uint64_t cNegotiated = Protocol::NegotiateCapabilities(acRequest->Capabilities, kProtocolCapabilities);
        InventoryTransfer::SessionToken transferToken{};
        if ((cNegotiated & kCapInventoryTransfer) != 0)
        {
            if (GenerateTransferSessionToken(m_pWorld->GetPlayerManager(), transferToken))
            {
                pPlayer->SetTransferSessionToken(transferToken);
            }
            else
            {
                spdlog::error("OS CSPRNG failed to generate transfer session token for connection {:x}; disabling kCapInventoryTransfer", aConnectionId);
                cNegotiated &= ~kCapInventoryTransfer;
            }
        }
        pPlayer->SetCapabilities(cNegotiated);
        serverResponse.Capabilities = cNegotiated;
        serverResponse.TransferSession = transferToken;

        auto [canceled, reason] = m_pWorld->GetScriptService().HandlePlayerJoin(aConnectionId);
        // The Lua callback can synchronously kick the provisional player.
        pPlayer = m_pWorld->GetPlayerManager().GetByConnectionId(aConnectionId);
        if (!pPlayer)
            return;

        const auto cancelJoin = [this, pPlayer, aConnectionId]
        {
            // Kick disconnects synchronously. Remove the unpublished player before
            // OnDisconnection can emit a gameplay leave or free it.
            m_pWorld->GetPlayerManager().Remove(pPlayer);
            Kick(aConnectionId);
        };

        if (canceled)
        {
            spdlog::info("New player {:x} has a been rejected because \"{}\".", aConnectionId, reason.c_str());
            cancelJoin();
            return;
        }

        serverResponse.PlayerId = pPlayer->GetId();

        if (!IsMoPoActive())
        {
            for (const auto* pExistingPlayer : m_pWorld->GetPlayerManager())
            {
                if (pExistingPlayer == pPlayer)
                    continue;

                const auto cPeerDiff = ModDiagnostics::ComputePeerModDiff(pExistingPlayer->GetMods(), pPlayer->GetMods());
                if (cPeerDiff.HasMismatch())
                {
                    const String cExtraPreview = ModDiagnostics::FormatPluginNamesPreview(cPeerDiff.OnlyOnJoining);
                    const String cMissingPreview = ModDiagnostics::FormatPluginNamesPreview(cPeerDiff.MissingOnJoining);
                    spdlog::warn("Plugin mismatch: joining player '{}' [{:x}] differs from connected peer '{}' ({} extra: [{}], {} missing: [{}])",
                                 pPlayer->GetUsername().c_str(), aConnectionId, pExistingPlayer->GetUsername().c_str(),
                                 cPeerDiff.OnlyOnJoining.size(), cExtraPreview.c_str(),
                                 cPeerDiff.MissingOnJoining.size(), cMissingPreview.c_str());
                }
                break;
            }
        }

        serverResponse.Settings = GetSettings();

        serverResponse.Type = AuthenticationResponse::ResponseType::kAccepted;
        if (!Send(aConnectionId, serverResponse))
        {
            spdlog::warn("Could not send the authentication response to connection {:x}", aConnectionId);
            cancelJoin();
            return;
        }

        // Send the existing cache in bounded, contiguous chunks (AUD-MEM-02). The cursor only advances past chunks that
        // were handed to the transport. Relayed messages carry cached ids regardless of the recipient, so a player that
        // is missing part of the cache cannot be served correctly: fail closed instead of resuming later.
        auto& stringCache = StringCache::Get();
        const auto cStringCacheId =
            stringCache.SendFrom(0, [this, aConnectionId](const StringCacheUpdate& acChunk) { return Send(aConnectionId, acChunk); });
        pPlayer->SetStringCacheId(cStringCacheId);
        if (cStringCacheId < stringCache.Size())
        {
            spdlog::error("Could not send the string cache to connection {:x} ({} of {} entries), disconnecting it", aConnectionId,
                          cStringCacheId, stringCache.Size());
            cancelJoin();
            return;
        }

        for (auto* pOtherPlayer : m_pWorld->GetPlayerManager())
        {
            if (pOtherPlayer == pPlayer)
                continue;

            NotifyPlayerJoined notify{};
            notify.PlayerId = pOtherPlayer->GetId();
            notify.Username = pOtherPlayer->GetUsername();

            auto& cellComponent = pOtherPlayer->GetCellComponent();
            notify.WorldSpaceId = cellComponent.WorldSpaceId;
            notify.CellId = cellComponent.Cell;

            notify.Level = pOtherPlayer->GetLevel();

            spdlog::debug("[GameServer] New notify player {:x} {}", notify.PlayerId, notify.Username.c_str());

            if (!Send(aConnectionId, notify))
            {
                spdlog::warn("Could not send the initial player roster to connection {:x}", aConnectionId);
                cancelJoin();
                return;
            }
        }

        auto modList = ModDiagnostics::FormatModEntriesPreview(acRequest->UserMods.ModList, 64);
        spdlog::info("New player '{}' [{:x}] connected with {} mods\n\t: {}", pPlayer->GetUsername().c_str(), aConnectionId, acRequest->UserMods.ModList.size(), modList.c_str());
        spdlog::info("Player [{:x}] protocol {} capabilities {:#x} negotiated {:#x} (0 = legacy client, no negotiation)", aConnectionId, acRequest->ProtocolVersion, acRequest->Capabilities, cNegotiated);
        m_pWorld->GetDispatcher().trigger(PlayerJoinEvent(pPlayer, acRequest->WorldSpaceId, acRequest->CellId, acRequest->PlayerTime));
    }
    else
    {
        spdlog::info("New player {:x} '{}' has a bad password, kicking.", aConnectionId, remoteAddress);
        sendKick(RT::kWrongPassword);
    }
}

void GameServer::UpdateSettings()
{
    NotifySettingsChange notify{};
    notify.Settings = GetSettings();

    SendToPlayers(notify);
}

GameServer::Uptime GameServer::GetUptime() const noexcept
{
    auto duration = std::chrono::high_resolution_clock::now() - m_startTime;
    auto weeks = std::chrono::duration_cast<std::chrono::weeks>(duration);
    duration -= weeks;
    auto days = std::chrono::duration_cast<std::chrono::days>(duration);
    duration -= days;
    auto hours = std::chrono::duration_cast<std::chrono::hours>(duration);
    duration -= hours;
    auto minutes = std::chrono::duration_cast<std::chrono::minutes>(duration);
    return {weeks.count(), days.count(), hours.count(), minutes.count()};
}

void GameServer::UpdateTitle() const
{
    const auto name = m_info.name.empty() ? "Private server" : m_info.name;
    const char* playerText = GetClientCount() <= 1 ? " player" : " players";

    const auto title = fmt::format("{} - {} {} - {} Ticks - " BUILD_BRANCH "@" BUILD_COMMIT, name.c_str(), GetClientCount(), playerText, GetTickRate());

#if TP_PLATFORM_WINDOWS
    SetConsoleTitleA(title.c_str());
#else
    std::cout << "\033]0;" << title << "\007";
#endif
}

Player* GameServer::GetAdminByUsername(const String& acUsername) const noexcept
{
    for (auto session : m_adminSessions)
    {
        if (auto* pPlayer = PlayerManager::Get()->GetByConnectionId(session))
        {
            if (pPlayer->GetUsername() == acUsername)
                return pPlayer;
        }
    }

    return nullptr;
}

Player const* GameServer::GetAdminByUsername(const String& acUsername) noexcept
{
    for (auto session : m_adminSessions)
    {
        if (auto const* pPlayer = PlayerManager::Get()->GetByConnectionId(session))
        {
            if (pPlayer->GetUsername() == acUsername)
                return pPlayer;
        }
    }

    return nullptr;
}

String GameServer::SanitizeUsername(const String& acUsername) const noexcept
{
    String username = acUsername;

    // space in username handling | "_" -> space
    std::ranges::replace(username, '_', ' ');

    return username;
}
