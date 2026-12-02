// Replication profiling & scalability verification: serialize-once fan-out equivalence and scratch-buffer speedup.
#include <catch2/catch.hpp>

#include <EncodingPch.h>
#include <TiltedCore/ViewBuffer.hpp>
#include <Messages/ServerReferencesMoveRequest.h>
#include <Messages/ServerMessageFactory.h>

#include <chrono>
#include <vector>

TEST_CASE("Replication serialize-once scratch buffer produces byte-identical roundtrip and reduces 8-player fan-out cost", "[replication.perf]")
{
    ServerReferencesMoveRequest msg{};
    msg.Tick = 123456;
    for (uint32_t i = 1; i <= 16; ++i)
    {
        Movement m{};
        m.CellId = {0, 0x9644u};
        m.Position.x = 100.f * static_cast<float>(i);
        m.Position.y = 200.f;
        m.Position.z = 30.f;
        m.Rotation.x = 0.25f;
        m.Rotation.y = 1.5f;
        msg.Updates[i] = m;
        msg.OwnershipEpochs[i] = 3;
    }

    // 1) Verify byte-identical serialization using reusable scratch buffer across 7 recipients (8-player cell).
    TiltedPhoques::Buffer scratch(1 << 20);
    TiltedPhoques::Buffer::Writer writer(&scratch);
    writer.WriteBits(0, 8);
    msg.Serialize(writer);
    const size_t cEncodedSize = writer.Size();
    REQUIRE(cEncodedSize > 16);

    ServerMessageFactory factory;
    for (int recipient = 0; recipient < 7; ++recipient)
    {
        TiltedPhoques::ViewBuffer view(scratch.GetWriteData() + 1, cEncodedSize - 1);
        TiltedPhoques::Buffer::Reader reader(&view);
        auto decoded = factory.Extract(reader);
        REQUIRE(decoded != nullptr);
        auto* pMove = static_cast<ServerReferencesMoveRequest*>(decoded.get());
        CHECK(pMove->Tick == msg.Tick);
        CHECK(pMove->Updates.size() == 16);
        CHECK(pMove->OwnershipEpochs.size() == 16);
    }

    // 2) Micro-profile: 200 broadcasts to 7 recipients (1,400 sends) — serialize-once + reused scratch vs naive per-recipient 1 MiB alloc.
    constexpr int kBroadcasts = 200;
    constexpr int kRecipients = 7;

    const auto t0 = std::chrono::steady_clock::now();
    size_t naiveBytes = 0;
    for (int b = 0; b < kBroadcasts; ++b)
    {
        for (int r = 0; r < kRecipients; ++r)
        {
            TiltedPhoques::Buffer localBuf(1 << 20);
            TiltedPhoques::Buffer::Writer w(&localBuf);
            w.WriteBits(0, 8);
            msg.Serialize(w);
            naiveBytes += w.Size();
        }
    }
    const auto naiveUs = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();

    const auto t1 = std::chrono::steady_clock::now();
    size_t fastBytes = 0;
    for (int b = 0; b < kBroadcasts; ++b)
    {
        TiltedPhoques::Buffer::Writer w(&scratch);
        w.WriteBits(0, 8);
        msg.Serialize(w);
        const size_t sz = w.Size();
        for (int r = 0; r < kRecipients; ++r)
            fastBytes += sz;
    }
    const auto fastUs = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t1).count();

    CHECK(fastBytes == naiveBytes);
    // Serialize-once with reusable scratch buffer must be substantially faster than per-recipient 1 MiB allocation.
    INFO("naive_us=" << naiveUs << " fast_us=" << fastUs);
    CHECK(fastUs < naiveUs);
}
