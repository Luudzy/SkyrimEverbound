#include <console/ConsoleRegistry.h>
#include <mimalloc.h>

#include <chrono>

namespace
{
struct HeapSample
{
    size_t Areas{};
    size_t UsedBlocks{};
    size_t UsedBlockBytes{};
    size_t CommittedBytes{};
    size_t ReservedBytes{};
};

bool VisitArea(const mi_heap_t*, const mi_heap_area_t* apArea, void*, size_t, void* apContext) noexcept
{
    auto& sample = *static_cast<HeapSample*>(apContext);
    ++sample.Areas;
    sample.UsedBlocks += apArea->used;
    sample.UsedBlockBytes += apArea->used * apArea->full_block_size;
    sample.CommittedBytes += apArea->committed;
    sample.ReservedBytes += apArea->reserved;
    return true;
}

Console::Command<int64_t> s_allocatorStats(
    "allocatorstats", "Show the server update thread's default mimalloc heap areas for a numeric sample ID",
    [](Console::ArgStack& aStack)
    {
        const int64_t cSample = aStack.Pop<int64_t>();
        using Clock = std::chrono::steady_clock;
        const auto cStart = Clock::now();
        HeapSample sample{};
        // Sample area metadata on the owner thread. Visiting individual blocks would
        // collect delayed frees and change the allocator state being measured.
        const bool cVisited = mi_heap_visit_blocks(mi_heap_get_default(), false, VisitArea, &sample);
        const auto cElapsedUs = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - cStart).count();

        spdlog::info(
            "[AllocatorStats] sample={} visited={} areas={} used_blocks={} used_block_bytes={} committed_bytes={} reserved_bytes={} elapsed_us={}",
            cSample, cVisited ? 1 : 0, sample.Areas, sample.UsedBlocks, sample.UsedBlockBytes, sample.CommittedBytes,
            sample.ReservedBytes, cElapsedUs);
        spdlog::default_logger()->flush();
    });
}
