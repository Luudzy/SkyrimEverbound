
#include <Services/TransportService.h>
#include <LifecycleRecorder.h>
#include <ModDiagnostics.h>
#include <Protocol.h>
#include <SendBuffer.h>

#include <Events/ConnectedEvent.h>
#include <Events/ConnectionErrorEvent.h>
#include <Events/DisconnectedEvent.h>
#include <Events/UpdateEvent.h>

#include <Games/References.h>
#include <Games/TES.h>
#include <Forms/TESWorldSpace.h>
#include <Forms/TESObjectCELL.h>

#include <TimeManager.h>

#include <Forms/TESNPC.h>
#include <TiltedOnlinePCH.h>
#include <World.h>

#include <Messages/AuthenticationRequest.h>
#include <Messages/ServerMessageFactory.h>
#include <Messages/NotifySettingsChange.h>
#include <Packet.hpp>
#include <steam/isteamnetworkingutils.h>

#include <ScriptExtender.h>
#include <Services/DiscordService.h>

// #include <imgui_internal.h>

static constexpr wchar_t kMO2DllName[] = L"usvfs_x64.dll";

using TiltedPhoques::Packet;

TransportService::TransportService(World& aWorld, entt::dispatcher& aDispatcher) noexcept
    : m_world(aWorld)
    , m_dispatcher(aDispatcher)
{
    m_updateConnection = m_dispatcher.sink<UpdateEvent>().connect<&TransportService::HandleUpdate>(this);
    m_settingsChangeConnection = m_dispatcher.sink<NotifySettingsChange>().connect<&TransportService::HandleNotifySettingsChange>(this);
    m_connectedConnection = m_dispatcher.sink<ConnectedEvent>().connect<&TransportService::HandleConnected>(this);
    m_disconnectedConnection = m_dispatcher.sink<DisconnectedEvent>().connect<&TransportService::HandleDisconnected>(this);

    m_connected = false;

    auto handlerGenerator = [this](auto& x)
    {
        using T = typename std::remove_reference_t<decltype(x)>::Type;

        m_messageHandlers[T::Opcode] = [this](UniquePtr<ServerMessage>& apMessage)
        {
            const auto pRealMessage = TiltedPhoques::CastUnique<T>(std::move(apMessage));
            m_dispatcher.trigger(*pRealMessage);
        };

        return false;
    };

    ServerMessageFactory::Visit(handlerGenerator);

    // Override authentication response
    m_messageHandlers[AuthenticationResponse::Opcode] = [this](UniquePtr<ServerMessage>& apMessage)
    {
        const auto pRealMessage = TiltedPhoques::CastUnique<AuthenticationResponse>(std::move(apMessage));
        HandleAuthenticationResponse(*pRealMessage);
    };
}

bool TransportService::ConnectToServer(const std::string& acEndpoint, const std::string& acPassword) noexcept
{
    if (!Client::Connect(acEndpoint))
        return false;

    m_serverPassword = acPassword;
    return true;
}

bool TransportService::Send(const ClientMessage& acMessage, const TiltedPhoques::EPacketFlags aPacketFlags) const noexcept
{
    const SendOutcome result = SendWithOutcome(acMessage, aPacketFlags);
    if (result == SendOutcome::ExceedsMessageCapacity || result == SendOutcome::AllocationFailed)
    {
        spdlog::error("Message with opcode {} could not be serialized within the {} byte send limit",
                      static_cast<uint32_t>(acMessage.GetOpcode()), k_cbMaxSteamNetworkingSocketsMessageSizeSend);
    }
    return result == SendOutcome::Admitted;
}

TransportService::SendOutcome TransportService::SendWithOutcome(
    const ClientMessage& acMessage, const TiltedPhoques::EPacketFlags aPacketFlags) const noexcept
{
    static thread_local ScratchAllocator s_allocator(1 << 18);

    struct ScopedReset
    {
        ~ScopedReset() { s_allocator.Reset(); }
    } allocatorGuard;

    if (!IsConnected())
        return SendOutcome::Disconnected;

    const auto send = [&](const auto& acBuffer) noexcept
    {
        TiltedPhoques::PacketView packet(reinterpret_cast<char*>(acBuffer.GetData()), static_cast<uint32_t>(acBuffer.Size()));
        return Client::Send(&packet, aPacketFlags) ? SendOutcome::Admitted : SendOutcome::TransportRefused;
    };

    {
        SendBuffer::PacketBuffer buffer(acMessage, s_allocator, 1 << 16);
        if (buffer.IsComplete())
            return send(buffer);
    }

    SendBuffer::PacketBuffer buffer(acMessage, *Allocator::GetDefault(), k_cbMaxSteamNetworkingSocketsMessageSizeSend);
    if (!buffer.IsComplete())
        return buffer.ExceededCapacity() ? SendOutcome::ExceedsMessageCapacity : SendOutcome::AllocationFailed;

    return send(buffer);
}

void TransportService::OnConsume(const void* apData, uint32_t aSize)
{
    ServerMessageFactory factory;
    TiltedPhoques::ViewBuffer buf((uint8_t*)apData, aSize);
    Buffer::Reader reader(&buf);

    auto pMessage = factory.Extract(reader);
    if (!pMessage)
    {
        spdlog::error("Couldn't parse packet from server");
        return;
    }

    m_messageHandlers[pMessage->GetOpcode()](pMessage);
}

void TransportService::OnConnected()
{
    m_negotiatedCapabilities = 0;
    m_transferSessionToken = {};
    m_inventoryTransferActive.store(false, std::memory_order_release);
    Lifecycle::Recorder::Get().BeginSession();

    AuthenticationRequest request{};
    request.Version = BUILD_COMMIT;
    request.SKSEActive = IsScriptExtenderLoaded();
    request.MO2Active = GetModuleHandleW(kMO2DllName);
#if defined(TP_SKYRIM_1_6_1170)
    // The root-hit handlers are no-ops on this runtime (layout and dispatcher are verified for 1.7.104.0 only).
    request.Capabilities &= ~kCapEnvironmentalHit;
#endif

    request.Token = m_serverPassword;
    m_serverPassword = "";

    PlayerCharacter* pPlayer = PlayerCharacter::Get();

    // null if discord is not active
    // TODO: think about user opt out
    request.DiscordId = m_world.ctx().at<DiscordService>().GetUserId();
    auto* pNpc = Cast<TESNPC>(pPlayer->baseForm);
    if (pNpc)
    {
        request.Username = pNpc->fullName.value.AsAscii();
    }
    else
    {
        request.Username = "Some dragon boi";
    }

    auto* const cpModManager = ModManager::Get();

    for (auto* pMod : cpModManager->mods)
    {
        if (!pMod->IsLoaded())
            continue;

        auto& entry = request.UserMods.ModList.emplace_back();
        entry.Id = pMod->GetId();
        entry.IsLite = pMod->IsLite();
        entry.Filename = pMod->filename;
    }

    if (request.UserMods.ModList.size() > Mods::kMaxEntries)
    {
        spdlog::warn("Loaded plugin count ({}) exceeds protocol limit ({}); trailing plugins will be omitted",
                     request.UserMods.ModList.size(), Mods::kMaxEntries);
    }

    if (!pPlayer)
        return;

    auto& modSystem = m_world.GetModSystem();
    if (pPlayer->GetWorldSpace())
        modSystem.GetServerModId(pPlayer->GetWorldSpace()->formID, request.WorldSpaceId);

    if (pPlayer->parentCell)
        modSystem.GetServerModId(pPlayer->parentCell->formID, request.CellId);

    request.Level = pPlayer->GetLevel();

    if (auto* pGameTime = TimeData::Get())
    {
        if (pGameTime->TimeScale)
            request.PlayerTime.TimeScale = pGameTime->TimeScale->f;
        if (pGameTime->GameHour)
            request.PlayerTime.Time = pGameTime->GameHour->f;
        if (pGameTime->GameYear)
            request.PlayerTime.Year = pGameTime->GameYear->f;
        if (pGameTime->GameMonth)
            request.PlayerTime.Month = pGameTime->GameMonth->f;
        if (pGameTime->GameDay)
            request.PlayerTime.Day = pGameTime->GameDay->f;
    }

    if (!Send(request))
    {
        spdlog::error("The transport could not accept the authentication request");
        Close();
    }
}

void TransportService::OnDisconnected(EDisconnectReason aReason)
{
    m_serverPassword.clear();
    m_connected = false;

    m_negotiatedCapabilities = 0;
    m_transferSessionToken = {};
    m_inventoryTransferActive.store(false, std::memory_order_release);
    Lifecycle::Recorder::Get().Record(Lifecycle::Event::SessionEnd, Lifecycle::Phase::Point, Lifecycle::kUnknown, Lifecycle::kUnknown, 0, static_cast<uint32_t>(aReason));
    spdlog::warn("Disconnected from server {}", aReason);

    m_dispatcher.trigger(DisconnectedEvent());
}

void TransportService::OnUpdate()
{
}

double TransportService::GetMessageReceiveTime() const noexcept
{
    return static_cast<double>(GetCurrentMessageReceiveTime()) / 1000.0;
}

void TransportService::HandleUpdate(const UpdateEvent& acEvent) noexcept
{
    // Taken before polling, so that every message that arrived before this time gets handled by this update
    m_lastPollTime = static_cast<double>(SteamNetworkingUtils()->GetLocalTimestamp()) / 1000.0;

    Update();
}

void TransportService::HandleConnected(const ConnectedEvent& acEvent) noexcept
{
    m_localPlayerId = acEvent.PlayerId;
}

void TransportService::HandleDisconnected(const DisconnectedEvent& acEvent) noexcept
{
    m_localPlayerId = NULL;
}

void TransportService::HandleAuthenticationResponse(const AuthenticationResponse& acMessage) noexcept
{
    m_negotiatedCapabilities = 0;
    m_transferSessionToken = {};
    m_inventoryTransferActive.store(false, std::memory_order_release);
    using AR = AuthenticationResponse::ResponseType;
    if (acMessage.Type == AR::kAccepted)
    {
        m_negotiatedCapabilities = Protocol::NegotiateCapabilities(acMessage.Capabilities, kProtocolCapabilities);
        if ((m_negotiatedCapabilities & kCapInventoryTransfer) != 0 && acMessage.TransferSession.IsValid())
        {
            m_transferSessionToken = acMessage.TransferSession;
            m_inventoryTransferActive.store(true, std::memory_order_release);
        }
        else
        {
            m_negotiatedCapabilities &= ~kCapInventoryTransfer;
        }
        m_connected = true;

        m_world.SetServerSettings(acMessage.Settings);

        m_dispatcher.trigger(acMessage.UserMods);
        m_dispatcher.trigger(acMessage.Settings);
        m_dispatcher.trigger(ConnectedEvent(acMessage.PlayerId));
        return; // quit the function here.
    }

    // error finding

    TiltedPhoques::String ErrorInfo;

    ErrorInfo = "{";

    switch (acMessage.Type)
    {
    case AR::kWrongVersion:
    {
        const String cExpectedVersion = ModDiagnostics::EscapeJsonString(std::string_view(acMessage.Version.c_str(), acMessage.Version.size()));
        const String cLocalVersion = ModDiagnostics::EscapeJsonString(BUILD_COMMIT);
        ErrorInfo += "\"error\": \"wrong_version\", \"data\": {";
        ErrorInfo += fmt::format("\"expectedVersion\": \"{}\", \"version\": \"{}\"", cExpectedVersion.c_str(), cLocalVersion.c_str());
        ErrorInfo += "}";
        break;
    }
    case AR::kModsMismatch:
    {
        ErrorInfo += "\"error\": \"mods_mismatch\", \"data\": {\"mods\": [";
        bool first = true;
        for (const auto& m : acMessage.UserMods.ModList)
        {
            if (!first)
                ErrorInfo += ",";
            const String cFilename = ModDiagnostics::EscapeJsonString(std::string_view(m.Filename.c_str(), m.Filename.size()));
            ErrorInfo += fmt::format("[\"{}\",\"{}\"]", cFilename.c_str(), m.Id);
            first = false;
        }
        ErrorInfo += "]}";
        break;
    }
    case AR::kClientModsDisallowed:
    {
        ErrorInfo += "\"error\": \"client_mods_disallowed\", \"data\": { \"mods\": [";
        if (acMessage.SKSEActive)
            ErrorInfo += "\"SKSE\"";
        if (acMessage.MO2Active)
        {
            if (acMessage.SKSEActive)
                ErrorInfo += ",";
            ErrorInfo += "\"MO2\"";
        }
        ErrorInfo += "]}";
        break;
    }
    case AR::kWrongPassword:
    {
        ErrorInfo += "\"error\": \"wrong_password\"";
        break;
    }
    case AR::kServerFull:
    {
        ErrorInfo += "\"error\": \"server_full\"";
        break;
    }
    default: ErrorInfo += "\"error\": \"no_reason\""; break;
    }

    ErrorInfo += "}";

    ConnectionErrorEvent errorEvent;
    if (!ErrorInfo.empty())
    {
        spdlog::error(ErrorInfo.c_str());
        errorEvent.ErrorDetail = std::move(ErrorInfo);
    }

    m_dispatcher.trigger(errorEvent);
}

void TransportService::HandleNotifySettingsChange(const NotifySettingsChange& acMessage) noexcept
{
    m_world.SetServerSettings(acMessage.Settings);
    m_dispatcher.trigger(acMessage.Settings);
}
