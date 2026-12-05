#include <TiltedOnlinePCH.h>

#include <OverlayRenderHandler.hpp>
#include <DInputHook.hpp>

#include <Services/OverlayClient.h>
#include <Services/TransportService.h>

#include <Messages/SendChatMessageRequest.h>
#include <Messages/TeleportRequest.h>

#include <Events/SetTimeCommandEvent.h>

#include <World.h>

namespace
{
void SendOverlayReply(const CefRefPtr<CefFrame>& acFrame, const char* apEvent, const CefRefPtr<CefListValue>& acPayload)
{
    if (!acFrame)
        return;

    auto pReply = CefProcessMessage::Create("browser-event");
    auto pArguments = pReply->GetArgumentList();
    pArguments->SetString(0, apEvent);
    pArguments->SetList(1, acPayload);
    acFrame->SendProcessMessage(PID_RENDERER, pReply);
}

void SendPartyLaunchRejection(const CefRefPtr<CefFrame>& acFrame, const std::string& acStamp)
{
    if (!acFrame || acStamp.size() > 20)
        return;

    auto pPayload = CefListValue::Create();
    pPayload->SetString(0, acStamp);
    SendOverlayReply(acFrame, "launchPartyQueueRejected", pPayload);
}
}

OverlayClient::OverlayClient(World& aWorld, std::shared_ptr<OverlayCommands::Ingress> apIngress,
                             TiltedPhoques::OverlayRenderHandler* apHandler)
    : TiltedPhoques::OverlayClient(apHandler)
    , m_world(aWorld)
    , m_pIngress(std::move(apIngress))
{
}

OverlayClient::~OverlayClient() noexcept
{
}

void OverlayClient::ClearConnectRequest() noexcept
{
    m_connectRequest = 0;
}

bool OverlayClient::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefProcessId source_process, CefRefPtr<CefProcessMessage> message)
{
    if (message->GetName() != "ui-event")
        return false;

    uint64_t session = 0;
    if (!m_pIngress->WhileOpen([this, &session]() { session = m_world.GetRunner().CaptureSession(); }))
        return true;

    const auto pArguments = message->GetArgumentList();
    auto eventName = pArguments->GetString(0).ToString();
    const auto cRoute = OverlayCommands::Find(eventName);
    if (!cRoute)
        return true;

    if (cRoute->Where == OverlayCommands::Thread::CefInline)
    {
        ProcessOpenPlayGuide();
        return true;
    }

    CommandArguments arguments{};
    const auto pEventArgs = pArguments->GetList(1);
    const size_t cArgumentCount = pEventArgs ? pEventArgs->GetSize() : 0;
    if (eventName == "connect" && cArgumentCount > cRoute->PayloadSize)
        arguments.ConnectRequest = pEventArgs->GetInt(cRoute->PayloadSize);

    std::string rendererStamp;
    if (cRoute->Where == OverlayCommands::Thread::Session)
    {
        rendererStamp = cArgumentCount > cRoute->PayloadSize
            ? pEventArgs->GetString(cRoute->PayloadSize).ToString()
            : std::string{};
        if (eventName == "disconnect" && rendererStamp.empty() && cArgumentCount == 2)
            arguments.ConnectRequest = pEventArgs->GetInt(1);

        if (arguments.ConnectRequest <= 0 && !OverlayCommands::MatchesSession(rendererStamp, session))
        {
            if (eventName == "launchParty")
                SendPartyLaunchRejection(frame, rendererStamp);
            return true;
        }
    }

    const int cConnectRequest = arguments.ConnectRequest;
    if (pEventArgs)
    {
        const size_t cCount = std::min({cArgumentCount, cRoute->PayloadSize, OverlayCommands::kMaxArguments});
        for (size_t i = 0; i < cCount; ++i)
        {
            arguments.Ints[i] = pEventArgs->GetInt(i);
            if (pEventArgs->GetType(i) == VTYPE_STRING)
                arguments.Strings[i] = pEventArgs->GetString(i).ToString();
        }
    }

    CefRefPtr<OverlayClient> self(this);
    auto command = [self, name = eventName, arguments = std::move(arguments)]()
    {
        self->m_pIngress->WhileOpen([&]() { self->ExecuteCommand(name, arguments); });
    };

    bool queued = false;
    m_pIngress->WhileOpen([&]()
    {
        queued = OverlayCommands::Admit(cRoute->Where, m_world.GetRunner(), session, std::move(command));
    });
    if (!queued)
    {
        spdlog::warn("Overlay UI command '{}' was not queued", eventName);
        if (eventName == "connect" && cConnectRequest > 0)
        {
            auto pPayload = CefListValue::Create();
            pPayload->SetInt(0, cConnectRequest);
            SendOverlayReply(frame, "connectQueueRejected", pPayload);
        }
        else if (eventName == "launchParty")
            SendPartyLaunchRejection(frame, rendererStamp);
    }

    return true;
}

void OverlayClient::ExecuteCommand(const std::string& acName, const CommandArguments& acArguments) noexcept
{
    if (acName == "connect")
        ProcessConnectMessage(acArguments);
    else if (acName == "disconnect")
    {
        if (acArguments.ConnectRequest == 0 || OverlayCommands::MatchesConnectRequest(acArguments.ConnectRequest, m_connectRequest))
            m_world.GetTransport().Close();
    }
    else if (acName == "revealPlayers")
        ProcessRevealPlayersMessage();
    else if (acName == "sendMessage")
        ProcessChatMessage(acArguments);
    else if (acName == "setTime")
        ProcessSetTimeCommand(acArguments);
    else if (acName == "launchParty")
        m_world.GetPartyService().CreateParty();
    else if (acName == "leaveParty")
        m_world.GetPartyService().LeaveParty();
    else if (acName == "createPartyInvite")
        m_world.GetPartyService().CreateInvite(static_cast<uint32_t>(acArguments.Ints[0]));
    else if (acName == "acceptPartyInvite")
        m_world.GetPartyService().AcceptInvite(static_cast<uint32_t>(acArguments.Ints[0]));
    else if (acName == "kickPartyMember")
        m_world.GetPartyService().KickPartyMember(static_cast<uint32_t>(acArguments.Ints[0]));
    else if (acName == "changePartyLeader")
        m_world.GetPartyService().ChangePartyLeader(static_cast<uint32_t>(acArguments.Ints[0]));
    else if (acName == "teleportToPlayer")
        ProcessTeleportMessage(acArguments);
    else if (acName == "toggleDebugUI")
        ProcessToggleDebugUI();
    else
        spdlog::warn("OverlayClient: no game-thread handler for UI command '{}'", acName);
}

void OverlayClient::ProcessConnectMessage(const CommandArguments& acArguments)
{
    std::string baseIp = acArguments.Strings[0];
    if (baseIp == "localhost")
    {
        baseIp = "127.0.0.1";
    }

    uint16_t port = acArguments.Ints[1] ? static_cast<uint16_t>(acArguments.Ints[1]) : 10578;
    const std::string& password = acArguments.Strings[2];

    std::string endpoint = baseIp + ":" + std::to_string(port);

    auto& transport = m_world.GetTransport();
    transport.SetServerPassword(password);
    if (transport.Connect(endpoint))
        m_connectRequest = acArguments.ConnectRequest;
}

void OverlayClient::ProcessRevealPlayersMessage()
{
    SetUIVisible(false);
    m_world.GetMagicService().StartRevealingOtherPlayers();
}

void OverlayClient::ProcessChatMessage(const CommandArguments& acArguments)
{
    const std::string& contents = acArguments.Strings[1];
    if (!contents.empty())
    {
        SendChatMessageRequest messageRequest;
        messageRequest.MessageType = static_cast<ChatMessageType>(acArguments.Ints[0]);
        messageRequest.ChatMessage = contents;

        spdlog::info("Send chat message of type {}: '{}' ", messageRequest.MessageType, contents);

        m_world.GetTransport().Send(messageRequest);
    }
}

void OverlayClient::ProcessSetTimeCommand(const CommandArguments& acArguments)
{
    const uint8_t hours = static_cast<uint8_t>(acArguments.Ints[0]);
    const uint8_t minutes = static_cast<uint8_t>(acArguments.Ints[1]);
    const uint32_t senderId = m_world.GetTransport().GetLocalPlayerId();
    m_world.GetDispatcher().trigger(SetTimeCommandEvent(hours, minutes, senderId));
}

void OverlayClient::ProcessTeleportMessage(const CommandArguments& acArguments)
{
    TeleportRequest request{};
    request.PlayerId = static_cast<uint32_t>(acArguments.Ints[0]);

    m_world.GetTransport().Send(request);
}

void OverlayClient::ProcessToggleDebugUI()
{
    m_world.GetDebugService().m_showDebugStuff = !m_world.GetDebugService().m_showDebugStuff;
}

void OverlayClient::ProcessOpenPlayGuide()
{
    ShellExecuteW(nullptr, L"open", LR"(https://wiki.tiltedphoques.com/tilted-online/general-information/playguide)", nullptr, nullptr, SW_SHOWNORMAL);
}

void OverlayClient::SetUIVisible(bool aVisible) noexcept
{
    auto pRenderer = GetOverlayRenderHandler();
    if (!pRenderer)
        return;

    TiltedPhoques::DInputHook::Get().SetEnabled(aVisible);
    m_world.GetOverlayService().SetActive(aVisible);
    pRenderer->SetCursorVisible(aVisible);
}
