// RQ/STAB-030: root-hit replication of environmental destruction chains.
// Covers the pure policy (idempotence predicate, per-target cooldown, flood budget, fail-closed table) and the wire contract
// of the two additive messages. Engine behaviour is verified natively, not here.
#include <TiltedCore/Stl.hpp>
#include <TiltedCore/Allocator.hpp>
#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/ViewBuffer.hpp>
#include <TiltedCore/Serialization.hpp>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <catch2/catch.hpp>

#include <EnvironmentalHitPolicy.h>
#include <Protocol.h>
#include <Messages/ClientMessageFactory.h>
#include <Messages/EnvironmentalHitRequest.h>
#include <Messages/NotifyEnvironmentalHit.h>
#include <Messages/ServerMessageFactory.h>

#include <cstdint>
#include <vector>

using namespace TiltedPhoques;

namespace
{
template <typename TMessage> std::vector<uint8_t> Encode(const TMessage& aMessage)
{
    Buffer buffer(1024);
    Buffer::Writer writer(&buffer);
    aMessage.Serialize(writer);
    const size_t bytes = (writer.GetBitPosition() + 7) / 8;
    return std::vector<uint8_t>(buffer.GetData(), buffer.GetData() + bytes);
}

EnvironmentalHitRequest SampleRequest()
{
    EnvironmentalHitRequest request;
    request.Target = GameId(0, 0x9B0E2);
    request.CellId = GameId(0, 0x371DE);
    request.AttackerId = 0x300046;
    request.Source = GameId(0, 0x13985);
    request.Projectile = GameId(0, 0x3BE11);
    request.Flags = 0x05;
    return request;
}
} // namespace

TEST_CASE("an intact destructible is the only legal replay target", "[environmental.hit]")
{
    CHECK(EnvironmentalHit::IsIntactStage(-1));
    CHECK_FALSE(EnvironmentalHit::IsIntactStage(0));
    CHECK_FALSE(EnvironmentalHit::IsIntactStage(1));
    CHECK_FALSE(EnvironmentalHit::IsIntactStage(2));
}

TEST_CASE("only the meaningful hit flags travel", "[environmental.hit]")
{
    CHECK(EnvironmentalHit::SanitizeFlags(0xF5) == 0x05);
    CHECK(EnvironmentalHit::SanitizeFlags(0x0F) == 0x0F);
    CHECK(EnvironmentalHit::SanitizeFlags(0xF0) == 0x00);
}

TEST_CASE("a target is a root once per cooldown", "[environmental.hit]")
{
    EnvironmentalHit::RootLimiter limiter;
    CHECK(limiter.TryAdmit(0x9B0E2, 1000));
    CHECK_FALSE(limiter.TryAdmit(0x9B0E2, 1001));
    CHECK_FALSE(limiter.TryAdmit(0x9B0E2, 1000 + EnvironmentalHit::kTargetCooldownMs - 1));
    CHECK(limiter.TryAdmit(0x9B0E0, 1002)); // another target is independent
    CHECK(limiter.TryAdmit(0x9B0E2, 1000 + EnvironmentalHit::kTargetCooldownMs));
}

TEST_CASE("the flood budget bounds roots per window and recovers", "[environmental.hit]")
{
    EnvironmentalHit::RootLimiter limiter(4);
    for (uint64_t i = 0; i < 4; ++i)
        CHECK(limiter.TryAdmit(100 + i, 5000 + i));
    CHECK_FALSE(limiter.TryAdmit(200, 5100)); // distinct target, but the window is exhausted
    CHECK_FALSE(limiter.TryAdmit(200, 5000 + EnvironmentalHit::kBudgetWindowMs - 1));
    CHECK(limiter.TryAdmit(200, 5000 + EnvironmentalHit::kBudgetWindowMs));
}

TEST_CASE("the limiter refuses instead of growing when every slot is held", "[environmental.hit]")
{
    EnvironmentalHit::RootLimiter limiter(EnvironmentalHit::kMaxBudget);
    // Two bursts of kMaxBudget one window apart hold every slot well inside the cooldown, so only the table is the limit.
    static_assert(2 * EnvironmentalHit::kMaxBudget == EnvironmentalHit::kMaxTrackedTargets);
    static_assert(2 * EnvironmentalHit::kBudgetWindowMs < EnvironmentalHit::kTargetCooldownMs);
    for (uint64_t i = 0; i < EnvironmentalHit::kMaxBudget; ++i)
        REQUIRE(limiter.TryAdmit(1000 + i, 10000 + i));
    for (uint64_t i = 0; i < EnvironmentalHit::kMaxBudget; ++i)
        REQUIRE(limiter.TryAdmit(2000 + i, 11000 + i));
    CHECK_FALSE(limiter.TryAdmit(3000, 12000)); // window recovered, but no free slot: fail closed
    // Once the first burst's cooldown elapsed those slots are reusable.
    CHECK(limiter.TryAdmit(3000, 10000 + EnvironmentalHit::kTargetCooldownMs + EnvironmentalHit::kMaxBudget));
    limiter.Reset();
    CHECK(limiter.TryAdmit(1000, 1));
}

TEST_CASE("the limiter tolerates a clock that moves backwards", "[environmental.hit]")
{
    EnvironmentalHit::RootLimiter limiter(2);
    CHECK(limiter.TryAdmit(1, 10000));
    CHECK(limiter.TryAdmit(2, 10001));
    CHECK_FALSE(limiter.TryAdmit(3, 9000)); // earlier than the oldest admission: fail closed
}

TEST_CASE("a native hit suppresses a replay of the same root for the window", "[environmental.hit]")
{
    EnvironmentalHit::RecentTargets recent;
    CHECK_FALSE(recent.WasRecent(0x9B0E2, 5000, EnvironmentalHit::kTargetCooldownMs));
    recent.Note(0x9B0E2, 5000);
    CHECK(recent.WasRecent(0x9B0E2, 5001, EnvironmentalHit::kTargetCooldownMs));
    CHECK(recent.WasRecent(0x9B0E2, 5000 + EnvironmentalHit::kTargetCooldownMs - 1, EnvironmentalHit::kTargetCooldownMs));
    CHECK_FALSE(recent.WasRecent(0x9B0E2, 5000 + EnvironmentalHit::kTargetCooldownMs, EnvironmentalHit::kTargetCooldownMs));
    CHECK_FALSE(recent.WasRecent(0x9B0E0, 5001, EnvironmentalHit::kTargetCooldownMs)); // other targets are unaffected
    CHECK(recent.WasRecent(0x9B0E2, 4000, EnvironmentalHit::kTargetCooldownMs));       // clock moved back: decline to replay
}

TEST_CASE("the recent-target table overwrites its oldest entry instead of growing", "[environmental.hit]")
{
    EnvironmentalHit::RecentTargets recent;
    for (uint64_t i = 0; i < EnvironmentalHit::kMaxTrackedTargets; ++i)
        recent.Note(100 + i, 1000 + i);
    recent.Note(999, 2000); // evicts key 100, the oldest
    CHECK_FALSE(recent.WasRecent(100, 2001, 5000));
    CHECK(recent.WasRecent(101, 2001, 5000));
    CHECK(recent.WasRecent(999, 2001, 5000));
    recent.Note(101, 3000); // refreshing an entry never evicts another one
    CHECK(recent.WasRecent(102, 3001, 5000));
}

static_assert(EnvironmentalHit::kNativeHitSettleMs < EnvironmentalHit::kStageConfirmationWindowMs);
static_assert(EnvironmentalHit::kStageConfirmationWindowMs < EnvironmentalHit::kTargetCooldownMs);

TEST_CASE("a native hit blocks a replay only while it settles", "[environmental.hit]")
{
    EnvironmentalHit::RecentTargets native;
    native.Note(0x9B0E2, 10000);
    CHECK(native.WasRecent(0x9B0E2, 10100, EnvironmentalHit::kNativeHitSettleMs));
    CHECK(native.WasRecent(0x9B0E2, 10000 + EnvironmentalHit::kNativeHitSettleMs - 1, EnvironmentalHit::kNativeHitSettleMs));
    CHECK_FALSE(native.WasRecent(0x9B0E2, 11000, EnvironmentalHit::kNativeHitSettleMs));
    native.Reset();
    CHECK_FALSE(native.WasRecent(0x9B0E2, 10100, EnvironmentalHit::kNativeHitSettleMs));
}

struct RootPayload
{
    uint32_t Attacker{};
};
using RootTable = EnvironmentalHit::PendingRootTable<RootPayload>;

TEST_CASE("a root is confirmed by the stage change that follows its hit", "[environmental.hit]")
{
    RootTable table;
    RootPayload out{};
    CHECK(table.Park(0x9B0E2, {7}, 1000, 1005, out) == RootTable::Outcome::Parked);
    CHECK(table.PendingCount() == 1);
    CHECK(table.OnStage(0x9B0E2, 1110, 1112, out));
    CHECK(out.Attacker == 7);
    CHECK(table.PendingCount() == 0);
    CHECK_FALSE(table.OnStage(0x9B0E2, 1500, 1501, out)); // confirmed once only
}

TEST_CASE("a stage change seen before the hit reaches the main thread still confirms it", "[environmental.hit]")
{
    RootTable table;
    RootPayload out{};
    CHECK_FALSE(table.OnStage(0x9B0E2, 1000, 1001, out));
    CHECK(table.Park(0x9B0E2, {9}, 1000 - 100, 1150, out) == RootTable::Outcome::Confirmed);
    CHECK(out.Attacker == 9);
    CHECK(table.PendingCount() == 0);
    CHECK(table.Park(0x9B0E2, {9}, 1000 - 100, 1160, out) == RootTable::Outcome::Parked); // the stage was consumed
}

TEST_CASE("a stage change that long predates the hit does not confirm it", "[environmental.hit]")
{
    RootTable table;
    RootPayload out{};
    CHECK_FALSE(table.OnStage(0x9B0E2, 1000, 1001, out));
    CHECK(table.Park(0x9B0E2, {1}, 1000 + EnvironmentalHit::kStageLeadMs + 1, 1300, out) == RootTable::Outcome::Parked);
    CHECK(table.PendingCount() == 1);
}

TEST_CASE("a stage change without a hit never reports and other targets are unaffected", "[environmental.hit]")
{
    RootTable table;
    RootPayload out{};
    CHECK_FALSE(table.OnStage(0x1111, 1000, 1001, out));
    CHECK(table.Park(0x2222, {5}, 1002, 1003, out) == RootTable::Outcome::Parked);
    CHECK_FALSE(table.OnStage(0x1111, 1100, 1101, out));
    CHECK(table.PendingCount() == 1);
}

TEST_CASE("an unconfirmed root expires exactly at the window", "[environmental.hit]")
{
    RootTable table;
    RootPayload out{};
    CHECK(table.Park(0x9B0E2, {3}, 1000, 1000, out) == RootTable::Outcome::Parked);
    CHECK(table.OnStage(0x9B0E2, 1000 + EnvironmentalHit::kStageConfirmationWindowMs - 1, 1000 + EnvironmentalHit::kStageConfirmationWindowMs - 1, out));

    CHECK(table.Park(0x9B0E2, {3}, 5000, 5000, out) == RootTable::Outcome::Parked);
    CHECK_FALSE(table.OnStage(0x9B0E2, 5000 + EnvironmentalHit::kStageConfirmationWindowMs, 5000 + EnvironmentalHit::kStageConfirmationWindowMs, out));
    CHECK(table.PendingCount() == 0);
}

TEST_CASE("parking the same target again refreshes it instead of using a slot", "[environmental.hit]")
{
    RootTable table;
    RootPayload out{};
    CHECK(table.Park(0x9B0E2, {1}, 1000, 1000, out) == RootTable::Outcome::Parked);
    CHECK(table.Park(0x9B0E2, {2}, 1200, 1200, out) == RootTable::Outcome::Parked);
    CHECK(table.PendingCount() == 1);
    CHECK(table.OnStage(0x9B0E2, 1300, 1300, out));
    CHECK(out.Attacker == 2);
}

TEST_CASE("a table full of live roots refuses another and recovers when they expire", "[environmental.hit]")
{
    RootTable table;
    RootPayload out{};
    for (uint64_t i = 0; i < EnvironmentalHit::kMaxPendingRoots; ++i)
        CHECK(table.Park(100 + i, {1}, 1000, 1000, out) == RootTable::Outcome::Parked);
    CHECK(table.Park(999, {1}, 1001, 1001, out) == RootTable::Outcome::Refused);
    CHECK(table.PendingCount() == EnvironmentalHit::kMaxPendingRoots);
    CHECK(table.Park(999, {1}, 3000, 3000, out) == RootTable::Outcome::Parked);
    CHECK(table.PendingCount() == 1);
}

TEST_CASE("a clock that moves backwards expires roots and never confirms", "[environmental.hit]")
{
    RootTable table;
    RootPayload out{};
    CHECK(table.Park(0x9B0E2, {1}, 5000, 5000, out) == RootTable::Outcome::Parked);
    CHECK_FALSE(table.OnStage(0x9B0E2, 4000, 4000, out));
    CHECK(table.PendingCount() == 0);
}

TEST_CASE("EnvironmentalHitRequest round-trips through the strict client factory", "[environmental.hit][wire.golden]")
{
    const EnvironmentalHitRequest request = SampleRequest();
    auto bytes = Encode(request);
    CHECK(bytes.front() == 0x39); // kEnvironmentalHitRequest, appended after kRequestInventoryTransferRecovery (0x38)
    CHECK(static_cast<uint8_t>(kEnvironmentalHitRequest) == 0x39);

    ViewBuffer view(bytes.data(), bytes.size());
    Buffer::Reader reader(&view);
    auto decoded = ClientMessageFactory{}.Extract(reader);
    REQUIRE(decoded);
    REQUIRE(decoded->GetOpcode() == kEnvironmentalHitRequest);
    CHECK(*static_cast<EnvironmentalHitRequest*>(decoded.get()) == request);
}

TEST_CASE("NotifyEnvironmentalHit round-trips through the strict server factory", "[environmental.hit][wire.golden]")
{
    NotifyEnvironmentalHit notify;
    notify.Target = GameId(0, 0x9B0E2);
    notify.AttackerId = 0x300046;
    notify.Source = GameId(0, 0x13985);
    notify.Projectile = GameId(0, 0x3BE11);
    notify.Flags = 0x0A;
    auto bytes = Encode(notify);
    CHECK(bytes.front() == 0x3C); // kNotifyEnvironmentalHit, appended after kNotifyInventoryTransferObservation (0x3B)
    CHECK(static_cast<uint8_t>(kNotifyEnvironmentalHit) == 0x3C);

    ViewBuffer view(bytes.data(), bytes.size());
    Buffer::Reader reader(&view);
    auto decoded = ServerMessageFactory{}.Extract(reader);
    REQUIRE(decoded);
    REQUIRE(decoded->GetOpcode() == kNotifyEnvironmentalHit);
    CHECK(*static_cast<NotifyEnvironmentalHit*>(decoded.get()) == notify);
}

TEST_CASE("every truncation of an environmental hit message is rejected", "[environmental.hit][protocol.strict]")
{
    const auto cRequest = Encode(SampleRequest());
    for (size_t cut = 0; cut < cRequest.size(); ++cut)
    {
        std::vector<uint8_t> prefix(cRequest.begin(), cRequest.begin() + cut);
        ViewBuffer view(prefix.data(), prefix.size());
        Buffer::Reader reader(&view);
        CHECK_FALSE(ClientMessageFactory{}.Extract(reader));
    }

    NotifyEnvironmentalHit notify;
    notify.Target = GameId(0, 0x9B0E2);
    notify.AttackerId = 0x300046;
    const auto cNotify = Encode(notify);
    for (size_t cut = 0; cut < cNotify.size(); ++cut)
    {
        std::vector<uint8_t> prefix(cNotify.begin(), cNotify.begin() + cut);
        ViewBuffer view(prefix.data(), prefix.size());
        Buffer::Reader reader(&view);
        CHECK_FALSE(ServerMessageFactory{}.Extract(reader));
    }
}

TEST_CASE("the environmental hit capability is advertised and negotiated independently", "[environmental.hit][protocol]")
{
    CHECK((kProtocolCapabilities & kCapEnvironmentalHit) != 0);
    CHECK((Protocol::NegotiateCapabilities(kProtocolCapabilities, kProtocolCapabilities) & kCapEnvironmentalHit) != 0);
    // A peer built before this capability keeps every other feature and simply never sees the messages.
    const uint64_t cLegacy = kProtocolCapabilities & ~kCapEnvironmentalHit;
    const uint64_t cNegotiated = Protocol::NegotiateCapabilities(cLegacy, kProtocolCapabilities);
    CHECK((cNegotiated & kCapEnvironmentalHit) == 0);
    CHECK((cNegotiated & kCapInventoryTransfer) != 0);
}
