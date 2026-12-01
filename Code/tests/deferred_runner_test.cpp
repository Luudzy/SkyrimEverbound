// Priority 4: DeferredTaskQueue invariants (reentrancy without deadlock, mid-drain session cancellation,
// shutdown semantics, and concurrent producer/consumer safety).
#include <catch2/catch.hpp>

#include <DeferredTaskQueue.h>

#include <atomic>
#include <thread>
#include <vector>

TEST_CASE("DeferredTaskQueue allows reentrant enqueue during Drain without deadlocking", "[runner.queue]")
{
    DeferredTaskQueue queue;
    int firstCount = 0;
    int secondCount = 0;

    REQUIRE(queue.Enqueue([&]() {
        ++firstCount;
        // Reentrant enqueue on the same thread: TiltedCore v0.2.9 TaskQueue::Drain deadlocks here.
        REQUIRE(queue.Enqueue([&]() { ++secondCount; }));
    }));

    // First drain runs only the snapshot taken before execution; reentrant task is deferred to the next drain.
    const auto firstDrain = queue.Drain();
    CHECK(firstDrain.Executed == 1);
    CHECK(firstDrain.Cancelled == 0);
    CHECK(firstCount == 1);
    CHECK(secondCount == 0);

    const auto secondDrain = queue.Drain();
    CHECK(secondDrain.Executed == 1);
    CHECK(secondCount == 1);
}

TEST_CASE("DeferredTaskQueue CancelSession drops pending and mid-batch session tasks while preserving unscoped tasks", "[runner.queue]")
{
    DeferredTaskQueue queue;
    int ranSessionBefore = 0;
    int ranSessionAfter = 0;
    int ranUnscoped = 0;

    REQUIRE(queue.Enqueue([&]() {
        ++ranSessionBefore;
        queue.CancelSession();
    }, true));
    REQUIRE(queue.Enqueue([&]() { ++ranSessionAfter; }, true));
    REQUIRE(queue.Enqueue([&]() { ++ranUnscoped; }, false));

    const auto res = queue.Drain();
    CHECK(ranSessionBefore == 1);
    CHECK(ranSessionAfter == 0);
    CHECK(ranUnscoped == 1);
    CHECK(res.Executed == 2);
    CHECK(res.Cancelled == 1);
    CHECK(queue.GetSessionGeneration() == 2);
}

TEST_CASE("DeferredTaskQueue Shutdown stops mid-batch execution and rejects subsequent enqueues", "[runner.queue]")
{
    DeferredTaskQueue queue;
    int first = 0;
    int second = 0;
    bool lateAccepted = true;

    REQUIRE(queue.Enqueue([&]() {
        ++first;
        queue.Shutdown();
        lateAccepted = queue.Enqueue([&]() { ++second; });
    }));
    REQUIRE(queue.Enqueue([&]() { ++second; }));

    const auto res = queue.Drain();
    CHECK(first == 1);
    CHECK(second == 0);
    CHECK_FALSE(lateAccepted);
    CHECK(queue.IsClosed());
    CHECK(res.Executed == 1);
    CHECK(res.Cancelled == 1);
}

TEST_CASE("DeferredTaskQueue handles concurrent multi-thread producers and consumer drain safely", "[runner.queue]")
{
    DeferredTaskQueue queue;
    constexpr int kProducers = 4;
    constexpr int kPerProducer = 500;
    std::atomic<int> executed{0};
    std::atomic<int> producersDone{0};

    std::vector<std::thread> threads;
    threads.reserve(kProducers);
    for (int t = 0; t < kProducers; ++t)
    {
        threads.emplace_back([&]() {
            for (int i = 0; i < kPerProducer; ++i)
                queue.Enqueue([&]() { executed.fetch_add(1, std::memory_order_relaxed); });
            producersDone.fetch_add(1, std::memory_order_release);
        });
    }

    while (producersDone.load(std::memory_order_acquire) < kProducers)
        queue.Drain();
    queue.Drain();

    for (auto& th : threads)
        th.join();

    CHECK(executed.load(std::memory_order_relaxed) == kProducers * kPerProducer);
}
