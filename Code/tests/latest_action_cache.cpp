// Deterministic tests for ActorRuntime::LatestActionCache: bounded LRU eviction, erase/clear, concurrency.
#include <catch2/catch.hpp>

#include <LatestActionCache.h>

#include <atomic>
#include <cstdlib>
#include <thread>
#include <vector>

namespace
{
class CountingActionAllocator final : public TiltedPhoques::Allocator
{
public:
    void* Allocate(size_t aSize) noexcept override
    {
        auto* pHeader = static_cast<Allocation*>(std::malloc(sizeof(Allocation) + aSize));
        if (!pHeader)
            return nullptr;
        pHeader->Size = aSize;
        LiveBytes += aSize;
        return pHeader + 1;
    }

    void Free(void* apData) noexcept override
    {
        if (!apData)
            return;
        auto* pHeader = static_cast<Allocation*>(apData) - 1;
        LiveBytes -= pHeader->Size;
        std::free(pHeader);
    }

    size_t Size(void* apData) noexcept override
    {
        return (static_cast<Allocation*>(apData) - 1)->Size;
    }

    size_t LiveBytes{};

private:
    struct alignas(std::max_align_t) Allocation
    {
        size_t Size;
    };
};

ActionEvent MakeAction(const uint32_t aActorId, const uint32_t aActionId, const uint64_t aTick, const char* apEventName)
{
    ActionEvent ev{};
    ev.ActorId = aActorId;
    ev.ActionId = aActionId;
    ev.Tick = aTick;
    ev.EventName = apEventName;
    return ev;
}
} // namespace

TEST_CASE("LatestActionCache stores, updates, erases, clears, and enforces bounded LRU capacity", "[actor.extension]")
{
    ActorRuntime::LatestActionCache cache(3);
    CHECK(cache.Capacity() == 3);
    CHECK(cache.Size() == 0);

    // Zero form id is ignored.
    cache.Store(0, MakeAction(0, 1, 10, "Ignored"));
    CHECK(cache.Size() == 0);

    cache.Store(0x101, MakeAction(0x101, 1, 10, "Act1"));
    cache.Store(0x102, MakeAction(0x102, 2, 20, "Act2"));
    cache.Store(0x103, MakeAction(0x103, 3, 30, "Act3"));
    CHECK(cache.Size() == 3);

    // Refreshing 0x101 promotes it to most-recently-used so 0x102 becomes the oldest.
    cache.Store(0x101, MakeAction(0x101, 11, 40, "Act1Updated"));
    cache.Store(0x104, MakeAction(0x104, 4, 50, "Act4"));
    CHECK(cache.Size() == 3);

    ActionEvent out{};
    CHECK_FALSE(cache.TryGet(0x102, out)); // evicted LRU
    REQUIRE(cache.TryGet(0x101, out));
    CHECK(out.ActionId == 11);
    CHECK(out.EventName == "Act1Updated");
    REQUIRE(cache.TryGet(0x104, out));
    CHECK(out.ActionId == 4);

    // Explicit erase removes actor entry on removal.
    cache.Erase(0x101);
    CHECK_FALSE(cache.TryGet(0x101, out));
    CHECK(cache.Size() == 2);

    // Clear removes all entries on disconnect.
    cache.Clear();
    CHECK(cache.Size() == 0);
}

TEST_CASE("LatestActionCache stays bounded and race-free under concurrent churn from multiple threads", "[actor.extension]")
{
    ActorRuntime::LatestActionCache cache(32);
    std::atomic<bool> stop{false};

    std::vector<std::thread> writers;
    for (int t = 0; t < 4; ++t)
    {
        writers.emplace_back([&, t]() {
            for (uint32_t i = 1; i <= 500; ++i)
            {
                const uint32_t formId = static_cast<uint32_t>(t * 1000) + i;
                cache.Store(formId, MakeAction(formId, i, i, "Swing"));
                if ((i % 7) == 0)
                    cache.Erase(formId - 1);
            }
        });
    }

    std::thread reader([&]() {
        ActionEvent out{};
        while (!stop.load(std::memory_order_acquire))
        {
            (void)cache.TryGet(1005, out);
            (void)cache.TryGet(2010, out);
        }
    });

    for (auto& w : writers)
        w.join();
    stop.store(true, std::memory_order_release);
    reader.join();

    CHECK(cache.Size() <= cache.Capacity());
}


TEST_CASE("LatestActionCache frees oversized buffers when the latest action is smaller", "[actor.extension]")
{
    CountingActionAllocator allocator;
    CountingActionAllocator inputAllocator;
    const TiltedPhoques::ScopedAllocator scopedAllocator(allocator);
    ActorRuntime::LatestActionCache cache(2);
    {
        ActionEvent large = MakeAction(0x101, 1, 10, "Large");
        large.Variables.Booleans.resize(8192, true);
        large.Variables.Integers.resize(4096, 1);
        large.Variables.Floats.resize(2048, 2.f);
        large.EventName.assign(1000, 'a');
        large.TargetEventName.assign(1000, 'b');
        cache.Store(0x101, large);
    }

    const size_t cLargeBytes = allocator.LiveBytes;
    CAPTURE(cLargeBytes);
    REQUIRE(cLargeBytes >= 24 * 1024);
    cache.Store(0x102, MakeAction(0x102, 3, 15, "Older"));

    {
        const TiltedPhoques::ScopedAllocator scopedInput(inputAllocator);
        ActionEvent small = MakeAction(0x101, 2, 20, "Small");
        small.Variables.Integers.assign(3, 7);
        cache.Store(0x101, small);
    }

    CHECK(inputAllocator.LiveBytes == 0);
    CHECK(allocator.LiveBytes >= 3 * sizeof(uint32_t));
    CHECK(allocator.LiveBytes < 128);
    cache.Store(0x103, MakeAction(0x103, 4, 30, "Newer"));
    {
        ActionEvent out{};
        REQUIRE(cache.TryGet(0x101, out));
        CHECK(out.ActionId == 2);
        CHECK(out.EventName == "Small");
        CHECK(out.Variables.Integers == TiltedPhoques::Vector<uint32_t>{7, 7, 7});
        CHECK(out.Variables.Booleans.empty());
        CHECK(out.Variables.Floats.empty());
        CHECK(out.TargetEventName.empty());
        CHECK_FALSE(cache.TryGet(0x102, out));
        CHECK(cache.TryGet(0x103, out));
    }

    cache.Clear();
    CHECK(allocator.LiveBytes == 0);
}
