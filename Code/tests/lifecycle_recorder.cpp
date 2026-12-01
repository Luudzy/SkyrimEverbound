// Actor Lifecycle Flight Recorder: bounded ring, torn-record safety, crash-style dump and overhead.
#include <catch2/catch.hpp>

#include <LifecycleRecorder.h>

#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

using namespace Lifecycle;

namespace
{
std::vector<Payload> Snap(const size_t aMax = 100000)
{
    std::vector<Payload> out(aMax);
    out.resize(Recorder::Get().Snapshot(out.data(), out.size()));
    return out;
}
} // namespace

TEST_CASE("flight recorder: disabled recorder records nothing", "[lifecycle.recorder]")
{
    Recorder::Get().Configure(true, 64);
    Recorder::Get().Record(Event::ActorRemoved, Phase::Point, 1, 2, 3, 4);
    REQUIRE(Snap().size() == 1);

    Recorder::Get().Configure(false);
    CHECK_FALSE(Recorder::Get().Enabled());
    Recorder::Get().Record(Event::ActorRemoved, Phase::Point, 1, 2, 3, 4);
    CHECK(Snap().empty());
}

TEST_CASE("flight recorder: records keep their identity fields in order", "[lifecycle.recorder]")
{
    Recorder::Get().Configure(true, 64);
    const uint32_t session = Recorder::Get().BeginSession();
    Recorder::Get().Record(Event::OwnershipGained, Phase::Point, 0x200028, 0x5A6CA, 2, 7, 9, 5);
    Recorder::Get().Record(Event::DeathState, Phase::Point, 0x200028, 0x5A6CA, 2, 1, 33);

    const auto records = Snap();
    REQUIRE(records.size() == 3); // session start + the two above
    CHECK(records[0].Type == static_cast<uint16_t>(Event::SessionStart));
    CHECK(records[1].ServerId == 0x200028);
    CHECK(records[1].FormId == 0x5A6CA);
    CHECK(records[1].OwnershipEpoch == 2);
    CHECK(records[1].BindingGeneration == 5);
    CHECK(records[1].SessionId == session);
    CHECK(records[2].Arg0 == 1);
    CHECK(records[2].Arg1 == 33);
    CHECK(records[2].Ticks >= records[1].Ticks);
    CHECK(records[1].ThreadId == CurrentThreadId());
}

TEST_CASE("flight recorder: the ring is bounded and keeps the newest records", "[lifecycle.recorder]")
{
    Recorder::Get().Configure(true, 64);
    for (uint32_t i = 0; i < 1000; ++i)
        Recorder::Get().Record(Event::ActorRemoved, Phase::Point, i, i, 0, i);

    CHECK(Recorder::Get().Capacity() == 64);
    CHECK(Recorder::Get().Written() == 1000);
    const auto records = Snap();
    REQUIRE(records.size() == 64);
    CHECK(records.front().Arg0 == 1000 - 64);
    CHECK(records.back().Arg0 == 999);
}

TEST_CASE("flight recorder: capacity is rounded up to a power of two and capped", "[lifecycle.recorder]")
{
    Recorder::Get().Configure(true, 100);
    CHECK(Recorder::Get().Capacity() == 128);
    Recorder::Get().Configure(true, 1);
    CHECK(Recorder::Get().Capacity() == 64);
}

TEST_CASE("flight recorder: native scopes pair enter and exit", "[lifecycle.recorder]")
{
    Recorder::Get().Configure(true, 64);
    {
        NativeScope scope(Operation::MoveActor, 7, 0x5A6CA, 3);
        Recorder::Get().Record(Event::PendingCancelled, Phase::Point, 7, 0x5A6CA, 3, 0);
    }
    const auto records = Snap();
    REQUIRE(records.size() == 3);
    CHECK(records[0].Phase == static_cast<uint16_t>(Phase::Enter));
    CHECK(records[1].Type == static_cast<uint16_t>(Event::PendingCancelled));
    CHECK(records[2].Phase == static_cast<uint16_t>(Phase::Exit));
    CHECK(records[0].Arg0 == records[2].Arg0);
}

TEST_CASE("flight recorder: concurrent writers never yield a torn record", "[lifecycle.recorder]")
{
    Recorder::Get().Configure(true, 64);
    constexpr uint32_t kThreads = 4;
    constexpr uint32_t kPerThread = 20000;

    std::vector<std::jthread> threads;
    for (uint32_t t = 0; t < kThreads; ++t)
    {
        threads.emplace_back(
            [t]
            {
                for (uint32_t i = 0; i < kPerThread; ++i)
                {
                    // Every identity field encodes the same value, so any mixture of two writers is detectable.
                    const uint32_t id = t * kPerThread + i;
                    Recorder::Get().Record(Event::ActorRemoved, Phase::Point, id, id, id, id, id, id);
                }
            });
    }

    // Wait for writers to begin so 200 snapshots do not finish before thread startup on Windows.
    while (Recorder::Get().Written() == 0)
        std::this_thread::yield();

    // Read while the writers are running.
    size_t reads = 0;
    for (int round = 0; round < 200; ++round)
    {
        for (const auto& record : Snap(2048))
        {
            REQUIRE(record.ServerId == record.FormId);
            REQUIRE(record.ServerId == record.OwnershipEpoch);
            REQUIRE(record.ServerId == record.BindingGeneration);
            REQUIRE(record.ServerId == record.Arg0);
            REQUIRE(record.ServerId == record.Arg1);
            ++reads;
        }
    }
    for (auto& thread : threads)
        thread.join();

    // Ensure at least one final consistent snapshot is verified even if all writers contended every slot mid-run.
    for (const auto& record : Snap(2048))
    {
        REQUIRE(record.ServerId == record.FormId);
        REQUIRE(record.ServerId == record.OwnershipEpoch);
        REQUIRE(record.ServerId == record.BindingGeneration);
        REQUIRE(record.ServerId == record.Arg0);
        REQUIRE(record.ServerId == record.Arg1);
        ++reads;
    }

    CHECK(Recorder::Get().Written() == kThreads * kPerThread);
    CHECK(reads > 0);
}

#if defined(_WIN32)
TEST_CASE("flight recorder: the crash dump file is readable and complete", "[lifecycle.recorder]")
{
    Recorder::Get().Configure(true, 64);
    for (uint32_t i = 0; i < 100; ++i)
        Recorder::Get().Record(Event::CellAttached, Phase::Point, i, i + 1, 0, i);

    const auto path = std::filesystem::temp_directory_path() / "evb_lifecycle_test.evb";
    REQUIRE(Recorder::Get().DumpToFile(path.c_str()));

    std::ifstream in(path, std::ios::binary);
    FileHeader header{};
    in.read(reinterpret_cast<char*>(&header), sizeof(header));
    REQUIRE(in.good());
    CHECK(std::memcmp(header.Magic, "EVBLIFE1", 8) == 0);
    CHECK(header.RecordSize == sizeof(Payload));
    CHECK(header.Capacity == 64);
    CHECK(header.NextIndex == 100);
    CHECK(header.Count == 64);

    std::vector<Payload> records(header.Count);
    in.read(reinterpret_cast<char*>(records.data()), static_cast<std::streamsize>(records.size() * sizeof(Payload)));
    CHECK(in.gcount() == static_cast<std::streamsize>(records.size() * sizeof(Payload)));
    CHECK(records.front().Arg0 == 36);
    CHECK(records.back().Arg0 == 99);
    in.close();
    // The offline decoder test (testlab/tests/test_flight_recorder_decoder.py) asks for a copy to prove both layouts agree.
    if (const char* keep = std::getenv("EVB_LIFECYCLE_TEST_DUMP"))
        std::filesystem::copy_file(path, keep, std::filesystem::copy_options::overwrite_existing);
    std::filesystem::remove(path);
}
#endif

TEST_CASE("flight recorder: NativeScope carries ownership epoch and binding generation on Enter and Exit", "[lifecycle.recorder]")
{
    Recorder::Get().Configure(true, 64);
    {
        NativeScope scope(Operation::Kill, 0x200028, 0x5A6CA, 3, 7);
    }

    Payload out[4]{};
    const size_t n = Recorder::Get().Snapshot(out, 4);
    REQUIRE(n == 2);
    CHECK(out[0].Type == static_cast<uint16_t>(Event::NativeOperation));
    CHECK(out[0].Phase == static_cast<uint16_t>(Phase::Enter));
    CHECK(out[0].OwnershipEpoch == 3);
    CHECK(out[0].BindingGeneration == 7);
    CHECK(out[1].Phase == static_cast<uint16_t>(Phase::Exit));
    CHECK(out[1].OwnershipEpoch == 3);
    CHECK(out[1].BindingGeneration == 7);
}

TEST_CASE("flight recorder: overhead is small enough to leave enabled", "[lifecycle.recorder][.overhead]")
{
    constexpr uint32_t kIterations = 2000000;

    const auto measure = [](const bool aEnabled)
    {
        Recorder::Get().Configure(aEnabled, 8192);
        const auto start = std::chrono::steady_clock::now();
        for (uint32_t i = 0; i < kIterations; ++i)
            Recorder::Get().Record(Event::ActorRemoved, Phase::Point, i, i, 1, i);
        const auto elapsed = std::chrono::steady_clock::now() - start;
        return static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count()) / kIterations;
    };

    const double enabledNs = measure(true);
    const double disabledNs = measure(false);
    std::printf("[lifecycle.recorder] overhead: enabled %.1f ns/record, disabled %.1f ns/record (%u iterations, single thread)\n", enabledNs, disabledNs, kIterations);
    CHECK(enabledNs < 2000.0);
    CHECK(disabledNs < enabledNs);
}
