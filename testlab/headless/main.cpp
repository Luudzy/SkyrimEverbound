#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>

#ifdef _WIN32
#include <Windows.h>
#endif

#include <EncodingPch.h>
#include <BuildInfo.h>
#include <Client.hpp>
#include <Packet.hpp>
#include <Messages/AuthenticationRequest.h>
#include <Messages/AuthenticationResponse.h>
#include <Messages/AssignCharacterRequest.h>
#include <Messages/AssignCharacterResponse.h>
#include <Messages/RequestActorValueChanges.h>
#include <Messages/AssignObjectsRequest.h>
#include <Messages/AssignObjectsResponse.h>
#include <Messages/CharacterSpawnRequest.h>
#include <Messages/NotifyInventoryChanges.h>
#include <Messages/RequestInventorySnapshot.h>
#include <Messages/NotifyInventorySnapshot.h>
#include <Messages/InventoryCorrectionApplied.h>
#include <Messages/InventoryTransfer.h>
#include <Protocol.h>
#include <Messages/NotifyOwnershipTransfer.h>
#include <Messages/RequestInventoryChanges.h>
#include <Messages/NotifyInventoryChanges.h>
#include <Messages/RequestHealthChangeBroadcast.h>
#include <Messages/RequestDeathStateChange.h>
#include <Messages/ShiftGridCellRequest.h>
#include <Messages/RequestOwnershipTransfer.h>
#include <Messages/DrawWeaponRequest.h>
#include <Messages/RequestActionEvents.h>
#include <Messages/SetTimeCommandRequest.h>
#include <Messages/NotifySetTimeResult.h>
#include <Messages/NotifyServerShutdown.h>
#include <Messages/RequestQuestUpdate.h>
#include <Messages/PartyCreateRequest.h>
#include <Messages/NotifyQuestUpdate.h>
#include <Messages/ClientReferencesMoveRequest.h>
#include <Messages/ServerReferencesMoveRequest.h>
#include <Messages/EnterInteriorCellRequest.h>
#include <Messages/EnterExteriorCellRequest.h>
#include <Messages/SendChatMessageRequest.h>
#include <Messages/NotifyChatMessageBroadcast.h>
#include <Messages/NotifyRemoveCharacter.h>
#include <Messages/NotifyActionEvents.h>
#include <Messages/NotifyHealthChangeBroadcast.h>
#include <Messages/AddTargetRequest.h>
#include <Messages/NotifyAddTarget.h>
#include <Messages/PartyInviteRequest.h>
#include <Messages/NotifyPartyInvite.h>
#include <Messages/PartyAcceptInviteRequest.h>
#include <Messages/PartyChangeLeaderRequest.h>
#include <Messages/PartyLeaveRequest.h>
#include <Messages/NotifyPartyInfo.h>
#include <Messages/NotifyPartyLeft.h>
#include <Messages/NotifyPlayerJoined.h>
#include <Messages/TeleportCommandRequest.h>
#include <Messages/TeleportCommandResponse.h>
#include <Messages/PlayerRespawnRequest.h>
#include <Messages/NotifyPlayerRespawn.h>
#include <Messages/RequestDeathStateChange.h>
#include <Messages/ActivateRequest.h>
#include <Messages/NotifyActivate.h>
#include <Messages/LockChangeRequest.h>
#include <Messages/NotifyLockChange.h>
#include <Messages/ScriptAnimationRequest.h>
#include <Messages/NotifyScriptAnimation.h>
#include <vector>
#include <TiltedCore/Serialization.hpp>
#include <Messages/ServerMessageFactory.h>
#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/ViewBuffer.hpp>
#include <TiltedCore/ScratchAllocator.hpp>

using namespace TiltedPhoques;

static const char* ResponseTypeToStr(AuthenticationResponse::ResponseType t)
{
    using RT = AuthenticationResponse::ResponseType;
    switch (t)
    {
    case RT::kAccepted: return "kAccepted";
    case RT::kWrongVersion: return "kWrongVersion";
    case RT::kModsMismatch: return "kModsMismatch";
    case RT::kClientModsDisallowed: return "kClientModsDisallowed";
    case RT::kWrongPassword: return "kWrongPassword";
    case RT::kServerFull: return "kServerFull";
    default: return "kUnknown";
    }
}

static const char* DisconnectReasonToStr(Client::EDisconnectReason r)
{
    switch (r)
    {
    case Client::kTimeout: return "kTimeout";
    case Client::kLocalProblem: return "kLocalProblem";
    case Client::kKicked: return "kKicked";
    case Client::kCannotResolve: return "kCannotResolve";
    case Client::kAborted: return "kAborted";
    case Client::kNormal: return "kNormal";
    default: return "kUnknown";
    }
}

// STAB-002 / A-14: a ClientReferencesMoveRequest whose element count claims 2^40 entries but carries none.
struct OversizedCountMove final : ClientMessage
{
    OversizedCountMove() : ClientMessage(ClientReferencesMoveRequest::Opcode) {}
    void SerializeRaw(Buffer::Writer& aWriter) const noexcept override
    {
        Serialization::WriteVarInt(aWriter, 1);              // Tick
        Serialization::WriteVarInt(aWriter, 1ull << 40);     // count (forged)
    }
    void DeserializeRaw(Buffer::Reader&) noexcept override {}
};

// EVB-NET-01 N5: an arbitrary byte body sent under a chosen opcode, used to forge malformed packets.
struct RawBodyMessage final : ClientMessage
{
    RawBodyMessage(ClientOpcode aOpcode, std::vector<uint8_t> aBody) : ClientMessage(aOpcode), m_body(std::move(aBody)) {}
    void SerializeRaw(Buffer::Writer& aWriter) const noexcept override
    {
        for (const auto b : m_body)
            aWriter.WriteBits(b, 8);
    }
    void DeserializeRaw(Buffer::Reader&) noexcept override {}
    std::vector<uint8_t> m_body;
};

// EVB-NET-01 N5a: RequestActionEvents whose animation-variable counts claim 2^35 booleans but carry no bitmap.
struct ForgedActionEvents final : ClientMessage
{
    ForgedActionEvents() : ClientMessage(RequestActionEvents::Opcode) {}
    void SerializeRaw(Buffer::Writer& aWriter) const noexcept override
    {
        Serialization::WriteVarInt(aWriter, 1);            // one actor
        Serialization::WriteVarInt(aWriter, 1);            // server id
        Serialization::WriteVarInt(aWriter, 1);            // one action
        aWriter.WriteBits(1u << 7, 8);                     // flags: kVariables
        Serialization::WriteVarInt(aWriter, 0);            // tick diff
        Serialization::WriteVarInt(aWriter, 1ull << 35);   // booleans (forged)
        Serialization::WriteVarInt(aWriter, 0);            // integers
        Serialization::WriteVarInt(aWriter, 0);            // floats
        Serialization::WriteString(aWriter, TiltedPhoques::String{});
    }
    void DeserializeRaw(Buffer::Reader&) noexcept override {}
};

static size_t ExpectedQerAssignResponses(const std::string& kind) noexcept
{
    if (kind == "health-edges")
        return 5;
    if (kind == "restart" || kind == "health-state")
        return 3;
    if (kind == "respawn" || kind == "stale" || kind == "scope-hold" || kind == "state" || kind == "interact-owner" || kind == "health-missing-key")
        return 2;
    return 1;
}

static int64_t ReadProfileCounter() noexcept
{
#ifdef _WIN32
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return counter.QuadPart;
#else
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}

class HeadlessClient final : public Client
{
public:
    HeadlessClient(std::string mode, std::string password)
        : m_mode(std::move(mode))
        , m_password(std::move(password))
    {
    }

    bool SendMsg(const ClientMessage& acMessage, EPacketFlags aFlags = kReliable)
    {
        static thread_local ScratchAllocator s_allocator(1 << 18);
        struct ScopedReset { ~ScopedReset() { s_allocator.Reset(); } } guard;

        if (!IsConnected())
            return false;

        ScopedAllocator _{s_allocator};
        Buffer buffer(1 << 16);
        Buffer::Writer writer(&buffer);
        writer.WriteBits(0, 8);
        acMessage.Serialize(writer);

        PacketView packet(reinterpret_cast<char*>(buffer.GetWriteData()), writer.Size());
        return Client::Send(&packet, aFlags);
    }

    static constexpr size_t kProfileTraceCapacity = 4096;

    void RecordProfileBatch(uint64_t aTick, int64_t aCounter)
    {
        if (m_profileTrace.size() == kProfileTraceCapacity)
        {
            m_profileTraceOverflow = true;
            return;
        }
        m_profileTrace.emplace_back(aTick, aCounter);
    }

    struct ProfileOwnershipSample
    {
        uint32_t actorId;
        uint32_t epoch;
        int64_t counter;
        uint32_t ownerId = 0;
    };

    void AdvanceProfileHandoff()
    {
        if (m_profileReleaseFile.empty())
            return;

        if (m_profileReadyRound == m_profileRound)
        {
            auto releaseFile = m_profileReleaseFile;
            if (m_profileRound != 0)
                releaseFile += "." + std::to_string(m_profileRound + 1);
            std::error_code error;
            if (!std::filesystem::exists(releaseFile, error))
                return;

            ++m_profileRound;
            std::erase_if(m_assignResponses, [this](const auto& acActor) {
                // A new grant can arrive before this client sees the round's release file.
                if (acActor.ownershipEpoch != m_profileRound)
                    return false;
                const int64_t cCounter = ReadProfileCounter();
                ReleaseMovementActor(acActor.serverId, acActor.ownershipEpoch);
                m_profileReleases.push_back({acActor.serverId, acActor.ownershipEpoch, cCounter});
                return true;
            });
        }

        const uint32_t cNewEpoch = m_profileRound + 1;
        const auto cReady = std::count_if(m_profileGrants.begin(), m_profileGrants.end(), [this, cNewEpoch](const auto& acGrant) {
            return acGrant.epoch == cNewEpoch &&
                (acGrant.ownerId == m_profilePlayerId || m_profileFirstMoves.contains({acGrant.actorId, cNewEpoch}));
        });
        if (cReady == m_claimId)
        {
            m_profileReadyRound = m_profileRound;
            std::cout << "[client] PROFILE_HANDOFF_READY round=" << m_profileReadyRound << '\n' << std::flush;
        }
    }

    void SendProfileMovement()
    {
        if (m_assignResponses.empty() || !GetClock().IsSynchronized())
            return;
        ClientReferencesMoveRequest request;
        request.Tick = GetClock().GetCurrentTick();
        for (const auto& actor : m_assignResponses)
        {
            auto& movement = request.Updates[actor.serverId];
            movement.CellId = {0, 0x9644u};
            movement.Position = glm::vec3(static_cast<float>(request.Tick % 500), static_cast<float>(actor.cookie), 0.f);
            request.OwnershipEpochs[actor.serverId] = actor.ownershipEpoch;
        }
        const int64_t cCounter = ReadProfileCounter();
        if (SendMsg(request, kUnreliableNoNagle) && m_mode == "replication-source" && m_profileRound == 0)
            RecordProfileBatch(request.Tick, cCounter);
    }

    // EVB_CLIENT_VERSION overrides the announced version (lets the same client talk to a saved v1.8.4 baseline server).
    static std::string ClientVersion()
    {
        const char* pOverride = std::getenv("EVB_CLIENT_VERSION");
        return (pOverride && *pOverride) ? std::string(pOverride) : std::string(BUILD_COMMIT);
    }

    AuthenticationRequest MakeAuthRequest(const std::string& version, const std::string& username)
    {
        AuthenticationRequest req{};
        req.Version = version.c_str();
        req.SKSEActive = false;
        req.MO2Active = false;
        req.Token = m_password.c_str();
        req.DiscordId = 0;
        req.Username = username.c_str();
        if (m_mode.rfind("legacy-", 0) == 0)
        {
            // A peer from before protocol v3: announces nothing, so the server applies the legacy compatibility policy.
            req.ProtocolVersion = 0;
            req.Capabilities = 0;
        }
        const bool cIsTransferMode = m_mode.rfind("inv-transfer-", 0) == 0;
        if (m_mode != "inv-origin-burst" && m_mode != "inv-origin-converge" && m_mode != "valid" && !cIsTransferMode)
            req.Capabilities &= ~(kCapCausalInventoryCorrection | kCapInventoryCorrectionRevision | kCapInventoryTransfer);
        req.WorldSpaceId = GameId{0, 0x3C}; // Tamriel
        req.CellId = GameId{0, 0x9644};
        if (m_mode.rfind("health-far:", 0) == 0)
        {
            // A sender that cannot see the target: another worldspace.
            req.WorldSpaceId = GameId{0, 0x3D};
            req.CellId = GameId{0, 0x1234};
        }
        req.Level = 1;
        req.PlayerTime.TimeScale = 20.0f;
        req.PlayerTime.Time = 12.0f;
        req.PlayerTime.Day = 17;
        req.PlayerTime.Month = 7;
        req.PlayerTime.Year = 201;
        return req;
    }

    AssignCharacterRequest MakeNpcAssignRequest(uint32_t cookie, uint32_t refBaseId, uint32_t formBaseId)
    {
        AssignCharacterRequest req{};
        req.Cookie = cookie;
        req.ReferenceId = GameId{0, refBaseId};
        req.FormId = GameId{0, formBaseId};
        req.CellId = GameId{0, 0x9644};
        req.WorldSpaceId = GameId{0, 0x3C};
        return req;
    }

    bool IsMovementOrderMode() const { return m_mode == "movement-order" || m_mode == "legacy-movement-order"; }

    void SendMovement(uint32_t aServerId, uint64_t aTick, float aPosition, std::optional<uint32_t> aEpoch, GameId aCell = {0, 0x9644u}, GameId aWorldSpace = {})
    {
        ClientReferencesMoveRequest snapshot;
        snapshot.Tick = aTick;
        auto& movement = snapshot.Updates[aServerId];
        movement.CellId = aCell;
        movement.WorldSpaceId = aWorldSpace;
        movement.Position = glm::vec3(aPosition, 0.f, 0.f);
        if (aEpoch)
            snapshot.OwnershipEpochs[aServerId] = *aEpoch;
        SendMsg(snapshot); // Reliable delivery makes the injected arrival order deterministic.
    }

    void ReleaseMovementActor(uint32_t aServerId, uint32_t aEpoch)
    {
        RequestOwnershipTransfer request{};
        request.ServerId = aServerId;
        request.OwnershipEpoch = aEpoch;
        request.Reason = OwnershipReleaseReason::Relinquish;
        SendMsg(request);
    }

    // QER pilot modes: "qer-<kind>:<alias>:<localRefHex>:<npcBaseHex>[:<questFormHex>]", kind = reg | hold | restart | respawn.
    uint32_t m_qerAlias{0};
    uint32_t m_qerRef{0};
    uint32_t m_qerBase{0};
    uint32_t m_qerQuest{0x2610C};
    bool IsQerMode() const { return m_mode.rfind("qer-", 0) == 0; }
    bool IsQerReplicaOwner() const { return m_mode.starts_with("qer-replica-hold"); }
    std::string QerKind() const { return m_mode.substr(4, m_mode.find(':') - 4); }
    void ParseQerMode()
    {
        std::vector<std::string> parts;
        std::stringstream ss(m_mode);
        std::string token;
        while (std::getline(ss, token, ':'))
            parts.push_back(token);
        if (parts.size() >= 4)
        {
            m_qerAlias = static_cast<uint32_t>(std::stoul(parts[1]));
            m_qerRef = static_cast<uint32_t>(std::stoul(parts[2], nullptr, 16));
            m_qerBase = static_cast<uint32_t>(std::stoul(parts[3], nullptr, 16));
        }
        if (parts.size() >= 5)
            m_qerQuest = static_cast<uint32_t>(std::stoul(parts[4], nullptr, 16));
    }
    void RegisterQerActor()
    {
        m_sentAssign = true;
        ParseQerMode();
        const bool deadFirst = QerKind() == "respawn" || QerKind() == "stale" || QerKind() == "replica-hold-retired";
        std::cout << "[client] QER register alias=" << m_qerAlias << " ref=" << std::hex << m_qerRef << " base=" << m_qerBase
                  << std::dec << " kind=" << QerKind() << '\n' << std::flush;
        if (QerKind() == "scope-hold")
            SendQuestState(RequestQuestUpdate::Started);
        SendMsg(MakeQerRequest(501, deadFirst));
        if (IsQerReplicaOwner())
        {
            auto ordinary = MakeNpcAssignRequest(506, 0x22345u, 0x6789u);
            ordinary.WorldSpaceId = {};
            SendMsg(ordinary);
        }
    }

    AssignCharacterRequest MakeQerRequest(uint32_t cookie, bool dead)
    {
        auto req = MakeDynamicAssignRequest(cookie, m_qerRef, m_qerBase);
        req.QuestId = GameId{0, m_qerQuest};
        req.QuestAliasId = m_qerAlias;
        req.CurrentActorData.IsDead = dead;
        if (IsQerReplicaOwner() || QerKind() == "interact-owner" || QerKind() == "party-lifecycle-host" ||
            QerKind() == "health-state" || QerKind() == "health-edges" || QerKind() == "health-missing-key")
            req.WorldSpaceId = {};
        if (QerKind() == "health-state" || QerKind() == "health-edges")
        {
            req.CurrentActorData.InitialActorValues.ActorValuesList[24] = 100.f;
            req.CurrentActorData.InitialActorValues.ActorMaxValuesList[24] = 100.f;
        }
        if (QerKind() == "state" || QerKind() == "interact-owner")
        {
            req.CurrentActorData.InitialInventory.Entries.push_back(MakeGoldEntry(5));
            req.CurrentActorData.InitialActorValues.ActorValuesList[24] = 100.f;
        }
        return req;
    }
    void SendQuestState(uint8_t status)
    {
        RequestQuestUpdate q{};
        q.Id = GameId{0, m_qerQuest};
        q.Stage = 0;
        q.Status = status;
        q.ClientQuestType = 1; // not none/misc
        SendMsg(q);
    }

    // Script-created (temporary) reference: ModId 0xFFFFFFFF, BaseId is the creating client's local ref id.
    AssignCharacterRequest MakeDynamicAssignRequest(uint32_t cookie, uint32_t localRefId, uint32_t npcBaseId)
    {
        AssignCharacterRequest req{};
        req.Cookie = cookie;
        req.ReferenceId = GameId{0xFFFFFFFFu, localRefId};
        req.FormId = GameId{0, npcBaseId};
        req.CellId = GameId{0, 0x9644};
        req.WorldSpaceId = GameId{0, 0x3C};
        return req;
    }

    // AUD-NPC-01: the creator's description of its script-created actor (alive, 5 gold), in the shared interior cell.
    AssignCharacterRequest MakeDynAdoptRequest(uint32_t cookie, uint32_t localRefId = 0xEF1u)
    {
        auto req = MakeDynamicAssignRequest(cookie, localRefId, 0xAA901u);
        req.WorldSpaceId = {};
        req.CurrentActorData.IsDead = false;
        req.CurrentActorData.InitialInventory.Entries.push_back(MakeGoldEntry(5));
        return req;
    }

    AssignCharacterRequest MakePlayerAssignRequest(uint32_t cookie)
    {
        AssignCharacterRequest req{};
        req.Cookie = cookie;
        req.ReferenceId = GameId{0, 0x14};
        req.FormId = GameId{0, 0};
        req.CellId = GameId{0, 0x9644};
        req.WorldSpaceId = GameId{0, 0x3C};
        return req;
    }

    static Inventory::Entry MakeGoldEntry(int32_t count)
    {
        Inventory::Entry e{};
        e.BaseId = GameId{0, 0xFu};
        e.Count = count;
        return e;
    }

    static int32_t SumGold(const Inventory& inv)
    {
        int32_t total = 0;
        for (const auto& e : inv.Entries)
        {
            if (e.BaseId == GameId{0, 0xFu})
                total += e.Count;
        }
        return total;
    }

    static ObjectData MakeTestObject(uint32_t baseId, int32_t initialGold)
    {
        ObjectData obj{};
        obj.Id = GameId{0, baseId};
        obj.CellId = GameId{0, 0x9644};
        obj.WorldSpaceId = GameId{0, 0x3C};
        obj.IsContainer = true;
        if (initialGold != 0)
            obj.CurrentInventory.Entries.push_back(MakeGoldEntry(initialGold));
        return obj;
    }

    uint64_t m_dupOpId{0};

    void SendInvDelta(uint32_t serverId, uint32_t epoch, int32_t count, uint64_t opId = 0)
    {
        RequestInventoryChanges req{};
        req.OperationId = opId;
        req.ServerId = serverId;
        req.OwnershipEpoch = epoch;
        req.Item = MakeGoldEntry(count);
        req.Drop = false;
        req.UpdateClients = true;
        SendMsg(req);
    }

    void OnConnected() override
    {
        m_connected = true;
        std::cout << "[client] OnConnected() fired (BUILD_COMMIT=" << BUILD_COMMIT << ")\n" << std::flush;

        if (m_mode == "wrong-version")
        {
            auto req = MakeAuthRequest("v0.0.0-incompatible", "HeadlessWrongVer");
            std::cout << "[client] Sending AuthenticationRequest (Version=" << req.Version.c_str() << ")\n" << std::flush;
            SendMsg(req);
        }
        else if (m_mode == "forge-auth")
        {
            // Serialize a valid request, then overwrite 5 bytes at m_forgeOffset with a ~2^35 VarInt so whichever
            // length/count field lives there is forged. Pre-authentication.
            auto req = MakeAuthRequest(ClientVersion(), "HeadlessForge");
            Buffer buffer(1 << 12);
            Buffer::Writer writer(&buffer);
            req.Serialize(writer);
            const size_t written = writer.GetBytePosition() + (writer.GetBitPosition() % 8 ? 1 : 0);
            std::vector<uint8_t> body(buffer.GetData() + 1, buffer.GetData() + written);
            for (size_t i = 0; i < 4 && m_forgeOffset + i < body.size(); ++i)
                body[m_forgeOffset + i] = 0xFF;
            if (m_forgeOffset + 4 < body.size())
                body[m_forgeOffset + 4] = 0x7F;
            std::cout << "[client] Sending FORGED AuthenticationRequest, offset=" << m_forgeOffset << " of " << body.size() << '\n' << std::flush;
            SendMsg(RawBodyMessage{kAuthenticationRequest, std::move(body)});
            m_sentBig = true;
        }
        else
        {
            const char* username = (m_mode == "movement-cell-owner-tp") ? "TpTarget" : "HeadlessProbe";
            auto req = MakeAuthRequest(ClientVersion(), username);
            std::cout << "[client] Sending AuthenticationRequest #1 (Version=" << req.Version.c_str() << ")\n" << std::flush;
            SendMsg(req);
        }
    }

    void OnConsume(const void* apData, uint32_t aSize) override
    {
        ServerMessageFactory factory;
        ViewBuffer buf(static_cast<uint8_t*>(const_cast<void*>(apData)), aSize);
        Buffer::Reader reader(&buf);

        auto pMessage = factory.Extract(reader);
        if (!pMessage)
        {
            std::cout << "[client] OnConsume: failed to parse packet (" << aSize << " bytes)\n" << std::flush;
            return;
        }

        const auto opcode = pMessage->GetOpcode();
        if (opcode == kNotifyOwnershipTransfer && !m_profileReleaseFile.empty())
        {
            const int64_t cCounter = ReadProfileCounter();
            const auto pGrant = CastUnique<NotifyOwnershipTransfer>(std::move(pMessage));
            if (m_profileGrants.size() == kProfileTraceCapacity)
            {
                m_profileTraceOverflow = true;
                return;
            }
            m_profileGrants.push_back({pGrant->ServerId, pGrant->OwnershipEpoch, cCounter, pGrant->OwnerPlayerId});
            std::erase_if(m_assignResponses, [&pGrant](const auto& acActor) { return acActor.serverId == pGrant->ServerId; });
            if (pGrant->OwnerPlayerId == m_profilePlayerId)
            {
                m_assignResponses.push_back({pGrant->ServerId, pGrant->ServerId, pGrant->OwnershipEpoch, true});
                m_profileGrantedThisUpdate = true;
            }
            return;
        }

        if (opcode == kServerReferencesMoveRequest && (m_mode == "replication-observer" || !m_profileReleaseFile.empty()))
        {
            const int64_t cDecodedAt = ReadProfileCounter();
            const auto pSnapshot = CastUnique<ServerReferencesMoveRequest>(std::move(pMessage));
            if (m_mode == "replication-observer" && m_profileRound == 0 && pSnapshot->Updates.size() == static_cast<size_t>(m_claimId))
                RecordProfileBatch(pSnapshot->Tick, cDecodedAt);
            if (!m_profileReleaseFile.empty())
            {
                for (const auto& [id, epoch] : pSnapshot->OwnershipEpochs)
                {
                    // Epoch one belongs to the steady phase. Each handoff advances it once.
                    if (epoch <= 1)
                        continue;
                    if (m_profileFirstMoves.size() == kProfileTraceCapacity)
                    {
                        m_profileTraceOverflow = true;
                        break;
                    }
                    m_profileFirstMoves.try_emplace(std::make_pair(id, epoch), cDecodedAt);
                }
            }
            if (!m_profileReady)
            {
                for (const auto& [id, movement] : pSnapshot->Updates)
                    m_profileSeen.insert(id);
                if (m_profileSeen.size() >= static_cast<size_t>(m_claimId))
                {
                    m_profileReady = true;
                    std::cout << "[client] PROFILE_OBSERVED actors=" << m_profileSeen.size() << '\n' << std::flush;
                }
            }
            return;
        }

        std::cout << "[client] OnConsume: ServerOpcode=" << static_cast<int>(opcode) << " (" << aSize << " bytes)\n" << std::flush;

        if (opcode == kNotifyServerShutdown)
        {
            auto pNotice = CastUnique<NotifyServerShutdown>(std::move(pMessage));
            m_receivedShutdown = true;
            m_profileShutdownUntil = std::chrono::steady_clock::now() + m_profileShutdownHold;
            std::cout << "[client] ServerShutdownNotice grace_ms=" << pNotice->GraceMs << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifyChatMessageBroadcast && (m_mode == "broadcast-sender" || m_mode == "broadcast-observer"))
        {
            auto pChat = CastUnique<NotifyChatMessageBroadcast>(std::move(pMessage));
            if (pChat->MessageType == kGlobalChat)
                std::cout << "[client] BroadcastProbe " << pChat->PlayerName << ' ' << pChat->ChatMessage << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifySettingsChange)
        {
            auto pSettings = CastUnique<NotifySettingsChange>(std::move(pMessage));
            std::cout << "[client] SettingsChanged ProtagonistMode=" << pSettings->Settings.ProtagonistMode << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifyQuestUpdate)
        {
            auto pQuest = CastUnique<NotifyQuestUpdate>(std::move(pMessage));
            std::cout << "[client] QuestUpdateReceived stage=" << pQuest->Stage << " status=" << static_cast<int>(pQuest->Status) << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifySetTimeResult)
        {
            auto pRes = CastUnique<NotifySetTimeResult>(std::move(pMessage));
            m_setTimeResult = static_cast<int>(pRes->Result);
            std::cout << "[client] SetTimeResult=" << (pRes->Result == NotifySetTimeResult::SetTimeResult::kSuccess ? "kSuccess" : "kNoPermission") << "\n" << std::flush;
            return;
        }

        if (opcode == kAuthenticationResponse)
        {
            auto pResp = CastUnique<AuthenticationResponse>(std::move(pMessage));
            m_gotAuthResponse = true;
            m_negotiatedCapabilities = Protocol::NegotiateCapabilities(pResp->Capabilities, kProtocolCapabilities);
            m_transferSession = pResp->TransferSession;
            m_authResponseTime = std::chrono::steady_clock::now();
            std::cout << "[client] AuthenticationResponse: Type=" << ResponseTypeToStr(pResp->Type)
                      << " Version=" << pResp->Version.c_str()
                      << " PlayerId=" << pResp->PlayerId
                      << " Capabilities=0x" << std::hex << m_negotiatedCapabilities << std::dec
                      << " TransferSession=" << m_transferSession.SessionId
                      << " ModsCount=" << pResp->UserMods.ModList.size()
                      << " Difficulty=" << pResp->Settings.Difficulty << " ProtagonistMode=" << pResp->Settings.ProtagonistMode
                      << "\n" << std::flush;

            if (pResp->Type == AuthenticationResponse::ResponseType::kAccepted && m_mode.rfind("inv-transfer-", 0) == 0)
            {
                if (m_mode == "inv-transfer-recover" && !m_profileReleaseFile.empty())
                {
                    FILE* fp = std::fopen(m_profileReleaseFile.string().c_str(), "r");
                    if (fp)
                    {
                        unsigned long long sid = 0, sh = 0, sl = 0, op = 0;
                        unsigned int srcId = 0, srcEp = 0, dstId = 0, dstEp = 0, qty = 1;
                        if (std::fscanf(fp, "%llu %llu %llu %llu %u %u %u %u %u", &sid, &sh, &sl, &op, &srcId, &srcEp, &dstId, &dstEp, &qty) == 9)
                        {
                            RequestInventoryTransferRecovery rec{};
                            rec.OriginalSession = {sid, sh, sl};
                            rec.OriginalRequest.Transfer = {sid, op, {srcId, srcEp}, {dstId, dstEp}};
                            rec.OriginalRequest.Stack = MakeGoldEntry(0);
                            rec.OriginalRequest.Quantity = qty;
                            SendMsg(rec);
                            std::cout << "[client] TRANSFER_RECOVERY_SENT sid=" << sid << " op=" << op << '\n' << std::flush;
                        }
                        std::fclose(fp);
                    }
                }
                else
                {
                    EnterInteriorCellRequest enter{};
                    enter.CellId = {0, 0x9644u};
                    SendMsg(enter);
                    auto playerAssign = MakePlayerAssignRequest(7701);
                    playerAssign.WorldSpaceId = {};
                    playerAssign.CellId = {0, 0x9644u};
                    playerAssign.CurrentActorData.InitialInventory.Entries.push_back(MakeGoldEntry(5));
                    SendMsg(playerAssign);
                }
            }

            if ((m_mode == "replication-source" || m_mode == "replication-observer") &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted)
            {
                EnterInteriorCellRequest enter{};
                enter.CellId = {0, 0x9644u};
                SendMsg(enter);
                m_profilePlayerId = pResp->PlayerId;
                if (m_mode == "replication-source")
                {
                    for (uint32_t index = 0; index < static_cast<uint32_t>(m_claimId); ++index)
                    {
                        auto request = MakeNpcAssignRequest(1001 + index, 0x56000u + index, 0x6789u);
                        request.WorldSpaceId = {};
                        SendMsg(request);
                    }
                }
            }

            if (m_mode == "broadcast-sender" && pResp->Type == AuthenticationResponse::ResponseType::kAccepted)
                SendMsg(MakePlayerAssignRequest(901));

            if (m_mode == "chat-prespawn" && pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentBig)
            {
                // STAB-002 / A-15: chat before any character exists (a real client spawns one later).
                m_sentBig = true;
                SendChatMessageRequest chat{};
                chat.MessageType = kGlobalChat;
                chat.ChatMessage = "hello before spawn";
                std::cout << "[client] Sending chat before spawn (A-15)\n" << std::flush;
                SendMsg(chat);
            }

            if (m_mode == "forge-anim" && pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentBig)
            {
                m_sentBig = true;
                std::cout << "[client] Sending forged-size RequestActionEvents (N5a)" << '\n' << std::flush;
                SendMsg(ForgedActionEvents{});
            }

            if (m_mode == "bigcount" && pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentBig)
            {
                m_sentBig = true;
                std::cout << "[client] Sending oversized-count ClientReferencesMoveRequest (A-14)\n" << std::flush;
                SendMsg(OversizedCountMove{});
            }

            if (m_mode == "settime" && pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentSetTime)
            {
                // STAB-002 / A-16: ask the server to set the time, claiming PlayerId m_claimId (default: our own).
                m_sentSetTime = true;
                SetTimeCommandRequest req{};
                req.Hours = 6;
                req.Minutes = 0;
                req.PlayerId = m_claimId >= 0 ? static_cast<uint32_t>(m_claimId) : pResp->PlayerId;
                std::cout << "[client] Sending SetTimeCommandRequest claiming PlayerId=" << req.PlayerId << "\n" << std::flush;
                SendMsg(req);
            }

            if (m_mode == "dup-auth" && pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentDupAuth)
            {
                m_sentDupAuth = true;
                auto req2 = MakeAuthRequest(ClientVersion(), "HeadlessProbeDup");
                std::cout << "[client] Sending DUPLICATE AuthenticationRequest #2 on same connection (A-13)\n" << std::flush;
                SendMsg(req2);
            }

            if (m_mode == "health-npc-owner" && pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                ShiftGridCellRequest enter{};
                enter.WorldSpaceId = GameId{0, 0x3Cu};
                enter.PlayerCell = GameId{0, 0x9644u};
                enter.CenterCoords = GridCellCoords(0, 0);
                SendMsg(enter);
                auto npcReq = MakeNpcAssignRequest(571, 0x77701u, 0x77702u);
                npcReq.CurrentActorData.InitialActorValues.ActorValuesList[24] = 100.f;
                npcReq.CurrentActorData.InitialActorValues.ActorMaxValuesList[24] = 100.f;
                SendMsg(npcReq);
                m_actionTime = std::chrono::steady_clock::now();
            }
            else if (m_mode == "health-late-observer" && pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                ShiftGridCellRequest enter{};
                enter.WorldSpaceId = GameId{0, 0x3Cu};
                enter.PlayerCell = GameId{0, 0x9644u};
                enter.CenterCoords = GridCellCoords(0, 0);
                SendMsg(enter);
                m_actionTime = std::chrono::steady_clock::now();
            }
            // "health-near:<serverIdDec>:<delta>" / "health-far:<serverIdDec>:<delta>": send one RequestHealthChangeBroadcast.
            else if (m_mode.rfind("health-", 0) == 0 && pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                const auto first = m_mode.find(':');
                const auto second = m_mode.find(':', first + 1);
                // Players only occupy an exterior cell after EnterExteriorCellRequest; auth alone leaves them in no cell.
                ShiftGridCellRequest enter{};
                const bool cFar = m_mode.rfind("health-far:", 0) == 0;
                enter.WorldSpaceId = GameId{0, cFar ? 0x3Du : 0x3Cu};
                enter.PlayerCell = GameId{0, cFar ? 0x1234u : 0x9644u};
                enter.CenterCoords = cFar ? GridCellCoords(50, 50) : GridCellCoords(0, 0);
                SendMsg(enter);
                RequestHealthChangeBroadcast req{};
                req.Id = static_cast<uint32_t>(std::stoul(m_mode.substr(first + 1, second - first - 1)));
                req.DeltaHealth = std::stof(m_mode.substr(second + 1));
                std::cout << "[client] Sending RequestHealthChangeBroadcast id=" << req.Id << " delta=" << req.DeltaHealth << "\n" << std::flush;
                SendMsg(req);
                m_actionTime = std::chrono::steady_clock::now();
            }

            if (IsQerMode() && pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                const std::string kind = QerKind();
                if (IsQerReplicaOwner() || kind == "replica-observe" || kind == "interact-owner" || kind == "interact-intruder" ||
                    kind == "party-lifecycle-host" || kind == "party-lifecycle-guest" ||
                    kind == "health-state" || kind == "health-edges" || kind == "health-missing-key")
                {
                    EnterInteriorCellRequest enter;
                    enter.CellId = {0, 0x9644u};
                    SendMsg(enter);
                }

                if (kind == "replica-observe" || kind == "party-lifecycle-guest")
                    m_sentAssign = true;
                else if (kind == "interact-intruder")
                {
                    m_sentAssign = true;
                    auto playerReq = MakePlayerAssignRequest(550);
                    playerReq.WorldSpaceId = {};
                    SendMsg(playerReq);
                }
                else if (kind == "party-hold" || kind == "replica-hold-party" || kind == "party-lifecycle-host")
                    SendMsg(PartyCreateRequest{});
                else if (kind != "party-reg")
                    RegisterQerActor();
            }

            if (m_mode == "dyn-adopt-owner" && pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                // EVB-REV-NPC01-01 F1: the creator keeps ownership, reports the death, then re-registers the reference alive.
                m_sentAssign = true;
                SendMsg(MakeDynAdoptRequest(431, 0xEF2u));
            }

            if ((m_mode == "dyn-adopt-creator" || m_mode == "dyn-adopt-looter") &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                // AUD-NPC-01: both clients share an interior cell, so the released actor is handed to the looter.
                m_sentAssign = true;
                EnterInteriorCellRequest enter{};
                enter.CellId = {0, 0x9644u};
                SendMsg(enter);
                if (m_mode == "dyn-adopt-creator")
                    SendMsg(MakeDynAdoptRequest(421));
            }

            if ((m_mode == "dup-assign-dynamic" || m_mode == "dyn-diff-base" || m_mode == "dyn-register-once") &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                std::cout << "[client] Sending AssignCharacterRequest (dynamic FF:EF0, npc 0:aa901)\n" << std::flush;
                SendMsg(MakeDynamicAssignRequest(401, 0xEF0u, 0xAA901u));
            }

            if ((m_mode == "stale-ownership" || m_mode == "dup-assign-npc" || m_mode == "stale-epoch-events" || m_mode == "legacy-epoch-events") &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                const uint32_t refId = (m_mode == "stale-ownership") ? 0x12345u : 0x22345u;
                std::cout << "[client] Sending AssignCharacterRequest (NPC 0:" << std::hex << refId << std::dec << ")\n" << std::flush;
                SendMsg(MakeNpcAssignRequest(101, refId, 0x6789u));
            }

            if ((IsMovementOrderMode() || m_mode == "movement-handoff-a" || m_mode == "movement-handoff-b") &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                EnterInteriorCellRequest enter;
                enter.CellId = {0, 0x9644u};
                SendMsg(enter);
                if (m_mode != "movement-handoff-b")
                {
                    auto request = MakeNpcAssignRequest(701, 0x22345u, 0x6789u);
                    request.WorldSpaceId = {};
                    SendMsg(request);
                }
            }

            if ((m_mode.starts_with("movement-cell-owner") || m_mode.starts_with("movement-cell-observer")) &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                const bool startsExterior = m_mode.ends_with("-ext-teleport") || m_mode.ends_with("-worldspace");
                if (startsExterior)
                {
                    ShiftGridCellRequest shift{};
                    shift.PlayerCell = {0, 0x9644u};
                    shift.WorldSpaceId = {0, 0x3Cu};
                    shift.CenterCoords = {0, 0};
                    SendMsg(shift);
                    auto request = MakePlayerAssignRequest(m_mode.starts_with("movement-cell-owner") ? 731 : 732);
                    request.CellId = {0, 0x9644u};
                    request.WorldSpaceId = {0, 0x3Cu};
                    SendMsg(request);
                    EnterExteriorCellRequest enter{};
                    enter.CellId = {0, 0x9644u};
                    enter.WorldSpaceId = {0, 0x3Cu};
                    enter.CurrentCoords = {0, 0};
                    SendMsg(enter);
                }
                else
                {
                    EnterInteriorCellRequest enter;
                    enter.CellId = {0, 0x9644u};
                    SendMsg(enter);
                    if (m_mode.starts_with("movement-cell-owner"))
                    {
                        auto request = MakePlayerAssignRequest(731);
                        request.WorldSpaceId = {};
                        SendMsg(request);
                    }
                }
            }

            if (m_mode == "action-replay" && pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                SendMsg(MakeNpcAssignRequest(721, 0x22345u, 0x6789u));
            }

            if (m_mode == "dup-assign-player" &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                std::cout << "[client] Sending AssignCharacterRequest (Player 0:14) #1\n" << std::flush;
                SendMsg(MakePlayerAssignRequest(201));
            }

            if ((m_mode == "inv-applied-owner" || m_mode == "inv-applied-observer") &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                EnterInteriorCellRequest enter;
                enter.CellId = {0, 0x9644u};
                SendMsg(enter);
                if (m_mode == "inv-applied-owner")
                {
                    auto request = MakeNpcAssignRequest(741, 0x55007u, 0x6789u);
                    request.WorldSpaceId = {};
                    request.CurrentActorData.InitialInventory.Entries.push_back(MakeGoldEntry(5));
                    SendMsg(request);
                }
            }

            if ((m_mode == "dormancy-kill-loot" || m_mode == "dormancy-reenter" || m_mode == "dormancy-reenter-loot") &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                EnterInteriorCellRequest enter{};
                enter.CellId = {0, 0x9644u};
                SendMsg(enter);
                auto req = MakeNpcAssignRequest(781, 0x55011u, 0x6789u);
                req.WorldSpaceId = {};
                req.CurrentActorData.IsDead = false;
                req.CurrentActorData.InitialInventory.Entries.push_back(MakeGoldEntry(5));
                SendMsg(req);
            }

            if (m_mode == "inv-respawn-idempotent" && pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                EnterInteriorCellRequest enter{};
                enter.CellId = {0, 0x9644u};
                SendMsg(enter);
                auto req = MakePlayerAssignRequest(761);
                req.WorldSpaceId = {};
                req.CurrentActorData.InitialInventory.Entries.push_back(MakeGoldEntry(40));
                req.CurrentActorData.InitialInventory.Entries.push_back(MakeGoldEntry(60));
                SendMsg(req);
            }

            if ((m_mode == "obj-host" || m_mode == "obj-guest" || m_mode == "obj-intruder") &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                EnterInteriorCellRequest enter{};
                enter.CellId = {0, m_mode == "obj-intruder" ? 0x9645u : 0x9644u};
                SendMsg(enter);
                auto playerReq = MakePlayerAssignRequest(911);
                playerReq.WorldSpaceId = {};
                playerReq.CellId = enter.CellId;
                SendMsg(playerReq);
            }

            if (m_mode == "forge-oversize-obj" &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentInvSetup)
            {
                m_sentInvSetup = true;
                EnterInteriorCellRequest enter{};
                enter.CellId = {0, 0x9644u};
                SendMsg(enter);

                AssignObjectsRequest oversize{};
                oversize.Objects.reserve(1200);
                // Index 0 has empty GameId{} (must be rejected), indices 1..1199 are valid in-cell objects;
                // 8-bit wire clamp bounds the message to 255 entries (never wrapping modulo 256) -> 254 valid objects accepted.
                ObjectData invalidObj = MakeTestObject(0, 0);
                invalidObj.Id = GameId{};
                invalidObj.CellId = {0, 0x9644u};
                invalidObj.WorldSpaceId = {};
                oversize.Objects.push_back(invalidObj);
                for (uint32_t i = 1; i < 1200; ++i)
                {
                    ObjectData obj = MakeTestObject(0x70000u + i, 0);
                    obj.CellId = {0, 0x9644u};
                    obj.WorldSpaceId = {};
                    oversize.Objects.push_back(obj);
                }
                SendMsg(oversize);

                // Additional malformed / unauthorized edge packets in the same burst.
                ScriptAnimationRequest emptyAnim{};
                emptyAnim.FormID = 0;
                emptyAnim.EventName = "";
                SendMsg(emptyAnim);

                RequestInventorySnapshot badSnap{};
                badSnap.ServerId = 0xDEADBEEFu;
                badSnap.OwnershipEpoch = 0;
                badSnap.Cookie = 0;
                SendMsg(badSnap);

                LockChangeRequest foreignLock{};
                foreignLock.Id = {0, 0x70001u};
                foreignLock.CellId = {0, 0x9999u};
                foreignLock.IsLocked = false;
                foreignLock.LockLevel = 1;
                SendMsg(foreignLock);
            }

            if ((m_mode == "fault-stateful-observer" || m_mode == "fault-stateful-storm" || m_mode == "fault-stateful-verify") &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                EnterInteriorCellRequest enter{};
                enter.CellId = {0, 0x9644u};
                SendMsg(enter);
                if (m_mode == "fault-stateful-storm")
                {
                    auto npcReq = MakeNpcAssignRequest(941, 0x55020u, 0x6789u);
                    npcReq.WorldSpaceId = {};
                    npcReq.CellId = {0, 0x9644u};
                    npcReq.CurrentActorData.InitialInventory.Entries.push_back(MakeGoldEntry(100));
                    SendMsg(npcReq);

                    AssignObjectsRequest objReq{};
                    ObjectData chest = MakeTestObject(0x55021u, 100);
                    chest.CellId = {0, 0x9644u};
                    chest.WorldSpaceId = {};
                    objReq.Objects.push_back(chest);
                    SendMsg(objReq);
                }
                else if (m_mode == "fault-stateful-verify")
                {
                    auto npcReq = MakeNpcAssignRequest(951, 0x55020u, 0x6789u);
                    npcReq.WorldSpaceId = {};
                    npcReq.CellId = {0, 0x9644u};
                    SendMsg(npcReq);

                    AssignObjectsRequest objReq{};
                    ObjectData chest = MakeTestObject(0x55021u, 0);
                    chest.CellId = {0, 0x9644u};
                    chest.WorldSpaceId = {};
                    objReq.Objects.push_back(chest);
                    SendMsg(objReq);
                }
            }

            if (m_mode == "inv-origin-burst" && pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                EnterInteriorCellRequest enter{};
                enter.CellId = {0, 0x9644u};
                SendMsg(enter);
                for (const uint32_t cookie : {791u, 792u})
                {
                    auto request = MakeNpcAssignRequest(cookie, 0x55030u + cookie - 791u, 0x6789u);
                    request.WorldSpaceId = {};
                    request.CurrentActorData.InitialInventory.Entries.push_back(MakeGoldEntry(5));
                    SendMsg(request);
                }
            }

            if ((m_mode == "inv-origin-converge" || m_mode == "inv-handoff-owner" || m_mode == "inv-handoff-receiver") &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                const bool cIsolatedFixture = m_mode == "inv-origin-converge" && m_claimId >= 0 && m_claimId <= 0xFFFF;
                const uint32_t cFixtureIndex = cIsolatedFixture ? static_cast<uint32_t>(m_claimId) : 0;
                EnterInteriorCellRequest enter{};
                enter.CellId = {0, cIsolatedFixture ? 0x70000u + cFixtureIndex : 0x9644u};
                SendMsg(enter);
                if (m_mode != "inv-handoff-receiver")
                {
                    auto req = MakeNpcAssignRequest(791, cIsolatedFixture ? 0x60000u + cFixtureIndex : 0x55010u, 0x6789u);
                    req.CellId = enter.CellId;
                    req.WorldSpaceId = {};
                    req.CurrentActorData.InitialInventory.Entries.push_back(MakeGoldEntry(5));
                    SendMsg(req);
                }
            }

            if ((m_mode == "inv-concurrent-owner" || m_mode == "inv-concurrent-looter") &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                EnterInteriorCellRequest enter{};
                enter.CellId = {0, 0x9644u};
                SendMsg(enter);
                if (m_mode == "inv-concurrent-owner")
                {
                    auto req = MakeNpcAssignRequest(771, 0x55009u, 0x6789u);
                    req.WorldSpaceId = {};
                    req.CurrentActorData.InitialInventory.Entries.push_back(MakeGoldEntry(5));
                    SendMsg(req);
                }
            }

            if (m_mode == "inv-delta-bounds" && pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentInvSetup)
            {
                m_sentInvSetup = true;
                AssignObjectsRequest setup{};
                setup.Objects.push_back(MakeTestObject(0x55006u, 0));
                SendMsg(setup);
            }

            if (m_mode == "inv-conservation" &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentInvSetup)
            {
                m_sentInvSetup = true;
                AssignObjectsRequest req{};
                req.Objects.push_back(MakeTestObject(0x55001u, 100));
                req.Objects.push_back(MakeTestObject(0x55002u, 0));
                std::cout << "[client] Sending AssignObjectsRequest (inv-conservation setup)\n" << std::flush;
                SendMsg(req);
            }

            if (m_mode == "inv-dup-delta" &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentInvSetup)
            {
                m_sentInvSetup = true;
                AssignObjectsRequest req{};
                req.Objects.push_back(MakeTestObject(0x55003u, 100));
                std::cout << "[client] Sending AssignObjectsRequest (inv-dup-delta setup)\n" << std::flush;
                SendMsg(req);
            }

            if (m_mode == "inv-disconnect-mid" &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentInvSetup)
            {
                m_sentInvSetup = true;
                AssignObjectsRequest req{};
                req.Objects.push_back(MakeTestObject(0x55005u, 100));
                std::cout << "[client] Sending AssignObjectsRequest (inv-disconnect-mid setup)\n" << std::flush;
                SendMsg(req);
            }

            if (m_mode == "inv-order" &&
                pResp->Type == AuthenticationResponse::ResponseType::kAccepted && !m_sentAssign)
            {
                m_sentAssign = true;
                auto req = MakeNpcAssignRequest(301, 0x55004u, 0x6789u);
                req.CurrentActorData.InitialInventory.Entries.push_back(MakeGoldEntry(100));
                std::cout << "[client] Sending AssignCharacterRequest (inv-order NPC 0:55004, gold=100)\n" << std::flush;
                SendMsg(req);
            }
            return;
        }

        if (opcode == kNotifyPartyJoined && IsQerMode() && !m_sentAssign)
        {
            RegisterQerActor();
            return;
        }

        if (opcode == kNotifyPlayerLeft && IsQerMode() && (QerKind() == "scope-hold" || QerKind() == "interact-owner") && m_assignResponses.size() == 1)
        {
            SendMsg(MakeQerRequest(502, false));
            return;
        }

        if (opcode == kNotifyPlayerJoined && IsQerMode() && QerKind() == "party-lifecycle-host")
        {
            const auto pJoined = CastUnique<NotifyPlayerJoined>(std::move(pMessage));
            m_qerPartyGuestId = pJoined->PlayerId;
            PartyInviteRequest invite{};
            invite.PlayerId = pJoined->PlayerId;
            std::cout << "[client] QER_PARTY_INVITE: Target=" << invite.PlayerId << '\n' << std::flush;
            SendMsg(invite);
            return;
        }

        if (opcode == kNotifyPartyInvite && IsQerMode() && QerKind() == "party-lifecycle-guest")
        {
            const auto pInvite = CastUnique<NotifyPartyInvite>(std::move(pMessage));
            PartyAcceptInviteRequest accept{};
            accept.InviterId = pInvite->InviterId;
            std::cout << "[client] QER_PARTY_ACCEPT: Inviter=" << accept.InviterId << '\n' << std::flush;
            SendMsg(accept);
            return;
        }

        if (opcode == kNotifyPartyInfo && IsQerMode() && QerKind() == "party-lifecycle-host")
        {
            const auto pInfo = CastUnique<NotifyPartyInfo>(std::move(pMessage));
            std::cout << "[client] QER_PARTY_INFO: Leader=" << pInfo->LeaderPlayerId << " Members=" << pInfo->PlayerIds.size() << '\n' << std::flush;
            if (pInfo->PlayerIds.size() == 2 && m_qerPartyGuestId != 0 && !m_qerSentLeaderChange)
            {
                m_qerSentLeaderChange = true;
                PartyChangeLeaderRequest change{};
                change.PartyMemberPlayerId = m_qerPartyGuestId;
                SendMsg(change);
            }
            else if (pInfo->LeaderPlayerId == m_qerPartyGuestId && !m_qerSentPartyLeave)
            {
                m_qerSentPartyLeave = true;
                SendMsg(PartyLeaveRequest{});
            }
            return;
        }

        if (opcode == kNotifyPartyLeft && IsQerMode() && (QerKind() == "party-lifecycle-host" || QerKind() == "party-lifecycle-guest"))
        {
            std::cout << "[client] QER_PARTY_LEFT\n" << std::flush;
            return;
        }

        if (opcode == kNotifyRemoveCharacter && IsQerMode())
        {
            const auto pRemove = CastUnique<NotifyRemoveCharacter>(std::move(pMessage));
            std::cout << "[client] QER_REMOVE: ServerId=" << pRemove->ServerId << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifyActionEvents && IsQerMode())
        {
            const auto pActions = CastUnique<NotifyActionEvents>(std::move(pMessage));
            for (const auto& [id, actions] : pActions->Actions)
                std::cout << "[client] QER_ACTION: ServerId=" << id << " Count=" << actions.size() << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifyInventoryChanges && IsQerMode() && QerKind() == "interact-owner")
        {
            const auto pInv = CastUnique<NotifyInventoryChanges>(std::move(pMessage));
            std::cout << "[client] QER_INTRUSION: Inventory ServerId=" << pInv->ServerId << " Count=" << pInv->Item.Count << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifyHealthChangeBroadcast && m_mode == "health-npc-owner")
        {
            const auto pHealth = CastUnique<NotifyHealthChangeBroadcast>(std::move(pMessage));
            std::cout << "[client] HEALTH_RELAY: ServerId=" << pHealth->Id << " Delta=" << pHealth->DeltaHealth << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifyHealthChangeBroadcast && IsQerMode() && QerKind() == "interact-owner")
        {
            const auto pHealth = CastUnique<NotifyHealthChangeBroadcast>(std::move(pMessage));
            std::cout << "[client] QER_INTRUSION: Health ServerId=" << pHealth->Id << " Delta=" << pHealth->DeltaHealth << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifyAddTarget && IsQerMode() && QerKind() == "interact-owner")
        {
            const auto pMagic = CastUnique<NotifyAddTarget>(std::move(pMessage));
            std::cout << "[client] QER_INTRUSION: Magic TargetId=" << pMagic->TargetId << '\n' << std::flush;
            return;
        }

        if (opcode == kAssignObjectsResponse)
        {
            auto pResp = CastUnique<AssignObjectsResponse>(std::move(pMessage));
            ++m_assignObjResponses;
            std::cout << "[client] AssignObjectsResponse #" << m_assignObjResponses
                      << " count=" << pResp->Objects.size() << "\n" << std::flush;
            for (const auto& obj : pResp->Objects)
            {
                const int32_t gold = SumGold(obj.CurrentInventory);
                std::cout << "[client] Object Id=0:" << std::hex << obj.Id.BaseId << std::dec
                          << " ServerId=" << obj.ServerId
                          << " First=" << (obj.IsSenderFirst ? 1 : 0)
                          << " Locked=" << (obj.CurrentLockData.IsLocked ? 1 : 0)
                          << " Level=" << int(obj.CurrentLockData.LockLevel)
                          << " Gold=" << gold << "\n" << std::flush;
            }

            if (m_mode == "obj-guest" && m_assignObjResponses == 1)
            {
                // 1) Try activating locked door 0x66001 with own activator -> must be rejected while locked.
                ActivateRequest lockedAct{};
                lockedAct.Id = {0, 0x66001u};
                lockedAct.CellId = {0, 0x9644u};
                lockedAct.ActivatorId = m_objPlayerServerId;
                SendMsg(lockedAct);

                // 2) Unlock door 0x66001 -> must relay to host in same cell.
                LockChangeRequest unlock{};
                unlock.Id = {0, 0x66001u};
                unlock.CellId = {0, 0x9644u};
                unlock.IsLocked = false;
                unlock.LockLevel = 50;
                SendMsg(unlock);

                // 3) Try activating unlocked door with spoofed/unowned activator (host player id if known, else invalid 999999) -> must be rejected.
                ActivateRequest spoofAct{};
                spoofAct.Id = {0, 0x66001u};
                spoofAct.CellId = {0, 0x9644u};
                spoofAct.ActivatorId = m_objOtherPlayerServerId ? m_objOtherPlayerServerId : 999999u;
                SendMsg(spoofAct);

                // 4) Valid activation with own activator -> must relay to host.
                ActivateRequest validAct{};
                validAct.Id = {0, 0x66001u};
                validAct.CellId = {0, 0x9644u};
                validAct.ActivatorId = m_objPlayerServerId;
                SendMsg(validAct);

                // 5) Script animation in same cell -> must relay to host, never echo back to guest.
                ScriptAnimationRequest anim{};
                anim.FormID = 0x66001u;
                anim.EventName = "doorOpen";
                SendMsg(anim);
            }

            if (m_mode == "inv-transfer-door" && pResp->Objects.size() >= 2 && m_hasTransferPlayer && !m_sentInvSetup)
            {
                m_sentInvSetup = true;
                uint32_t doorServerId = 0;
                for (const auto& obj : pResp->Objects)
                {
                    if (obj.Id.BaseId == 0x77002u)
                        doorServerId = obj.ServerId;
                }
                RequestInventoryTransfer req{};
                req.Transfer = {m_transferSession.SessionId, 100, {m_transferPlayerServerId, m_transferPlayerEpoch}, {doorServerId, 0}};
                req.Stack = MakeGoldEntry(0);
                req.Quantity = 1;
                SendMsg(req);
            }

            if (m_mode == "inv-transfer-race" && !pResp->Objects.empty() && m_hasTransferPlayer && !m_sentInvSetup)
            {
                m_sentInvSetup = true;
                const uint32_t cChestServerId = pResp->Objects.front().ServerId;
                RequestInventoryTransfer req{};
                req.Transfer = {m_transferSession.SessionId, 101, {cChestServerId, 0}, {m_transferPlayerServerId, m_transferPlayerEpoch}};
                req.Stack = MakeGoldEntry(0);
                req.Quantity = 1;
                SendMsg(req);
            }

            if (m_mode == "inv-delta-bounds" && pResp->Objects.size() == 1)
            {
                const auto& object = pResp->Objects.front();
                std::cout << "[client] INV_DELTA_BOUNDS: Gold=" << SumGold(object.CurrentInventory)
                          << " Stacks=" << object.CurrentInventory.Entries.size() << '\n' << std::flush;
                switch (m_assignObjResponses)
                {
                case 1:
                    SendInvDelta(object.ServerId, 0, -3);
                    break;
                case 2:
                    SendInvDelta(object.ServerId, 0, 0, 707);
                    SendInvDelta(object.ServerId, 0, 5, 707);
                    SendInvDelta(object.ServerId, 0, 5, 707);
                    break;
                case 3:
                    SendInvDelta(object.ServerId, 0, std::numeric_limits<int32_t>::min());
                    break;
                default:
                    m_invOracleDone = true;
                    m_invOraclePassed = true;
                    return;
                }
                AssignObjectsRequest oracle{};
                oracle.Objects.push_back(MakeTestObject(0x55006u, 0));
                SendMsg(oracle);
            }
            else if (m_mode == "inv-conservation" && m_assignObjResponses == 1 && pResp->Objects.size() == 2)
            {
                const uint32_t s1 = pResp->Objects[0].ServerId;
                const uint32_t s2 = pResp->Objects[1].ServerId;
                SendInvDelta(s1, 0, -25);
                SendInvDelta(s2, 0, 25);
                std::cout << "[client] Sent balanced deltas (-25 on " << s1 << ", +25 on " << s2 << "); querying oracle\n" << std::flush;
                AssignObjectsRequest oracle{};
                oracle.Objects.push_back(MakeTestObject(0x55001u, 0));
                oracle.Objects.push_back(MakeTestObject(0x55002u, 0));
                SendMsg(oracle);
            }
            else if (m_mode == "inv-conservation" && m_assignObjResponses == 2 && pResp->Objects.size() == 2)
            {
                const int32_t g1 = SumGold(pResp->Objects[0].CurrentInventory);
                const int32_t g2 = SumGold(pResp->Objects[1].CurrentInventory);
                m_invOracleDone = true;
                m_invOraclePassed = (g1 == 75 && g2 == 25 && (g1 + g2) == 100);
                std::cout << "[client] INV_CONSERVATION_ORACLE: g1=" << g1 << " g2=" << g2
                          << " sum=" << (g1 + g2) << "\n" << std::flush;
            }
            else if (m_mode == "inv-dup-delta" && m_assignObjResponses == 1 && pResp->Objects.size() == 1)
            {
                const uint32_t s1 = pResp->Objects[0].ServerId;
                SendInvDelta(s1, 0, -10, m_dupOpId);
                SendInvDelta(s1, 0, -10, m_dupOpId);
                std::cout << "[client] Sent DUPLICATE -10 delta twice on " << s1 << "; querying oracle\n" << std::flush;
                AssignObjectsRequest oracle{};
                oracle.Objects.push_back(MakeTestObject(0x55003u, 0));
                SendMsg(oracle);
            }
            else if (m_mode == "inv-dup-delta" && m_assignObjResponses == 2 && pResp->Objects.size() == 1)
            {
                const int32_t g = SumGold(pResp->Objects[0].CurrentInventory);
                m_invOracleDone = true;
                m_invOraclePassed = true; // characterization: record actual final value
                std::cout << "[client] INV_DUP_DELTA_ORACLE: initial=100 final_after_2x_minus_10=" << g << "\n" << std::flush;
            }
            else if (m_mode == "inv-disconnect-mid" && m_assignObjResponses == 1 && pResp->Objects.size() == 1)
            {
                const uint32_t s1 = pResp->Objects[0].ServerId;
                SendInvDelta(s1, 0, -20);
                std::cout << "[client] Sent -20 delta on " << s1 << "; dropping connection immediately mid-sequence\n" << std::flush;
                m_invDisconnectMidDone = true;
            }
            else if (m_mode == "forge-oversize-obj" && m_assignObjResponses == 1)
            {
                std::cout << "[client] FORGE_OVERSIZE_OBJ: count=" << pResp->Objects.size() << "\n" << std::flush;
                m_invOracleDone = true;
                m_invOraclePassed = (pResp->Objects.size() == 254);
            }
            else if (m_mode == "fault-stateful-storm" && pResp->Objects.size() == 1)
            {
                const uint32_t sObj = pResp->Objects[0].ServerId;
                for (int i = 0; i < 10; ++i)
                    SendInvDelta(sObj, 0, -15, 9002);
                m_faultStormObjDone = true;
                if (m_faultStormNpcDone && m_faultStormObjDone)
                    m_invDisconnectMidDone = true;
            }
            else if (m_mode == "fault-stateful-verify" && pResp->Objects.size() == 1)
            {
                m_faultVerifyObjGold = SumGold(pResp->Objects[0].CurrentInventory);
                std::cout << "[client] FAULT_VERIFY_OBJ: Gold=" << m_faultVerifyObjGold << "\n" << std::flush;
                if (m_faultVerifyNpcGold >= 0 && m_faultVerifyObjGold >= 0)
                {
                    m_invOracleDone = true;
                    m_invOraclePassed = (m_faultVerifyNpcGold == 90 && m_faultVerifyObjGold == 85);
                }
            }
            return;
        }

        if (opcode == kAssignCharacterResponse)
        {
            auto pResp = CastUnique<AssignCharacterResponse>(std::move(pMessage));
            m_assignResponses.push_back({pResp->Cookie, pResp->ServerId, pResp->OwnershipEpoch, pResp->Owner});
            if (m_mode == "replication-source" && m_assignResponses.size() == static_cast<size_t>(m_claimId))
            {
                m_profileReady = std::all_of(m_assignResponses.begin(), m_assignResponses.end(),
                    [](const AssignRecord& acRecord) { return acRecord.owner && acRecord.ownershipEpoch != 0; });
                if (m_profileReady)
                    std::cout << "[client] PROFILE_SOURCE actors=" << m_assignResponses.size() << '\n' << std::flush;
            }
            std::cout << "[client] AssignCharacterResponse: Cookie=" << pResp->Cookie
                      << " ServerId=" << pResp->ServerId
                      << " OwnershipEpoch=" << pResp->OwnershipEpoch
                      << " Owner=" << (pResp->Owner ? 1 : 0)
                      << "\n" << std::flush;

            if (m_mode == "dyn-adopt-creator" || m_mode == "dyn-adopt-owner")
            {
                std::cout << "[client] DYN_ADOPT: Cookie=" << pResp->Cookie << " ServerId=" << pResp->ServerId
                          << " Owner=" << (pResp->Owner ? 1 : 0) << " Dead=" << (pResp->IsDead ? 1 : 0)
                          << " Gold=" << SumGold(pResp->CurrentInventory) << '\n' << std::flush;
                if (pResp->Cookie == 422 || pResp->Cookie == 432)
                {
                    m_dynAdoptStage = 3;
                    m_actionTime = std::chrono::steady_clock::now();
                }
                else if (pResp->Cookie == 431 && pResp->Owner)
                {
                    RequestDeathStateChange death{};
                    death.Id = pResp->ServerId;
                    death.OwnershipEpoch = pResp->OwnershipEpoch;
                    death.IsDead = true;
                    SendMsg(death);
                    m_dynAdoptStage = 1;
                    m_actionTime = std::chrono::steady_clock::now();
                }
            }

            if (m_mode == "broadcast-sender" && pResp->Cookie == 901 && pResp->Owner)
            {
                SendChatMessageRequest chat{};
                chat.MessageType = kGlobalChat;
                chat.ChatMessage.assign(768, 'A');
                SendMsg(chat);
                chat.ChatMessage = "gap";
                SendMsg(chat);
                chat.ChatMessage.assign(768, 'B');
                SendMsg(chat);
                return;
            }

            if (m_mode == "action-replay" && pResp->Cookie == 721 && pResp->Owner)
            {
                RequestActionEvents request;
                request.OwnershipEpochs[pResp->ServerId] = pResp->OwnershipEpoch;
                for (const uint32_t id : {11u, 22u, 33u})
                {
                    auto& action = request.Actions[pResp->ServerId].emplace_back();
                    action.Tick = id;
                    action.ActionId = id;
                    action.EventName = String{"qa_replay_step"};
                }
                SendMsg(request);
                SendMsg(MakeNpcAssignRequest(722, 0x22345u, 0x6789u));
            }
            else if (m_mode == "action-replay" && pResp->Cookie == 722)
            {
                std::cout << "[client] ACTION_REPLAY:";
                for (const auto& action : pResp->ActionsToReplay.Actions)
                    std::cout << ' ' << action.ActionId;
                std::cout << '\n' << std::flush;
            }
            else if (IsMovementOrderMode() && pResp->Cookie == 701 && pResp->Owner)
            {
                const std::optional<uint32_t> cEpoch = m_mode == "movement-order" ? std::optional{pResp->OwnershipEpoch} : std::nullopt;
                for (const uint64_t tick : {100u, 102u, 101u})
                    SendMovement(pResp->ServerId, tick, static_cast<float>(tick), cEpoch);
                SendMsg(MakeNpcAssignRequest(702, 0x22345u, 0x6789u));
            }
            else if (IsMovementOrderMode() && (pResp->Cookie == 702 || pResp->Cookie == 703))
            {
                std::cout << "[client] MOVEMENT_ORDER: CanonicalX=" << pResp->Position.x << '\n' << std::flush;
                if (pResp->Cookie == 702)
                {
                    const std::optional<uint32_t> cEpoch = m_mode == "movement-order" ? std::optional{pResp->OwnershipEpoch} : std::nullopt;
                    SendMovement(pResp->ServerId, 102, 900.f, cEpoch);
                    if (cEpoch)
                    {
                        SendMovement(pResp->ServerId, 103, 901.f, std::nullopt);
                        SendMovement(pResp->ServerId, 104, 902.f, 0u);
                        SendMovement(pResp->ServerId, 105, 903.f, *cEpoch + 1);
                        SendMovement(pResp->ServerId, 106, 904.f, *cEpoch - 1);
                    }
                    SendMsg(MakeNpcAssignRequest(703, 0x22345u, 0x6789u));
                }
            }
            else if (m_mode == "movement-handoff-a" && pResp->Cookie == 701 && pResp->Owner)
            {
                SendMovement(pResp->ServerId, 100, 100.f, pResp->OwnershipEpoch);
                SendMsg(MakeNpcAssignRequest(704, 0x22345u, 0x6789u));
            }
            else if (m_mode == "movement-handoff-a" && pResp->Cookie >= 704 && pResp->Cookie <= 708)
            {
                std::cout << "[client] MOVEMENT_HANDOFF: Epoch=" << pResp->OwnershipEpoch << " CanonicalX=" << pResp->Position.x << '\n' << std::flush;
                if (pResp->Cookie == 705)
                {
                    SendMovement(pResp->ServerId, 1, 1.f, pResp->OwnershipEpoch);
                    SendMsg(MakeNpcAssignRequest(706, 0x22345u, 0x6789u));
                }
                else if (pResp->Cookie == 706)
                {
                    // Inject invalid epochs after A has already established the new capture timeline.
                    SendMovement(pResp->ServerId, 300, 900.f, 1u);
                    SendMovement(pResp->ServerId, 301, 901.f, 2u);
                    SendMovement(pResp->ServerId, 302, 902.f, 4u);
                    SendMsg(MakeNpcAssignRequest(707, 0x22345u, 0x6789u));
                }
                else if (pResp->Cookie == 707)
                {
                    SendMovement(pResp->ServerId, 2, 2.f, pResp->OwnershipEpoch);
                    SendMsg(MakeNpcAssignRequest(708, 0x22345u, 0x6789u));
                }
            }
            else if (m_mode == "stale-ownership" && !m_sentStaleOwnership)
            {
                m_sentStaleOwnership = true;
                m_actionTime = std::chrono::steady_clock::now();

                RequestOwnershipTransfer missingReq{};
                missingReq.ServerId = 0xDEADBEEFu;
                missingReq.OwnershipEpoch = pResp->OwnershipEpoch;
                missingReq.Reason = OwnershipReleaseReason::Relinquish;
                std::cout << "[client] Sending RequestOwnershipTransfer for missing ServerId=0xDEADBEEF\n" << std::flush;
                SendMsg(missingReq);

                RequestOwnershipTransfer wrongEpochReq{};
                wrongEpochReq.ServerId = pResp->ServerId;
                wrongEpochReq.OwnershipEpoch = pResp->OwnershipEpoch + 99u;
                wrongEpochReq.Reason = OwnershipReleaseReason::Relinquish;
                std::cout << "[client] Sending RequestOwnershipTransfer for ServerId=" << pResp->ServerId
                          << " with wrong OwnershipEpoch=" << wrongEpochReq.OwnershipEpoch
                          << " (actual=" << pResp->OwnershipEpoch << ")\n" << std::flush;
                SendMsg(wrongEpochReq);
            }
            else if (m_mode == "dup-assign-dynamic" && m_assignResponses.size() == 1)
            {
                std::cout << "[client] Sending DUPLICATE AssignCharacterRequest (dynamic FF:EF0)\n" << std::flush;
                SendMsg(MakeDynamicAssignRequest(402, 0xEF0u, 0xAA901u));
            }
            else if (IsQerReplicaOwner())
            {
                if (pResp->Owner)
                {
                    SendMovement(pResp->ServerId, 100, 12.f, pResp->OwnershipEpoch);
                    RequestActionEvents actionReq{};
                    actionReq.Actions[pResp->ServerId].push_back(ActionEvent{});
                    actionReq.OwnershipEpochs[pResp->ServerId] = pResp->OwnershipEpoch;
                    SendMsg(actionReq);
                }
                if (QerKind() == "replica-hold-retired" && pResp->Cookie == 501)
                {
                    ++m_qerRef;
                    SendMsg(MakeQerRequest(502, false));
                }
            }
            else if (IsQerMode() && QerKind() == "interact-intruder" && pResp->Cookie == 550 && m_claimId >= 0)
            {
                const uint32_t targetId = static_cast<uint32_t>(m_claimId);
                SendInvDelta(targetId, 1u, -3, 911);

                RequestHealthChangeBroadcast healthReq{};
                healthReq.Id = targetId;
                healthReq.DeltaHealth = 50.f;
                SendMsg(healthReq);

                AddTargetRequest magicReq{};
                magicReq.CasterId = pResp->ServerId;
                magicReq.TargetId = targetId;
                magicReq.SpellId = GameId{0, 0x12FCDu};
                magicReq.EffectId = GameId{0, 0x13CA9u};
                magicReq.Magnitude = 25.f;
                SendMsg(magicReq);

                m_actionTime = std::chrono::steady_clock::now();
            }
            else if (IsQerMode() && QerKind() == "interact-owner")
            {
                if (pResp->Cookie == 502)
                {
                    const auto& values = pResp->AllActorValues.ActorValuesList;
                    const auto health = values.find(24);
                    std::cout << "[client] QER_STATE: Gold=" << SumGold(pResp->CurrentInventory)
                              << " Health=" << (health != values.end() ? health->second : -1.f)
                              << " Dead=" << pResp->IsDead << '\n' << std::flush;
                }
            }
            else if (IsQerMode() && QerKind() == "state")
            {
                if (pResp->Cookie == 501 && pResp->Owner)
                {
                    SendInvDelta(pResp->ServerId, pResp->OwnershipEpoch, -2);
                    RequestActorValueChanges values;
                    values.Id = pResp->ServerId;
                    values.OwnershipEpoch = pResp->OwnershipEpoch;
                    values.Values[24] = 77.f;
                    SendMsg(values);
                    SendMsg(MakeQerRequest(502, true));
                }
                else if (pResp->Cookie == 502)
                {
                    const auto& values = pResp->AllActorValues.ActorValuesList;
                    const auto health = values.find(24);
                    std::cout << "[client] QER_STATE: Gold=" << SumGold(pResp->CurrentInventory)
                              << " Health=" << (health != values.end() ? health->second : -1.f)
                              << " Dead=" << pResp->IsDead << '\n' << std::flush;
                }
            }
            else if (IsQerMode() && QerKind() == "health-edges" && pResp->Owner)
            {
                const auto& values = pResp->AllActorValues.ActorValuesList;
                const auto health = values.find(24);
                std::cout << "[client] QER_HEALTH: Cookie=" << pResp->Cookie
                          << " Health=" << (health != values.end() ? health->second : -1.f)
                          << " Dead=" << pResp->IsDead << '\n' << std::flush;
                if (pResp->Cookie == 501)
                {
                    RequestHealthChangeBroadcast change;
                    change.Id = pResp->ServerId;
                    change.DeltaHealth = -25.f;
                    SendMsg(change);
                    SendMsg(MakeQerRequest(502, false));
                }
                else if (pResp->Cookie == 502)
                {
                    RequestHealthChangeBroadcast change;
                    change.Id = pResp->ServerId;
                    change.DeltaHealth = 500.f; // overheal must clamp to max (100)
                    SendMsg(change);
                    SendMsg(MakeQerRequest(503, false));
                }
                else if (pResp->Cookie == 503)
                {
                    RequestHealthChangeBroadcast change;
                    change.Id = pResp->ServerId;
                    change.DeltaHealth = -500.f; // negative floor must clamp to 0
                    SendMsg(change);
                    SendMsg(MakeQerRequest(504, false));
                }
                else if (pResp->Cookie == 504)
                {
                    RequestDeathStateChange death;
                    death.Id = pResp->ServerId;
                    death.OwnershipEpoch = pResp->OwnershipEpoch;
                    death.IsDead = true;
                    SendMsg(death);
                    RequestHealthChangeBroadcast healDead;
                    healDead.Id = pResp->ServerId;
                    healDead.DeltaHealth = 50.f; // dead actor must reject healing
                    SendMsg(healDead);
                    SendMsg(MakeQerRequest(505, false));
                }
            }
            else if (IsQerMode() && QerKind() == "health-missing-key" && pResp->Owner)
            {
                const auto& values = pResp->AllActorValues.ActorValuesList;
                const auto health = values.find(24);
                std::cout << "[client] QER_HEALTH_KEY: Cookie=" << pResp->Cookie
                          << " Present=" << (health != values.end() ? 1 : 0) << '\n' << std::flush;
                if (pResp->Cookie == 501)
                {
                    RequestHealthChangeBroadcast change;
                    change.Id = pResp->ServerId;
                    change.DeltaHealth = -25.f;
                    SendMsg(change);
                    SendMsg(MakeQerRequest(502, false));
                }
            }
            else if (IsQerMode() && QerKind() == "health-state" && pResp->Owner)
            {
                const auto& values = pResp->AllActorValues.ActorValuesList;
                const auto health = values.find(24);
                std::cout << "[client] QER_HEALTH: Cookie=" << pResp->Cookie
                          << " Health=" << (health != values.end() ? health->second : -1.f) << '\n' << std::flush;
                if (pResp->Cookie == 501 || pResp->Cookie == 502)
                {
                    RequestHealthChangeBroadcast change;
                    change.Id = pResp->ServerId;
                    change.DeltaHealth = pResp->Cookie == 501 ? -25.f : 10.f;
                    SendMsg(change);
                    SendMsg(MakeQerRequest(pResp->Cookie + 1, false));
                }
            }
            else if (IsQerMode() && QerKind() == "restart" && m_assignResponses.size() == 1)
            {
                SendQuestState(RequestQuestUpdate::Started); // opens run 1 (the first registration used the pending instance)
                SendMsg(MakeQerRequest(502, false));
            }
            else if (IsQerMode() && QerKind() == "restart" && m_assignResponses.size() == 2)
            {
                SendQuestState(RequestQuestUpdate::Stopped); // closes run 1: the next registration belongs to run 2
                SendMsg(MakeQerRequest(503, false));
            }
            else if (IsQerMode() && QerKind() == "respawn" && m_assignResponses.size() == 1)
            {
                ++m_qerRef; // the quest created a NEW actor for the alias: a different local reference
                SendMsg(MakeQerRequest(502, false));
            }
            else if (IsQerMode() && QerKind() == "stale" && m_assignResponses.size() == 1)
            {
                // The SAME local reference is registered again as alive while the server recorded it dead: a state
                // disagreement (late or lost death update), not evidence of a respawn.
                SendMsg(MakeQerRequest(502, false));
            }
            else if (IsQerMode() && (QerKind() == "reg" || QerKind() == "hold"))
            {
                m_actionTime = std::chrono::steady_clock::now();
            }
            else if (m_mode == "dyn-diff-base" && m_assignResponses.size() == 1)
            {
                // Same local ref id reused for a different NPC base: must be a new entity, never an adoption.
                std::cout << "[client] Sending AssignCharacterRequest (dynamic FF:EF0, DIFFERENT npc 0:aa902)\n" << std::flush;
                SendMsg(MakeDynamicAssignRequest(403, 0xEF0u, 0xAA902u));
            }
            else if (m_mode == "dyn-diff-base" && m_assignResponses.size() == 2)
            {
                m_actionTime = std::chrono::steady_clock::now();
            }
            else if (m_mode == "dyn-register-once" && m_assignResponses.size() == 1)
            {
                m_actionTime = std::chrono::steady_clock::now();
            }
            else if (m_mode == "dup-assign-dynamic" && m_assignResponses.size() == 2)
            {
                m_actionTime = std::chrono::steady_clock::now();
            }
            else if (m_mode == "legacy-epoch-events" && m_assignResponses.size() == 1)
            {
                const uint32_t sId = pResp->ServerId;
                const uint32_t epoch = pResp->OwnershipEpoch;
                DrawWeaponRequest omitted; // accepted from a legacy peer (owner check only)
                omitted.Id = sId;
                omitted.IsWeaponDrawn = false;
                omitted.HasOwnershipEpoch = false;
                SendMsg(omitted);

                DrawWeaponRequest stale; // an epoch a legacy peer does send is still validated
                stale.Id = sId;
                stale.IsWeaponDrawn = true;
                stale.OwnershipEpoch = epoch + 5u;
                SendMsg(stale);

                RequestActionEvents omittedSection;
                omittedSection.Actions[sId].push_back(ActionEvent{});
                omittedSection.HasOwnershipEpochs = false;
                SendMsg(omittedSection);
                m_actionTime = std::chrono::steady_clock::now();
            }
            else if (m_mode == "stale-epoch-events" && m_assignResponses.size() == 1)
            {
                const uint32_t sId = pResp->ServerId;
                const uint32_t epoch = pResp->OwnershipEpoch;
                std::cout << "[client] stale-epoch-events: ServerId=" << sId << " epoch=" << epoch << "\n" << std::flush;

                DrawWeaponRequest stale;
                stale.Id = sId;
                stale.IsWeaponDrawn = true;
                stale.OwnershipEpoch = epoch + 5u;
                SendMsg(stale);

                DrawWeaponRequest current;
                current.Id = sId;
                current.IsWeaponDrawn = true;
                current.OwnershipEpoch = epoch;
                SendMsg(current);

                DrawWeaponRequest omitted; // a v3 peer omitting the field must be rejected (bypass attempt)
                omitted.Id = sId;
                omitted.IsWeaponDrawn = false;
                omitted.HasOwnershipEpoch = false;
                SendMsg(omitted);

                DrawWeaponRequest zero; // 0 is not a valid epoch: distinct from "absent"
                zero.Id = sId;
                zero.IsWeaponDrawn = false;
                zero.OwnershipEpoch = 0;
                SendMsg(zero);

                RequestActionEvents omittedSection; // no epoch section at all
                omittedSection.Actions[sId].push_back(ActionEvent{});
                omittedSection.HasOwnershipEpochs = false;
                SendMsg(omittedSection);

                RequestActionEvents staleActions;
                staleActions.Actions[sId].push_back(ActionEvent{});
                staleActions.OwnershipEpochs[sId] = epoch + 5u;
                SendMsg(staleActions);

                RequestActionEvents currentActions;
                currentActions.Actions[sId].push_back(ActionEvent{});
                currentActions.OwnershipEpochs[sId] = epoch;
                SendMsg(currentActions);

                m_actionTime = std::chrono::steady_clock::now();
            }
            else if (m_mode == "dup-assign-npc" && m_assignResponses.size() == 1)
            {
                std::cout << "[client] Sending DUPLICATE AssignCharacterRequest (NPC 0:22345)\n" << std::flush;
                SendMsg(MakeNpcAssignRequest(102, 0x22345u, 0x6789u));
                m_actionTime = std::chrono::steady_clock::now();
            }
            else if (m_mode == "dup-assign-npc" && m_assignResponses.size() == 2)
            {
                m_actionTime = std::chrono::steady_clock::now();
            }
            else if (m_mode == "dup-assign-player" && !m_sentDupPlayerAssign)
            {
                m_sentDupPlayerAssign = true;
                m_actionTime = std::chrono::steady_clock::now();
                std::cout << "[client] Sending DUPLICATE AssignCharacterRequest (Player 0:14) #2\n" << std::flush;
                SendMsg(MakePlayerAssignRequest(202));
            }
            else if (m_mode == "dormancy-kill-loot" && pResp->Cookie == 781)
            {
                RequestDeathStateChange death{};
                death.Id = pResp->ServerId;
                death.OwnershipEpoch = pResp->OwnershipEpoch;
                death.IsDead = true;
                SendMsg(death);
                SendInvDelta(pResp->ServerId, pResp->OwnershipEpoch, -3, 881);
                m_actionTime = std::chrono::steady_clock::now();
            }
            else if ((m_mode == "dormancy-reenter" || m_mode == "dormancy-reenter-loot") && pResp->Cookie == 781)
            {
                std::cout << "[client] DORMANCY_REENTER: Dead=" << (pResp->IsDead ? 1 : 0)
                          << " Gold=" << SumGold(pResp->CurrentInventory) << '\n' << std::flush;
                if (m_mode == "dormancy-reenter-loot")
                {
                    SendInvDelta(pResp->ServerId, pResp->OwnershipEpoch, -1, 882);
                    m_actionTime = std::chrono::steady_clock::now();
                }
                else
                {
                    m_invOracleDone = true;
                    m_invOraclePassed = true;
                }
            }
            else if (m_mode == "inv-respawn-idempotent" && pResp->Cookie == 761)
            {
                SendMsg(PlayerRespawnRequest{});
                SendMsg(PlayerRespawnRequest{});
                m_actionTime = std::chrono::steady_clock::now();
            }
            else if ((m_mode == "inv-transfer-door" || m_mode == "inv-transfer-race") && pResp->Cookie == 7701)
            {
                m_hasTransferPlayer = true;
                m_transferPlayerServerId = pResp->ServerId;
                m_transferPlayerEpoch = pResp->OwnershipEpoch;
                AssignObjectsRequest req{};
                ObjectData chest = MakeTestObject(0x77001u, 1);
                chest.CellId = {0, 0x9644u};
                chest.WorldSpaceId = {};
                req.Objects.push_back(chest);
                if (m_mode == "inv-transfer-door")
                {
                    ObjectData door{};
                    door.Id = {0, 0x77002u};
                    door.CellId = {0, 0x9644u};
                    door.WorldSpaceId = {};
                    door.IsContainer = false;
                    req.Objects.push_back(door);
                }
                SendMsg(req);
            }
            else if ((m_mode == "obj-host" || m_mode == "obj-guest" || m_mode == "obj-intruder") && pResp->Cookie == 911)
            {
                m_objPlayerServerId = pResp->ServerId;
                std::cout << "[client] OBJ_PLAYER: ServerId=" << pResp->ServerId << '\n' << std::flush;
                if (m_mode == "obj-host")
                {
                    AssignObjectsRequest req{};
                    ObjectData door{};
                    door.Id = {0, 0x66001u};
                    door.CellId = {0, 0x9644u};
                    door.CurrentLockData.IsLocked = true;
                    door.CurrentLockData.LockLevel = 50;
                    req.Objects.push_back(door);

                    ObjectData chest = MakeTestObject(0x66002u, 10);
                    chest.CellId = {0, 0x9644u};
                    chest.WorldSpaceId = {};
                    req.Objects.push_back(chest);
                    SendMsg(req);
                }
                else if (m_mode == "obj-intruder")
                {
                    // Foreign-cell object assign (0x9644 while in 0x9645) -> must be ignored.
                    AssignObjectsRequest foreign{};
                    ObjectData fobj = MakeTestObject(0x66003u, 5);
                    fobj.CellId = {0, 0x9644u};
                    fobj.WorldSpaceId = {};
                    foreign.Objects.push_back(fobj);
                    SendMsg(foreign);

                    // Foreign-cell lock tamper -> must be rejected.
                    LockChangeRequest unlock{};
                    unlock.Id = {0, 0x66001u};
                    unlock.CellId = {0, 0x9644u};
                    unlock.IsLocked = false;
                    unlock.LockLevel = 50;
                    SendMsg(unlock);

                    // Foreign-cell activation -> must be rejected.
                    ActivateRequest act{};
                    act.Id = {0, 0x66001u};
                    act.CellId = {0, 0x9644u};
                    act.ActivatorId = m_objPlayerServerId;
                    SendMsg(act);

                    // Cross-cell script animation -> must not reach host or echo back.
                    ScriptAnimationRequest anim{};
                    anim.FormID = 0x66001u;
                    anim.EventName = "open";
                    SendMsg(anim);
                    m_actionTime = std::chrono::steady_clock::now();
                }
                else if (m_mode == "obj-guest")
                {
                    AssignObjectsRequest req{};
                    ObjectData door{};
                    door.Id = {0, 0x66001u};
                    door.CellId = {0, 0x9644u};
                    req.Objects.push_back(door);
                    ObjectData chest = MakeTestObject(0x66002u, 99);
                    chest.CellId = {0, 0x9644u};
                    chest.WorldSpaceId = {};
                    req.Objects.push_back(chest);
                    SendMsg(req);
                }
            }
            else if (m_mode == "inv-origin-burst")
            {
                if (pResp->Cookie == 792 && m_assignResponses.size() == 2 &&
                    m_assignResponses.front().owner && pResp->Owner)
                {
                    // The same session sends both ordinary removals in reliable order before any recovery delay.
                    const auto& first = m_assignResponses.front();
                    SendInvDelta(first.serverId, first.ownershipEpoch, -9, 891);
                    SendInvDelta(pResp->ServerId, pResp->OwnershipEpoch, -9, 892);
                    // Same target and unchanged revision must still acknowledge the later clamp.
                    SendInvDelta(pResp->ServerId, pResp->OwnershipEpoch, -1, 893);
                    SendInvDelta(first.serverId, first.ownershipEpoch, 17, 891); // duplicate cannot add stock
                    for (const uint32_t cookie : {793u, 794u})
                    {
                        auto request = MakeNpcAssignRequest(cookie, 0x55030u + cookie - 793u, 0x6789u);
                        request.WorldSpaceId = {};
                        SendMsg(request);
                    }
                }
                if (pResp->Cookie == 793 || pResp->Cookie == 794)
                {
                    std::cout << "[client] INV_BURST_CANONICAL: Cookie=" << pResp->Cookie
                              << " ServerId=" << pResp->ServerId << " Gold=" << SumGold(pResp->CurrentInventory)
                              << '\n' << std::flush;
                    if (pResp->Cookie == 794)
                        m_actionTime = std::chrono::steady_clock::now();
                }
            }
            else if (m_mode == "inv-origin-converge" && pResp->Cookie == 791)
            {
                // Phase 0: request -9 against 5 gold (clamped to -5, canonical = 0) -> server pushes Cookie=0 convergence snapshot.
                SendInvDelta(pResp->ServerId, pResp->OwnershipEpoch, -9, 891);
                m_originConvergeStage = 1;
                m_actionTime = std::chrono::steady_clock::now();
            }
            else if (m_mode == "inv-concurrent-looter" && pResp->Cookie == 772)
            {
                std::cout << "[client] INV_CONCURRENT_FINAL: Gold=" << SumGold(pResp->CurrentInventory) << '\n' << std::flush;
                m_invOracleDone = true;
                m_invOraclePassed = true;
            }
            else if (m_mode == "inv-order" && m_assignResponses.size() == 1)
            {
                const uint32_t sId = pResp->ServerId;
                const uint32_t epoch = pResp->OwnershipEpoch;
                std::cout << "[client] Sending stale-epoch -30 (epoch=" << (epoch + 5)
                          << ") then valid-epoch -15 (epoch=" << epoch << ") on ServerId=" << sId << "\n" << std::flush;
                SendInvDelta(sId, epoch + 5u, -30);
                SendInvDelta(sId, epoch, -15);
                SendMsg(MakeNpcAssignRequest(302, 0x55004u, 0x6789u));
            }
            else if (m_mode == "inv-order" && m_assignResponses.size() == 2)
            {
                const int32_t g = SumGold(pResp->CurrentInventory);
                m_invOracleDone = true;
                m_invOraclePassed = (g == 85);
                std::cout << "[client] INV_ORDER_ORACLE: final_gold=" << g << "\n" << std::flush;
            }
            else if (m_mode == "fault-stateful-storm" && pResp->Cookie == 941)
            {
                const uint32_t sId = pResp->ServerId;
                const uint32_t epoch = pResp->OwnershipEpoch;
                // Blast 20x duplicate OperationId=9001 (-10 gold) interleaved with out-of-order & stale-epoch movement.
                for (int i = 0; i < 20; ++i)
                {
                    SendInvDelta(sId, epoch, -10, 9001);
                    if (i == 3) SendMovement(sId, 500, 10.f, epoch);
                    if (i == 6) SendMovement(sId, 100, 20.f, epoch);
                    if (i == 9) SendMovement(sId, 499, 30.f, epoch);
                    if (i == 12) SendMovement(sId, 999, 99.f, epoch + 3u);
                    if (i == 15) SendMovement(sId, 501, 40.f, epoch);
                }
                m_faultStormNpcDone = true;
                if (m_faultStormNpcDone && m_faultStormObjDone)
                    m_invDisconnectMidDone = true;
            }
            else if (m_mode == "fault-stateful-verify" && pResp->Cookie == 951)
            {
                m_faultVerifyNpcGold = SumGold(pResp->CurrentInventory);
                std::cout << "[client] FAULT_VERIFY_NPC: Gold=" << m_faultVerifyNpcGold << "\n" << std::flush;
                if (m_faultVerifyNpcGold >= 0 && m_faultVerifyObjGold >= 0)
                {
                    m_invOracleDone = true;
                    m_invOraclePassed = (m_faultVerifyNpcGold == 90 && m_faultVerifyObjGold == 85);
                }
            }
            return;
        }

        if (opcode == kCharacterSpawnRequest)
        {
            auto pSpawn = CastUnique<CharacterSpawnRequest>(std::move(pMessage));
            ++m_spawnCount;
            if (m_mode == "obj-guest" && pSpawn->IsPlayer && m_objOtherPlayerServerId == 0)
                m_objOtherPlayerServerId = pSpawn->ServerId;

            if (m_mode.starts_with("movement-cell-observer") && pSpawn->IsPlayer)
                std::cout << "[client] MOVEMENT_CELL: Cell=" << std::hex << pSpawn->CellId.BaseId
                          << std::dec << " X=" << pSpawn->Position.x << '\n' << std::flush;

            if (m_mode == "inv-concurrent-looter" && !m_sentStaleOwnership)
            {
                m_sentStaleOwnership = true;
                // Owner sends -3 and looter sends -4 concurrently against 5 gold; unmatched enchanted sword must apply 0.
                SendInvDelta(pSpawn->ServerId, pSpawn->OwnershipEpoch, -4, 801);
                RequestInventoryChanges unmatched{};
                unmatched.OperationId = 802;
                unmatched.ServerId = pSpawn->ServerId;
                unmatched.OwnershipEpoch = pSpawn->OwnershipEpoch;
                unmatched.Item.BaseId = GameId{0, 0x12EB7u};
                unmatched.Item.Count = -1;
                unmatched.Item.ExtraEnchantId = GameId{0, 0x9999u};
                unmatched.UpdateClients = true;
                SendMsg(unmatched);
            }

            if (m_mode == "health-late-observer" && !pSpawn->IsPlayer)
            {
                const auto& values = pSpawn->InitialActorValues.ActorValuesList;
                const auto health = values.find(24);
                std::cout << "[client] SPAWN_HEALTH: ServerId=" << pSpawn->ServerId
                          << " Present=" << (health != values.end() ? 1 : 0)
                          << " Health=" << (health != values.end() ? health->second : -1.f)
                          << '\n' << std::flush;
            }

            std::cout << "[client] CharacterSpawnRequest: ServerId=" << pSpawn->ServerId
                      << " FormId=" << std::hex << pSpawn->FormId.ModId << ":" << pSpawn->FormId.BaseId << std::dec
                      << " OwnershipEpoch=" << pSpawn->OwnershipEpoch
                      << " IsPlayer=" << (pSpawn->IsPlayer ? 1 : 0)
                      << "\n" << std::flush;
            return;
        }

        if (opcode == kNotifyPlayerCellChanged && m_mode == "inv-concurrent-owner" && !m_sentStaleOwnership && !m_assignResponses.empty())
        {
            m_sentStaleOwnership = true;
            const auto& actor = m_assignResponses.front();
            SendInvDelta(actor.serverId, actor.ownershipEpoch, -3, 800);
            return;
        }

        if (opcode == kNotifyPlayerCellChanged && m_mode == "inv-applied-owner" && !m_sentStaleOwnership && !m_assignResponses.empty())
        {
            m_sentStaleOwnership = true;
            const auto& actor = m_assignResponses.front();
            SendInvDelta(actor.serverId, actor.ownershipEpoch, -100, 741);
            SendInvDelta(actor.serverId, actor.ownershipEpoch, -1, 742);
            SendInvDelta(actor.serverId, actor.ownershipEpoch, 2, 743);
            return;
        }

        if (opcode == kNotifyPlayerRespawn && m_mode == "inv-respawn-idempotent")
        {
            const auto pRespawn = CastUnique<NotifyPlayerRespawn>(std::move(pMessage));
            std::cout << "[client] RESPAWN_GOLD_LOST: " << pRespawn->GoldLost << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifyLockChange && (m_mode == "obj-host" || m_mode == "obj-guest" || m_mode == "obj-intruder"))
        {
            const auto pLock = CastUnique<NotifyLockChange>(std::move(pMessage));
            std::cout << "[client] OBJ_LOCK: Base=" << std::hex << pLock->Id.BaseId << std::dec
                      << " Locked=" << (pLock->IsLocked ? 1 : 0) << " Level=" << int(pLock->LockLevel) << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifyActivate && (m_mode == "obj-host" || m_mode == "obj-guest" || m_mode == "obj-intruder"))
        {
            const auto pAct = CastUnique<NotifyActivate>(std::move(pMessage));
            std::cout << "[client] OBJ_ACTIVATE: Base=" << std::hex << pAct->Id.BaseId << std::dec
                      << " Activator=" << pAct->ActivatorId << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifyScriptAnimation && (m_mode == "obj-host" || m_mode == "obj-guest" || m_mode == "obj-intruder"))
        {
            const auto pAnim = CastUnique<NotifyScriptAnimation>(std::move(pMessage));
            std::cout << "[client] OBJ_ANIM: FormId=" << std::hex << pAnim->FormID << std::dec
                      << " Event=" << pAnim->EventName << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifyCausalInventoryCorrection &&
            (m_mode == "inv-origin-burst" || m_mode == "inv-origin-converge"))
        {
            const auto pSnap = CastUnique<NotifyCausalInventoryCorrection>(std::move(pMessage));
            const int32_t cGold = SumGold(pSnap->CurrentInventory);
            const uint64_t cAck = pSnap->AckOperationId;
            InventoryCorrectionApplied receipt;
            receipt.ServerId = pSnap->ServerId;
            receipt.OwnershipEpoch = pSnap->OwnershipEpoch;
            receipt.OperationId = cAck;
            if (m_negotiatedCapabilities & kCapInventoryCorrectionRevision)
                receipt.Revision = pSnap->Revision;
            if (m_mode == "inv-origin-burst")
            {
                std::cout << "[client] INV_BURST_SNAPSHOT: Ack=" << cAck
                          << " ServerId=" << pSnap->ServerId << " Epoch=" << pSnap->OwnershipEpoch
                          << " Gold=" << cGold << '\n' << std::flush;
                SendMsg(receipt);
                return;
            }

            std::cout << "[client] INV_ORIGIN_CAUSAL: Ack=" << cAck << " Rev=" << pSnap->Revision
                      << " Gold=" << cGold << '\n' << std::flush;
            ++m_originSnapshotsReceived;
            if (cAck == 891 && m_originConvergeStage == 1)
            {
                SendMsg(receipt);
                m_originConvergeStage = 2;
                m_actionTime = std::chrono::steady_clock::now();
            }
            else if (cAck == 892 && m_originConvergeStage == 3)
            {
                // This snapshot was already on the wire when a later local edit occurred.
                // Leave the old correction unconfirmed and send an ordinary, unclamped addition.
                m_originConvergeStage = 6;
                SendInvDelta(pSnap->ServerId, pSnap->OwnershipEpoch, 4, 893);
                SendInvDelta(pSnap->ServerId, pSnap->OwnershipEpoch, 4, 893);
                SendMsg(receipt); // stale receipt races the newer operation and must not clear it
            }
            else if (cAck == 893 && m_originConvergeStage == 6)
            {
                SendMsg(receipt);
                m_originConvergeStage = 4;
                m_actionTime = std::chrono::steady_clock::now();
            }
            return;
        }

        if (opcode == kNotifyInventoryTransferResult)
        {
            const auto pRes = CastUnique<NotifyInventoryTransferResult>(std::move(pMessage));
            const char* pResultStr = pRes->Result == InventoryTransfer::Result::Applied ? "Applied"
                : (pRes->Result == InventoryTransfer::Result::Rejected ? "Rejected" : "RecoveryRequired");
            std::cout << "[client] TRANSFER_RESULT: SessionId=" << pRes->Transfer.SessionId
                      << " Op=" << pRes->Transfer.OperationId
                      << " Result=" << pResultStr
                      << " AppliedQty=" << pRes->AppliedQuantity
                      << " SrcCount=" << (pRes->Source ? static_cast<long long>(pRes->Source->Count) : -1ll)
                      << " SrcRev=" << (pRes->Source ? pRes->Source->Revision : 0ull)
                      << " DstCount=" << (pRes->Destination ? static_cast<long long>(pRes->Destination->Count) : -1ll)
                      << " DstRev=" << (pRes->Destination ? pRes->Destination->Revision : 0ull)
                      << '\n' << std::flush;

            if (m_mode == "inv-transfer-door" && pRes->Transfer.OperationId == 100 && !m_transferDone)
            {
                InventoryTransferApplied ack{};
                ack.Transfer = pRes->Transfer;
                SendMsg(ack);
                m_transferDone = true;
            }
            else if (m_mode == "inv-transfer-race" && pRes->Transfer.OperationId == 101)
            {
                if (!m_profileReleaseFile.empty())
                {
                    if (FILE* fp = std::fopen(m_profileReleaseFile.string().c_str(), "w"))
                    {
                        std::fprintf(fp, "%llu %llu %llu %llu %u %u %u %u %u\n",
                                     static_cast<unsigned long long>(m_transferSession.SessionId),
                                     static_cast<unsigned long long>(m_transferSession.SecretHigh),
                                     static_cast<unsigned long long>(m_transferSession.SecretLow),
                                     static_cast<unsigned long long>(pRes->Transfer.OperationId),
                                     pRes->Transfer.Source.ServerId,
                                     pRes->Transfer.Source.OwnershipEpoch,
                                     pRes->Transfer.Destination.ServerId,
                                     pRes->Transfer.Destination.OwnershipEpoch,
                                     1u);
                        std::fclose(fp);
                    }
                }
                if (m_claimId != 99) // claimId 99 intentionally skips ack & disconnects to test cross-session recovery
                {
                    InventoryTransferApplied ack{};
                    ack.Transfer = pRes->Transfer;
                    SendMsg(ack);
                }
                m_transferDone = true;
            }
            return;
        }

        if (opcode == kNotifyInventoryTransferObservation)
        {
            const auto pObs = CastUnique<NotifyInventoryTransferObservation>(std::move(pMessage));
            std::cout << "[client] TRANSFER_OBSERVATION: Base=" << std::hex << pObs->Stack.BaseId.BaseId << std::dec
                      << " SrcId=" << (pObs->Source ? pObs->Source->Binding.ServerId : 0u)
                      << " SrcCount=" << (pObs->Source ? static_cast<long long>(pObs->Source->Stack.Count) : -1ll)
                      << " SrcRev=" << (pObs->Source ? pObs->Source->Stack.Revision : 0ull)
                      << " DstId=" << (pObs->Destination ? pObs->Destination->Binding.ServerId : 0u)
                      << " DstCount=" << (pObs->Destination ? static_cast<long long>(pObs->Destination->Stack.Count) : -1ll)
                      << " DstRev=" << (pObs->Destination ? pObs->Destination->Stack.Revision : 0ull)
                      << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifyInventorySnapshot && m_mode == "inv-handoff-receiver")
        {
            const auto pSnap = CastUnique<NotifyInventorySnapshot>(std::move(pMessage));
            const int32_t cGold = SumGold(pSnap->CurrentInventory);
            std::cout << "[client] INV_HANDOFF_SNAPSHOT: Cookie=" << pSnap->Cookie
                      << " ServerId=" << pSnap->ServerId << " Epoch=" << pSnap->OwnershipEpoch
                      << " Gold=" << cGold << '\n' << std::flush;
            if (pSnap->Cookie == 901)
            {
                m_invOracleDone = true;
                m_invOraclePassed = cGold == 5;
            }
            return;
        }

        if (opcode == kNotifyInventorySnapshot && m_mode == "inv-origin-converge")
        {
            const auto pSnap = CastUnique<NotifyInventorySnapshot>(std::move(pMessage));
            std::cout << "[client] INV_ORIGIN_SNAPSHOT: Cookie=" << pSnap->Cookie
                      << " Rev=" << pSnap->Revision
                      << " Gold=" << SumGold(pSnap->CurrentInventory) << '\n' << std::flush;
            if (pSnap->Cookie == 901 && m_originConvergeStage == 5)
            {
                m_invOracleDone = true;
                m_invOraclePassed = (m_originSnapshotsReceived == 3 && SumGold(pSnap->CurrentInventory) == 4);
            }
            return;
        }

        if (opcode == kNotifyInventoryChanges && m_mode == "inv-applied-observer")
        {
            const auto pNotify = CastUnique<NotifyInventoryChanges>(std::move(pMessage));
            std::cout << "[client] INV_APPLIED: Count=" << pNotify->Item.Count << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifyInventoryChanges && m_mode == "fault-stateful-observer")
        {
            const auto pNotify = CastUnique<NotifyInventoryChanges>(std::move(pMessage));
            std::cout << "[client] FAULT_OBSERVER_INV: ServerId=" << pNotify->ServerId
                      << " Count=" << pNotify->Item.Count << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifyInventoryChanges && (m_mode == "inv-concurrent-owner" || m_mode == "inv-concurrent-looter"))
        {
            const auto pNotify = CastUnique<NotifyInventoryChanges>(std::move(pMessage));
            std::cout << "[client] INV_CONCURRENT_RELAY: Base=" << std::hex << pNotify->Item.BaseId.BaseId
                      << std::dec << " Count=" << pNotify->Item.Count << '\n' << std::flush;
            if (m_mode == "inv-concurrent-looter")
            {
                auto oracle = MakeNpcAssignRequest(772, 0x55009u, 0x6789u);
                oracle.WorldSpaceId = {};
                SendMsg(oracle);
            }
            return;
        }

        if (opcode == kTeleportCommandResponse && m_mode == "movement-cell-observer-tp")
        {
            const auto pTp = CastUnique<TeleportCommandResponse>(std::move(pMessage));
            std::cout << "[client] TP_RESULT: Cell=" << std::hex << pTp->CellId.BaseId
                      << std::dec << " X=" << pTp->Position.x << '\n' << std::flush;
            return;
        }

        if (opcode == kNotifyPlayerCellChanged && m_mode.starts_with("movement-cell-observer"))
        {
            ++m_cellChangeCount;
            if (m_mode == "movement-cell-observer-tp")
            {
                if (m_cellChangeCount == 1 || m_cellChangeCount == 2)
                {
                    TeleportCommandRequest req{};
                    req.TargetPlayer = "TpTarget";
                    SendMsg(req);
                }
                return;
            }
            if (m_cellChangeCount == 2)
            {
                if (m_mode.ends_with("-exterior"))
                {
                    ShiftGridCellRequest enter;
                    enter.PlayerCell = {0, 0x9650u};
                    enter.WorldSpaceId = {0, 0x3Cu};
                    SendMsg(enter);
                }
                else if (m_mode.ends_with("-ext-teleport"))
                {
                    ShiftGridCellRequest enter;
                    enter.PlayerCell = {0, 0x9650u};
                    enter.WorldSpaceId = {0, 0x3Cu};
                    enter.CenterCoords = {20, 0};
                    SendMsg(enter);
                }
                else if (m_mode.ends_with("-worldspace"))
                {
                    ShiftGridCellRequest enter;
                    enter.PlayerCell = {0, 0x9650u};
                    enter.WorldSpaceId = {0, 0x1A26Fu};
                    enter.CenterCoords = {0, 0};
                    SendMsg(enter);
                }
                else
                {
                    EnterInteriorCellRequest enter;
                    enter.CellId = {0, 0x9650u};
                    SendMsg(enter);
                }
            }
            return;
        }

        if (opcode == kNotifyPlayerCellChanged && m_mode.starts_with("movement-cell-owner") && !m_sentStaleOwnership && !m_assignResponses.empty())
        {
            m_sentStaleOwnership = true;
            const auto& player = m_assignResponses.front();
            if (m_mode.ends_with("-tp"))
            {
                SendMovement(player.serverId, 100, 100.f, player.ownershipEpoch);
                EnterInteriorCellRequest enter{};
                enter.CellId = {0, 0x9650u};
                SendMsg(enter); // Observer queries /tp here before any 0x9650 movement arrives.
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
                SendMovement(player.serverId, 102, 250.f, player.ownershipEpoch, {0, 0x9650u}, {});
                SendMsg(enter); // Second reliable marker triggers second /tp query after 0x9650 movement.
                return;
            }
            if (m_mode.ends_with("-ext-teleport"))
            {
                SendMovement(player.serverId, 100, 100.f, player.ownershipEpoch, {0, 0x9644u}, {0, 0x3Cu});
                EnterExteriorCellRequest enter{};
                enter.CellId = {0, 0x9650u};
                enter.WorldSpaceId = {0, 0x3Cu};
                enter.CurrentCoords = {20, 0};
                SendMsg(enter);
                SendMovement(player.serverId, 103, 103.f, player.ownershipEpoch, {0, 0x9644u}, {0, 0x3Cu});
                SendMovement(player.serverId, 102, 82022.f, player.ownershipEpoch, {0, 0x9650u}, {0, 0x3Cu});
                SendMsg(enter);
                return;
            }
            if (m_mode.ends_with("-worldspace"))
            {
                SendMovement(player.serverId, 100, 100.f, player.ownershipEpoch, {0, 0x9644u}, {0, 0x3Cu});
                EnterExteriorCellRequest enter{};
                enter.CellId = {0, 0x9650u};
                enter.WorldSpaceId = {0, 0x1A26Fu};
                enter.CurrentCoords = {0, 0};
                SendMsg(enter);
                SendMovement(player.serverId, 103, 103.f, player.ownershipEpoch, {0, 0x9644u}, {0, 0x3Cu});
                SendMovement(player.serverId, 102, 102.f, player.ownershipEpoch, {0, 0x9650u}, {0, 0x1A26Fu});
                SendMsg(enter);
                return;
            }
            SendMovement(player.serverId, 100, 100.f, player.ownershipEpoch);
            const auto sendTransition = [&](auto& aEntry, GameId aWorldSpace)
            {
                aEntry.CellId = {0, 0x9650u};
                SendMsg(aEntry);
                SendMovement(player.serverId, 103, 103.f, player.ownershipEpoch);
                SendMovement(player.serverId, 102, 102.f, player.ownershipEpoch, aEntry.CellId, aWorldSpace);
                SendMsg(aEntry); // A reliable marker after both snapshots lets the observer query the new cell.
            };
            if (m_mode.ends_with("-exterior"))
            {
                EnterExteriorCellRequest enter;
                enter.WorldSpaceId = {0, 0x3Cu};
                enter.CurrentCoords = {};
                sendTransition(enter, enter.WorldSpaceId);
            }
            else
            {
                EnterInteriorCellRequest enter;
                sendTransition(enter, {});
            }
            return;
        }

        if (opcode == kNotifyPlayerCellChanged && m_mode == "dyn-adopt-creator" && m_dynAdoptStage == 0 && !m_assignResponses.empty())
        {
            // The looter entered the actor's cell: release the actor so the server hands it to the looter.
            const auto& actor = m_assignResponses.front();
            m_dynAdoptStage = 1;
            m_actionTime = std::chrono::steady_clock::now();
            std::cout << "[client] DYN_ADOPT_RELEASE: ServerId=" << actor.serverId << " Epoch=" << actor.ownershipEpoch << '\n' << std::flush;
            ReleaseMovementActor(actor.serverId, actor.ownershipEpoch);
            return;
        }

        if (opcode == kNotifyPlayerCellChanged && m_mode == "inv-handoff-owner" && !m_assignResponses.empty())
        {
            // The peer has entered the actor's cell. Close after Update to trigger the real disconnect handoff.
            m_invOracleDone = true;
            m_invOraclePassed = m_assignResponses.front().owner;
            return;
        }

        if (opcode == kNotifyPlayerCellChanged && m_mode == "movement-handoff-a" && !m_sentStaleOwnership && !m_assignResponses.empty())
        {
            m_sentStaleOwnership = true;
            const auto& target = m_assignResponses.front();
            ReleaseMovementActor(target.serverId, target.ownershipEpoch);
            return;
        }

        if (opcode == kServerReferencesMoveRequest && (m_mode == "qer-replica-observe" || IsQerReplicaOwner()))
        {
            const auto pSnapshot = CastUnique<ServerReferencesMoveRequest>(std::move(pMessage));
            for (const auto& [id, movement] : pSnapshot->Updates)
                std::cout << "[client] QER_MOVEMENT: ServerId=" << id << " X=" << movement.Position.x << '\n' << std::flush;
            return;
        }

        if (opcode == kServerReferencesMoveRequest &&
            (m_mode == "movement-handoff-a" || m_mode == "movement-handoff-b" || m_mode.starts_with("movement-cell-observer")))
        {
            const auto pSnapshot = CastUnique<ServerReferencesMoveRequest>(std::move(pMessage));
            for (const auto& [id, movement] : pSnapshot->Updates)
            {
                const auto epoch = pSnapshot->OwnershipEpochs.find(id);
                std::cout << "[client] MOVEMENT_RELAY: Tick=" << pSnapshot->Tick
                          << " Epoch=" << (epoch == pSnapshot->OwnershipEpochs.end() ? 0 : epoch->second)
                          << " X=" << movement.Position.x << " ServerId=" << id << '\n' << std::flush;
            }
            return;
        }

        if (opcode == kNotifyOwnershipTransfer)
        {
            auto pTransfer = CastUnique<NotifyOwnershipTransfer>(std::move(pMessage));
            ++m_ownershipTransferCount;
            if (m_mode == "dyn-adopt-owner")
            {
                std::cout << "[client] DYN_TRANSFER: ServerId=" << pTransfer->ServerId << " Epoch=" << pTransfer->OwnershipEpoch
                          << " Dead=" << (pTransfer->CurrentActorData.IsDead ? 1 : 0)
                          << " Gold=" << SumGold(pTransfer->CurrentActorData.InitialInventory) << '\n' << std::flush;
                if (m_dynAdoptStage == 3)
                {
                    m_dynAdoptStage = 4;
                    m_actionTime = std::chrono::steady_clock::now();
                }
            }
            if (m_mode == "inv-handoff-receiver" && pTransfer->OwnershipEpoch > 1)
            {
                // Reliable delivery places the expired request before the current request.
                RequestInventorySnapshot request{};
                request.ServerId = pTransfer->ServerId;
                request.OwnershipEpoch = pTransfer->OwnershipEpoch - 1;
                request.Cookie = 900;
                SendMsg(request);
                request.OwnershipEpoch = pTransfer->OwnershipEpoch;
                request.Cookie = 901;
                SendMsg(request);
            }
            else if (m_mode == "dyn-adopt-looter" && pTransfer->OwnershipEpoch == 2 && !m_dynLooted)
            {
                // The new owner kills the actor and takes its gold while the creator is away.
                m_dynLooted = true;
                m_actionTime = std::chrono::steady_clock::now();
                RequestDeathStateChange death{};
                death.Id = pTransfer->ServerId;
                death.OwnershipEpoch = pTransfer->OwnershipEpoch;
                death.IsDead = true;
                SendMsg(death);
                SendInvDelta(pTransfer->ServerId, pTransfer->OwnershipEpoch, -5);
                std::cout << "[client] DYN_LOOTED: ServerId=" << pTransfer->ServerId << '\n' << std::flush;
            }
            else if (m_mode == "movement-handoff-b" && pTransfer->OwnershipEpoch == 2)
            {
                SendMovement(pTransfer->ServerId, 10, 10.f, 2u);
                ReleaseMovementActor(pTransfer->ServerId, 2u);
            }
            else if (m_mode == "movement-handoff-a" && pTransfer->OwnershipEpoch == 3)
            {
                SendMovement(pTransfer->ServerId, 200, 900.f, 1u);
                SendMsg(MakeNpcAssignRequest(705, 0x22345u, 0x6789u));
            }
            else if (IsQerMode() && QerKind() == "party-lifecycle-guest" && !m_qerSentPartyLeave)
            {
                m_qerSentPartyLeave = true;
                SendMsg(PartyLeaveRequest{});
            }
            std::cout << "[client] NotifyOwnershipTransfer: ServerId=" << pTransfer->ServerId
                      << " OwnerPlayerId=" << pTransfer->OwnerPlayerId
                      << " OwnershipEpoch=" << pTransfer->OwnershipEpoch
                      << "\n" << std::flush;
            return;
        }
    }

    void OnDisconnected(EDisconnectReason aReason) override
    {
        m_disconnected = true;
        std::cout << "[client] OnDisconnected: Reason=" << DisconnectReasonToStr(aReason) << "\n" << std::flush;
    }

    void OnUpdate() override {}

    struct AssignRecord
    {
        uint32_t cookie{};
        uint32_t serverId{};
        uint32_t ownershipEpoch{};
        bool owner{};
    };

    bool m_connected{false};
    bool m_disconnected{false};
    bool m_receivedShutdown{false};
    bool m_profileReady{false};
    bool m_profileTraceOverflow{false};
    uint32_t m_profileRound{};
    uint32_t m_profileReadyRound{};
    std::chrono::milliseconds m_profileShutdownHold{};
    std::chrono::steady_clock::time_point m_profileShutdownUntil{};
    bool m_profileGrantedThisUpdate{false};
    uint32_t m_profilePlayerId{0};
    std::filesystem::path m_profileReleaseFile;
    std::vector<ProfileOwnershipSample> m_profileReleases;
    std::vector<ProfileOwnershipSample> m_profileGrants;
    std::map<std::pair<uint32_t, uint32_t>, int64_t> m_profileFirstMoves;
    std::vector<std::pair<uint64_t, int64_t>> m_profileTrace;
    std::unordered_set<uint32_t> m_profileSeen;
    bool m_gotAuthResponse{false};
    bool m_sentDupAuth{false};
    bool m_sentAssign{false};
    bool m_sentStaleOwnership{false};
    bool m_sentDupPlayerAssign{false};
    bool m_sentInvSetup{false};
    bool m_invOracleDone{false};
    bool m_invOraclePassed{false};
    int m_originConvergeStage{0};
    int m_dynAdoptStage{0}; // dyn-adopt-creator: 1 released, 2 re-registered, 3 answered
    bool m_dynLooted{false};
    uint64_t m_negotiatedCapabilities{};
    InventoryTransfer::SessionToken m_transferSession{};
    bool m_hasTransferPlayer{false};
    uint32_t m_transferPlayerServerId{};
    uint32_t m_transferPlayerEpoch{};
    bool m_transferDone{false};
    int m_originSnapshotsReceived{0};
    uint32_t m_objPlayerServerId{0};
    uint32_t m_objOtherPlayerServerId{0};
    bool m_invDisconnectMidDone{false};
    bool m_faultStormNpcDone{false};
    bool m_faultStormObjDone{false};
    int32_t m_faultVerifyNpcGold{-1};
    int32_t m_faultVerifyObjGold{-1};
    size_t m_forgeOffset{0};
    size_t m_spawnCount{0};
    size_t m_cellChangeCount{0};
    size_t m_ownershipTransferCount{0};
    size_t m_assignObjResponses{0};
    bool m_sentSetTime{false};
    bool m_sentBig{false};
    int m_setTimeResult{-1};
    long long m_claimId{-1};
    bool m_sentQuest{false};
    bool m_createdParty{false};
    uint32_t m_qerPartyGuestId{0};
    bool m_qerSentLeaderChange{false};
    bool m_qerSentPartyLeave{false};

    // quest-sync: send one StageUpdate (stage = --claim-id) for a non-misc quest type, once, after joining the party.
    void SendQuestUpdateOnce()
    {
        if (m_sentQuest) return;
        m_sentQuest = true;
        RequestQuestUpdate req{};
        req.Id = GameId(0x0, 0x0A0001);
        req.Stage = static_cast<uint16_t>(m_claimId >= 0 ? m_claimId : 10);
        req.Status = RequestQuestUpdate::StageUpdate;
        req.ClientQuestType = 2;
        std::cout << "[client] Sending RequestQuestUpdate stage=" << req.Stage << '\n' << std::flush;
        SendMsg(req);
    }
    std::vector<AssignRecord> m_assignResponses;
    std::chrono::steady_clock::time_point m_authResponseTime{};
    std::chrono::steady_clock::time_point m_actionTime{};

private:
    std::string m_mode;
    std::string m_password;
};

int main(int argc, char** argv)
{
    std::string host = "127.0.0.1";
    int port = 10599;
    std::string password = "";
    std::string mode = "valid";
    int timeoutMs = 5000;
    long long claimId = -1;
    unsigned long long opId = 0;
    size_t forgeOffset = 0;
    std::filesystem::path profileReleaseFile;
    int profileShutdownHoldMs = 0;

    for (int i = 1; i < argc; ++i)
    {
        std::string arg = argv[i];
        if (arg == "--host" && i + 1 < argc) host = argv[++i];
        else if (arg == "--port" && i + 1 < argc) port = std::stoi(argv[++i]);
        else if (arg == "--password" && i + 1 < argc) password = argv[++i];
        else if (arg == "--mode" && i + 1 < argc) mode = argv[++i];
        else if (arg == "--claim-id" && i + 1 < argc) claimId = std::stoll(argv[++i]);
        else if (arg == "--op-id" && i + 1 < argc) opId = std::stoull(argv[++i]);
        else if (arg == "--profile-release-file" && i + 1 < argc) profileReleaseFile = argv[++i];
        else if (arg == "--profile-shutdown-hold-ms" && i + 1 < argc) profileShutdownHoldMs = std::stoi(argv[++i]);
        else if (arg == "--forge-offset" && i + 1 < argc) forgeOffset = std::stoul(argv[++i]);
        else if (arg == "--timeout-ms" && i + 1 < argc) timeoutMs = std::stoi(argv[++i]);
    }

    // Safety guard: strictly loopback only
    if (host != "127.0.0.1")
    {
        std::cerr << "[client] REFUSED: only 127.0.0.1 loopback is permitted.\n";
        return 2;
    }

    const bool cReplicationProfile = mode == "replication-source" || mode == "replication-observer";
    if (cReplicationProfile && (claimId < 1 || claimId > 128))
    {
        std::cerr << "[client] The replication profile requires an actor count between 1 and 128 in --claim-id.\n";
        return 2;
    }

    const std::string endpoint = host + ":" + std::to_string(port);
    std::cout << "[client] Mode=" << mode << " Endpoint=" << endpoint << "\n" << std::flush;

    HeadlessClient client(mode, password);
    client.m_forgeOffset = forgeOffset;
    client.m_claimId = claimId;
    client.m_dupOpId = opId;
    client.m_profileReleaseFile = std::move(profileReleaseFile);
    if (cReplicationProfile)
    {
        client.m_profileShutdownHold = std::chrono::milliseconds(profileShutdownHoldMs);
    }
    if (!client.ConnectByIp(endpoint))
    {
        std::cerr << "[client] ConnectByIp failed for " << endpoint << "\n";
        return 1;
    }

    const auto start = std::chrono::steady_clock::now();
    auto nextMovement = start;
    if (cReplicationProfile)
        client.m_profileTrace.reserve(HeadlessClient::kProfileTraceCapacity);
    while (true)
    {
        client.Update();
        if (client.m_profileGrantedThisUpdate && !client.m_receivedShutdown)
        {
            client.m_profileGrantedThisUpdate = false;
            client.SendProfileMovement();
            nextMovement = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));

        const auto now = std::chrono::steady_clock::now();
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - start).count();

        if (client.m_disconnected)
            break;

        if ((mode == "inv-handoff-owner" || mode == "inv-handoff-receiver") && client.m_invOracleDone)
        {
            client.Close();
            break;
        }

        if (cReplicationProfile && client.m_profileReady && !client.m_receivedShutdown)
        {
            client.AdvanceProfileHandoff();
            if (!client.m_assignResponses.empty() && now >= nextMovement)
            {
                client.SendProfileMovement();
                nextMovement = now + std::chrono::milliseconds(100);
            }
        }

        if ((cReplicationProfile || mode == "hold" || mode == "broadcast-sender" || mode == "broadcast-observer") &&
            client.m_receivedShutdown && now >= client.m_profileShutdownUntil)
        {
            client.Close();
            break;
        }

        if (mode == "valid" && client.m_gotAuthResponse)
        {
            const auto sinceAuth = std::chrono::duration_cast<std::chrono::milliseconds>(now - client.m_authResponseTime).count();
            if (sinceAuth >= 600)
            {
                std::cout << "[client] Closing cleanly after receiving auth response.\n" << std::flush;
                client.Close();
                break;
            }
        }

        if ((mode == "bigcount" || mode == "chat-prespawn" || mode == "forge-anim" || mode == "forge-auth") && client.m_sentBig)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));
            client.Close();
            break;
        }

        if (mode == "quest-sync" && client.m_gotAuthResponse)
        {
            // The leader (claim-id 10) creates the party once the guest is connected; auto party join then adds the
            // guest. Both send their quest update only after the party exists.
            const bool isLeader = client.m_claimId == 10;
            const auto sinceAuthQ = std::chrono::duration_cast<std::chrono::milliseconds>(now - client.m_authResponseTime).count();
            if (isLeader && sinceAuthQ >= 3000 && !client.m_createdParty)
            {
                client.m_createdParty = true;
                PartyCreateRequest createReq{};
                std::cout << "[client] Sending PartyCreateRequest" << '\n' << std::flush;
                client.SendMsg(createReq);
            }
            if (sinceAuthQ >= (isLeader ? 4500 : 3500))
                client.SendQuestUpdateOnce();
        }

        if (mode == "settime" && client.m_setTimeResult >= 0)
        {
            client.Close();
            break;
        }

        if (mode == "dup-auth" && client.m_sentDupAuth)
        {
            const auto sinceAuth = std::chrono::duration_cast<std::chrono::milliseconds>(now - client.m_authResponseTime).count();
            if (sinceAuth >= 2500)
            {
                std::cout << "[client] 2.5s elapsed after duplicate auth without disconnect; closing.\n" << std::flush;
                client.Close();
                break;
            }
        }

        if ((mode == "stale-ownership" && client.m_sentStaleOwnership) ||
            (mode == "dup-assign-player" && client.m_sentDupPlayerAssign))
        {
            const auto sinceAction = std::chrono::duration_cast<std::chrono::milliseconds>(now - client.m_actionTime).count();
            if (sinceAction >= 1000)
            {
                client.Close();
                break;
            }
        }

        if (mode.rfind("qer-", 0) == 0)
        {
            const std::string kind = mode.substr(4, mode.find(':') - 4);
            const size_t expected = ExpectedQerAssignResponses(kind);
            if (kind != "hold" && kind != "party-hold" && kind != "party-lifecycle-host" && kind != "party-lifecycle-guest" && !client.IsQerReplicaOwner() && client.m_assignResponses.size() >= expected)
            {
                if (client.m_actionTime.time_since_epoch().count() == 0)
                    client.m_actionTime = now;
                if (std::chrono::duration_cast<std::chrono::milliseconds>(now - client.m_actionTime).count() >= 400)
                {
                    client.Close();
                    break;
                }
            }
        }

        if ((mode == "action-replay" && client.m_assignResponses.size() >= 2) ||
            (client.IsMovementOrderMode() && client.m_assignResponses.size() >= 3) ||
            (mode == "movement-handoff-a" && client.m_assignResponses.size() >= 6))
        {
            client.Close();
            break;
        }

        if (mode == "health-late-observer" && client.m_spawnCount >= 1)
        {
            client.Close();
            break;
        }

        if (mode.rfind("health-", 0) == 0 && mode != "health-npc-owner" && mode != "health-late-observer" && client.m_sentAssign &&
            std::chrono::duration_cast<std::chrono::milliseconds>(now - client.m_actionTime).count() >= 1000)
        {
            client.Close();
            break;
        }

        if ((mode == "dyn-register-once" || mode == "stale-epoch-events" || mode == "legacy-epoch-events") && client.m_assignResponses.size() >= 1)
        {
            const auto sinceAction = std::chrono::duration_cast<std::chrono::milliseconds>(now - client.m_actionTime).count();
            if (sinceAction >= 400)
            {
                client.Close();
                break;
            }
        }

        if ((mode == "dup-assign-npc" || mode == "dup-assign-dynamic" || mode == "dyn-diff-base") && client.m_assignResponses.size() >= 2)
        {
            const auto sinceAction = std::chrono::duration_cast<std::chrono::milliseconds>(now - client.m_actionTime).count();
            if (sinceAction >= 400)
            {
                client.Close();
                break;
            }
        }

        if (mode == "dyn-adopt-creator")
        {
            const auto cSinceAction = now - client.m_actionTime;
            if (client.m_dynAdoptStage == 1 && cSinceAction >= std::chrono::milliseconds(1500))
            {
                // The creator registers the same reference again with its stale view: alive, 5 gold.
                client.m_dynAdoptStage = 2;
                client.SendMsg(client.MakeDynAdoptRequest(422));
            }
            else if (client.m_dynAdoptStage == 3 && cSinceAction >= std::chrono::milliseconds(400))
            {
                client.Close();
                break;
            }
        }

        if (mode == "dyn-adopt-owner")
        {
            const auto cSinceAction = now - client.m_actionTime;
            if (client.m_dynAdoptStage == 1 && cSinceAction >= std::chrono::milliseconds(500))
            {
                client.m_dynAdoptStage = 2;
                client.SendMsg(client.MakeDynAdoptRequest(432, 0xEF2u));
            }
            else if (client.m_dynAdoptStage == 4 && cSinceAction >= std::chrono::milliseconds(400))
            {
                client.Close();
                break;
            }
        }

        if (mode == "dyn-adopt-looter" && client.m_dynLooted && now - client.m_actionTime >= std::chrono::milliseconds(4000))
        {
            client.Close();
            break;
        }

        if (mode == "inv-origin-burst" && client.m_assignResponses.size() == 4 &&
            now - client.m_actionTime >= std::chrono::milliseconds(2200))
        {
            client.Close();
            break;
        }

        if (mode == "inv-origin-converge" && !client.m_assignResponses.empty())
        {
            const auto sinceAction = std::chrono::duration_cast<std::chrono::milliseconds>(now - client.m_actionTime).count();
            const auto& actor = client.m_assignResponses.front();
            if (client.m_originConvergeStage == 2 && sinceAction >= 1150)
            {
                // Phase 1: unmatched removal on 0 gold (applied=0, revision unchanged) -> server pushes Cookie=0 snapshot.
                client.m_originConvergeStage = 3;
                client.m_actionTime = now;
                client.SendInvDelta(actor.serverId, actor.ownershipEpoch, -2, 892);
            }
            else if (client.m_originConvergeStage == 4 && sinceAction >= 1150)
            {
                // Phase 2: stale-epoch RequestInventorySnapshot must be rejected; valid-epoch Cookie=901 returns snapshot.
                client.m_originConvergeStage = 5;
                client.m_actionTime = now;
                RequestInventorySnapshot staleReq{};
                staleReq.ServerId = actor.serverId;
                staleReq.OwnershipEpoch = actor.ownershipEpoch + 5;
                staleReq.Cookie = 900;
                client.SendMsg(staleReq);

                RequestInventorySnapshot validReq{};
                validReq.ServerId = actor.serverId;
                validReq.OwnershipEpoch = actor.ownershipEpoch;
                validReq.Cookie = 901;
                client.SendMsg(validReq);
            }
        }

        if ((mode == "inv-conservation" || mode == "inv-dup-delta" || mode == "inv-order" || mode == "inv-delta-bounds" || mode == "inv-concurrent-looter" || mode == "inv-origin-converge" || mode == "dormancy-reenter" || mode == "forge-oversize-obj" || mode == "fault-stateful-verify") && client.m_invOracleDone)
        {
            client.Close();
            break;
        }

        if ((mode == "inv-disconnect-mid" || mode == "fault-stateful-storm") && client.m_invDisconnectMidDone)
        {
            client.Close();
            break;
        }

        if (elapsed >= timeoutMs)
        {
            std::cout << "[client] Timeout (" << timeoutMs << "ms) reached; closing.\n" << std::flush;
            client.Close();
            break;
        }
    }

    if (mode == "stale-ownership")
        return (client.m_gotAuthResponse && !client.m_assignResponses.empty() && client.m_sentStaleOwnership && client.m_ownershipTransferCount == 0) ? 0 : 1;

    if (mode.rfind("qer-", 0) == 0)
    {
        const std::string kind = mode.substr(4, mode.find(':') - 4);
        const size_t expected = ExpectedQerAssignResponses(kind);
        if (kind == "replica-observe" || kind == "party-lifecycle-guest")
            return client.m_gotAuthResponse ? 0 : 1;
        return (client.m_gotAuthResponse && client.m_assignResponses.size() >= expected) ? 0 : 1;
    }

    if (mode == "health-late-observer")
        return (client.m_gotAuthResponse && client.m_spawnCount >= 1) ? 0 : 1;

    if (mode.rfind("health-", 0) == 0)
        return (client.m_gotAuthResponse && client.m_sentAssign) ? 0 : 1;

    if (mode == "dyn-diff-base")
        return (client.m_gotAuthResponse && client.m_assignResponses.size() == 2 && client.m_assignResponses[0].serverId != client.m_assignResponses[1].serverId) ? 0 : 1;

    if (mode == "dyn-register-once" || mode == "stale-epoch-events" || mode == "legacy-epoch-events")
        return (client.m_gotAuthResponse && client.m_assignResponses.size() == 1) ? 0 : 1;

    if (mode == "dup-assign-npc" || mode == "dup-assign-dynamic")
        return (client.m_gotAuthResponse && client.m_assignResponses.size() == 2 && client.m_assignResponses[0].serverId == client.m_assignResponses[1].serverId) ? 0 : 1;

    if (mode == "dyn-adopt-creator")
        return (client.m_gotAuthResponse && client.m_dynAdoptStage == 3) ? 0 : 1;

    if (mode == "dyn-adopt-owner")
        return (client.m_gotAuthResponse && client.m_dynAdoptStage == 4) ? 0 : 1;

    if (mode == "dyn-adopt-looter")
        return (client.m_gotAuthResponse && client.m_dynLooted) ? 0 : 1;

    if (mode == "dup-assign-player")
        return (client.m_gotAuthResponse && client.m_sentDupPlayerAssign && client.m_assignResponses.size() == 1) ? 0 : 1;

    if (mode == "inv-conservation" || mode == "inv-dup-delta" || mode == "inv-order" || mode == "inv-delta-bounds" || mode == "inv-concurrent-looter" || mode == "inv-origin-converge" || mode == "dormancy-reenter" || mode == "forge-oversize-obj" || mode == "fault-stateful-verify")
        return (client.m_gotAuthResponse && client.m_invOracleDone && client.m_invOraclePassed) ? 0 : 1;

    if (mode == "inv-handoff-owner" || mode == "inv-handoff-receiver")
        return (client.m_gotAuthResponse && client.m_invOracleDone && client.m_invOraclePassed) ? 0 : 1;

    if (mode == "inv-disconnect-mid" || mode == "fault-stateful-storm")
        return (client.m_gotAuthResponse && client.m_invDisconnectMidDone) ? 0 : 1;

    if (cReplicationProfile)
    {
        if (client.m_profileTraceOverflow)
            std::cerr << "[client] replication profile trace reached capacity\n";
        for (const auto& [tick, counter] : client.m_profileTrace)
            std::cout << "[client] PROFILE_BATCH tick=" << tick << " counter=" << counter << '\n';
        for (const auto& sample : client.m_profileReleases)
            std::cout << "[client] PROFILE_RELEASE actor=" << sample.actorId << " epoch=" << sample.epoch << " counter=" << sample.counter << '\n';
        for (const auto& sample : client.m_profileGrants)
            std::cout << "[client] PROFILE_GRANT actor=" << sample.actorId << " epoch=" << sample.epoch << " owner=" << sample.ownerId
                      << " counter=" << sample.counter << '\n';
        for (const auto& [identity, counter] : client.m_profileFirstMoves)
            std::cout << "[client] PROFILE_RESUMED actor=" << identity.first << " epoch=" << identity.second << " counter=" << counter << '\n';
        return client.m_profileReady && client.m_receivedShutdown && !client.m_profileTraceOverflow ? 0 : 1;
    }

    return client.m_gotAuthResponse ? 0 : 1;
}
