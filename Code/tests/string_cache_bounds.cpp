#include <TiltedCore/Stl.hpp>
#include <TiltedCore/Allocator.hpp>
#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/Serialization.hpp>

#include <optional>
#include <random>
#include <string>

#include "StringCache.h"
#include "Messages/StringCacheUpdate.h"
#include <Structs/CachedString.h>

#include <catch2/catch.hpp>

// AUD-MEM-02: the authoritative string cache interns strings received from untrusted clients. It must stay bounded,
// serialize in transport-safe contiguous chunks, and a receiver must never append an update at the wrong offset.

using namespace TiltedPhoques;

namespace
{
String MakeName(size_t aIndex, size_t aLength)
{
    std::string value = "evb_" + std::to_string(aIndex) + "_";
    value.resize(aLength, 'x');
    return String(value.c_str(), value.size());
}

struct ScopedCacheReset
{
    ScopedCacheReset() { StringCache::Get().Clear(); }
    ~ScopedCacheReset() { StringCache::Get().Clear(); }
};
} // namespace

TEST_CASE("String cache admission is bounded", "[encoding.string_cache]")
{
    ScopedCacheReset reset;
    auto& cache = StringCache::Get();

    SECTION("Empty and oversized strings are never queued")
    {
        REQUIRE_FALSE(cache.AddWanted(String{}));
        REQUIRE_FALSE(cache.AddWanted(MakeName(0, StringCache::kMaxStringLength + 1)));
        REQUIRE(cache.AddWanted(MakeName(1, StringCache::kMaxStringLength)));
        REQUIRE(cache.ProcessDirty());
        REQUIRE(cache.Size() == 1);
        REQUIRE_FALSE(cache[MakeName(0, StringCache::kMaxStringLength + 1)].has_value());
    }

    SECTION("ProcessDirty reports only real additions")
    {
        REQUIRE_FALSE(cache.ProcessDirty());
        REQUIRE(cache.AddWanted("Hello"));
        REQUIRE(cache.ProcessDirty());
        REQUIRE(cache.AddWanted("Hello"));
        REQUIRE_FALSE(cache.ProcessDirty());
        REQUIRE(cache.Size() == 1);
    }

    SECTION("Entry count is capped")
    {
        for (size_t i = 0; i < StringCache::kMaxEntries + 512; ++i)
        {
            cache.AddWanted(MakeName(i, 16));
            if (i % 1000 == 999)
                cache.ProcessDirty();
        }
        cache.ProcessDirty();

        REQUIRE(cache.Size() == StringCache::kMaxEntries);
        REQUIRE_FALSE(cache.AddWanted(MakeName(StringCache::kMaxEntries + 1000, 16)));
        // Already interned strings remain usable after the cap is reached.
        REQUIRE(cache.AddWanted(MakeName(0, 16)));
    }

    SECTION("Total payload bytes are capped")
    {
        for (size_t i = 0; i < 6000; ++i)
        {
            cache.AddWanted(MakeName(i, StringCache::kMaxStringLength));
            if (i % 500 == 499)
                cache.ProcessDirty();
        }
        cache.ProcessDirty();

        REQUIRE(cache.TotalBytes() <= StringCache::kMaxTotalBytes);
        REQUIRE(cache.Size() == StringCache::kMaxTotalBytes / StringCache::kMaxStringLength);
    }
}

TEST_CASE("String cache serializes contiguous bounded chunks", "[encoding.string_cache]")
{
    ScopedCacheReset reset;
    auto& cache = StringCache::Get();

    for (size_t i = 0; i < 6000; ++i)
        cache.AddWanted(MakeName(i, 200));
    cache.ProcessDirty();
    const auto cTotal = cache.Size();
    REQUIRE(cTotal > 400);

    Vector<StringCacheUpdate> chunks;
    uint32_t cursor = 0;
    // A small chunk size exercises multi-chunk ordering while the cache stays within its byte cap.
    constexpr size_t cChunkBytes = 16 * 1024;
    while (cursor < cache.Size())
    {
        uint32_t next = cursor;
        auto chunk = cache.Serialize(next, cChunkBytes);
        REQUIRE(chunk.StartId == cursor);
        REQUIRE(next > cursor);
        REQUIRE(next - cursor == chunk.Values.size());

        size_t payload = 0;
        for (const auto& value : chunk.Values)
            payload += value.size();
        REQUIRE(payload <= cChunkBytes);

        // Each chunk round-trips through the wire codec well below the 1 MiB server send limit.
        Buffer buffer(2 * 1024 * 1024);
        Buffer::Writer writer(&buffer);
        chunk.Serialize(writer);
        REQUIRE(writer.Size() < 1024 * 1024);
        Buffer::Reader reader(&buffer);
        uint64_t opcode = 0;
        reader.ReadBits(opcode, 8);
        StringCacheUpdate decoded;
        decoded.DeserializeRaw(reader);
        REQUIRE(decoded == chunk);

        chunks.push_back(std::move(chunk));
        cursor = next;
    }
    REQUIRE(chunks.size() >= 3);

    Vector<String> expected;
    for (uint32_t id = 0; id < cTotal; ++id)
        expected.push_back(*cache[id]);

    SECTION("A receiver applying chunks in order rebuilds identical ids")
    {
        cache.Clear();
        for (const auto& chunk : chunks)
            REQUIRE(cache.Deserialize(chunk));
        REQUIRE(cache.Size() == cTotal);
        for (uint32_t id = 0; id < cTotal; ++id)
            REQUIRE(*cache[id] == expected[id]);
    }

    SECTION("A gap is rejected without mutating the cache")
    {
        cache.Clear();
        REQUIRE(cache.Deserialize(chunks[0]));
        const auto cBefore = cache.Size();
        REQUIRE_FALSE(cache.Deserialize(chunks[2]));
        REQUIRE(cache.Size() == cBefore);
        // The old behaviour appended a skipped chunk at the wrong offset; a replayed chunk is also an overlap.
        REQUIRE_FALSE(cache.Deserialize(chunks[0]));
        REQUIRE(cache.Size() == cBefore);
    }

    SECTION("Duplicate values in an update are rejected atomically")
    {
        cache.Clear();
        StringCacheUpdate bad;
        bad.StartId = 0;
        bad.Values.push_back("A");
        bad.Values.push_back("B");
        bad.Values.push_back("A");
        REQUIRE_FALSE(cache.Deserialize(bad));
        REQUIRE(cache.Size() == 0);
    }
}

TEST_CASE("Strings that are not admitted still travel inline", "[encoding.string_cache]")
{
    ScopedCacheReset reset;

    CachedString sent;
    sent = MakeName(42, StringCache::kMaxStringLength + 64);

    Buffer buffer(4096);
    Buffer::Writer writer(&buffer);
    sent.Serialize(writer);
    REQUIRE(StringCache::Get().ProcessDirty() == false);

    Buffer::Reader reader(&buffer);
    CachedString received;
    received.Deserialize(reader);
    REQUIRE(static_cast<const String&>(received) == static_cast<const String&>(sent));
    REQUIRE(StringCache::Get().Size() == 0);
}

namespace
{
// Random bytes do not compress, which is the worst case for the transport (Snappy is skipped when it does not help).
String MakeIncompressible(std::mt19937& aRng, size_t aLength)
{
    std::string value(aLength, '\0');
    std::uniform_int_distribution<int> byte(1, 255);
    for (auto& c : value)
        c = static_cast<char>(byte(aRng));
    return String(value.c_str(), value.size());
}

size_t EncodedSize(const StringCacheUpdate& acChunk)
{
    Buffer buffer(2 * 1024 * 1024);
    Buffer::Writer writer(&buffer);
    acChunk.Serialize(writer);
    return writer.Size();
}

size_t FillAndMeasureBurst(size_t aLength, size_t aCount)
{
    auto& cache = StringCache::Get();
    std::mt19937 rng(static_cast<uint32_t>(aLength * 7919u + aCount));
    for (size_t i = 0; i < aCount; ++i)
    {
        cache.AddWanted(MakeIncompressible(rng, aLength));
        if (i % 256 == 255)
            cache.ProcessDirty();
    }
    cache.ProcessDirty();

    size_t total = 0;
    const auto cCursor = cache.SendFrom(0, [&total](const StringCacheUpdate& acChunk) {
        total += EncodedSize(acChunk);
        return true;
    });
    REQUIRE(cCursor == cache.Size());
    return total;
}
} // namespace

TEST_CASE("A full string cache fits the join burst budget", "[encoding.string_cache]")
{
    // AUD-MEM-02 / EVB-REV-MEMO2-01-F1: the whole cache is sent to a joining player at once, so its worst-case
    // encoded size must stay far below the transport send buffer.
    ScopedCacheReset reset;

    SECTION("Byte cap reached with maximum-length incompressible strings")
    {
        const auto cTotal = FillAndMeasureBurst(StringCache::kMaxStringLength, 4 * StringCache::kMaxEntries);
        REQUIRE(StringCache::Get().TotalBytes() <= StringCache::kMaxTotalBytes);
        REQUIRE(StringCache::Get().TotalBytes() + StringCache::kMaxStringLength > StringCache::kMaxTotalBytes);
        REQUIRE(cTotal <= StringCache::kMaxBurstBytes);
    }

    SECTION("Entry cap reached with short incompressible strings")
    {
        const auto cTotal = FillAndMeasureBurst(8, 2 * StringCache::kMaxEntries);
        REQUIRE(StringCache::Get().Size() == StringCache::kMaxEntries);
        REQUIRE(cTotal <= StringCache::kMaxBurstBytes);
    }

    REQUIRE(StringCache::kMaxBurstBytes * 4 <= StringCache::kTransportSendBufferBytes);
}

TEST_CASE("SendFrom only advances past accepted chunks", "[encoding.string_cache]")
{
    // EVB-REV-MEMO2-01-F2/F4: the cursor rule used by the server join and broadcast paths.
    ScopedCacheReset reset;
    auto& cache = StringCache::Get();
    for (size_t i = 0; i < 400; ++i)
        cache.AddWanted(MakeName(i, 64));
    cache.ProcessDirty();
    REQUIRE(cache.Size() == 400);

    constexpr size_t cChunkBytes = 4 * 1024; // 64 values of 64 bytes per chunk
    Vector<uint32_t> chunkStarts;
    REQUIRE(cache.SendFrom(0, [&chunkStarts](const StringCacheUpdate& acChunk) {
        chunkStarts.push_back(acChunk.StartId);
        return true;
    }, cChunkBytes) == 400);
    REQUIRE(chunkStarts.size() >= 3);

    for (size_t failAt = 0; failAt < chunkStarts.size(); ++failAt)
    {
        size_t calls = 0;
        const auto cCursor = cache.SendFrom(0, [&calls, failAt](const StringCacheUpdate&) { return calls++ != failAt; }, cChunkBytes);
        INFO("refused chunk " << failAt);
        REQUIRE(cCursor == chunkStarts[failAt]);
        REQUIRE(calls == failAt + 1);
    }

    // Resuming from a cursor sends exactly the remaining contiguous values.
    uint32_t expectedStart = chunkStarts[1];
    const auto cResumed = cache.SendFrom(chunkStarts[1], [&expectedStart](const StringCacheUpdate& acChunk) {
        REQUIRE(acChunk.StartId == expectedStart);
        expectedStart += static_cast<uint32_t>(acChunk.Values.size());
        return true;
    }, cChunkBytes);
    REQUIRE(cResumed == 400);
    REQUIRE(expectedStart == 400);

    // Nothing to send when the receiver is up to date.
    REQUIRE(cache.SendFrom(400, [](const StringCacheUpdate&) { return false; }) == 400);
}
