// Priority 4: DeferredTaskQueue invariants (reentrancy without deadlock, mid-drain session cancellation,
// shutdown semantics, and concurrent producer/consumer safety).
#include <catch2/catch.hpp>

#include <DeferredTaskQueue.h>
#include "../client/EngineBridge/EquipmentDispatchState.h"

#include <atomic>
#include <latch>
#include <memory>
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

TEST_CASE("DeferredTaskQueue enforces capacity bounds and tracks overflow without deadlocking on rejected functor destruction", "[runner.queue]")
{
    DeferredTaskQueue queue(3);
    CHECK(queue.Capacity() == 3);

    int ran = 0;
    REQUIRE(queue.Enqueue([&]() { ++ran; }));
    REQUIRE(queue.Enqueue([&]() { ++ran; }));
    REQUIRE(queue.Enqueue([&]() { ++ran; }));
    CHECK(queue.PendingSize() == 3);
    CHECK(queue.PeakPending() == 3);

    // 4th task exceeds capacity and is rejected cleanly; its destructor runs outside m_mutex.
    bool destroyedOutsideLock = false;
    struct ReentrantDtor
    {
        DeferredTaskQueue* Queue;
        bool* Flag;
        ~ReentrantDtor()
        {
            if (Queue && Flag)
                *Flag = (Queue->PendingSize() == 3); // would deadlock if m_mutex were held!
        }
    };
    auto guard = std::make_shared<ReentrantDtor>(ReentrantDtor{&queue, &destroyedOutsideLock});
    CHECK_FALSE(queue.Enqueue([guard, &ran]() { ++ran; }));
    guard.reset();

    CHECK(destroyedOutsideLock);
    CHECK(queue.DroppedOverflow() == 1);
    CHECK(queue.Drain().Executed == 3);
    CHECK(ran == 3);
}

TEST_CASE("DeferredTaskQueue count-budgeted and time-budgeted drains preserve strict FIFO order and respect cancellation", "[runner.queue]")
{
    DeferredTaskQueue queue(64);
    std::vector<int> order;
    for (int i = 1; i <= 6; ++i)
        REQUIRE(queue.Enqueue([&, i]() { order.push_back(i); }, i >= 5));

    // Count budget of 2 runs [1, 2] and leaves [3, 4, 5, 6].
    const auto d1 = queue.Drain(2, 0);
    CHECK(d1.Executed == 2);
    CHECK(d1.HitBudget);
    CHECK(order == std::vector<int>{1, 2});

    // Time budget: task 3 sleeps 2ms so budget of 1000us defers [4, 5, 6] back to the front of the queue,
    // ahead of a newly enqueued task 7.
    DeferredTaskQueue timedQueue(64);
    std::vector<int> timedOrder;
    REQUIRE(timedQueue.Enqueue([&]() {
        timedOrder.push_back(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
        // Enqueue a new task while draining; deferred items [2, 3] must stay strictly ahead of [99].
        REQUIRE(timedQueue.Enqueue([&]() { timedOrder.push_back(99); }, false));
    }, false));
    REQUIRE(timedQueue.Enqueue([&]() { timedOrder.push_back(2); }, false));
    REQUIRE(timedQueue.Enqueue([&]() { timedOrder.push_back(3); }, true));

    const auto td1 = timedQueue.Drain(0, 1000);
    CHECK(td1.Executed == 1);
    CHECK(td1.HitBudget);
    CHECK(td1.ElapsedUs >= 1000);
    CHECK(td1.Pending == 3);
    CHECK(td1.ShallowPendingBytes >= td1.Pending * sizeof(std::function<void()>));
    CHECK(td1.Deferred == 3); // [2, 3] carried over ahead of reentrantly enqueued [99]

    // CancelSession before next drain cancels deferred session-scoped task 3 while keeping 2 and 99 in FIFO order.
    timedQueue.CancelSession();
    const auto td2 = timedQueue.Drain();
    CHECK(td2.Executed == 2);
    CHECK(timedOrder == std::vector<int>{1, 2, 99});
}

TEST_CASE("DeferredTaskQueue retains all in-flight slots and prevents competing drains", "[runner.queue]")
{
    DeferredTaskQueue queue(2);
    std::latch started(1);
    std::latch release(1);
    std::atomic<int> executions{0};
    std::atomic<int> accepted{0};
    size_t nestedExecutions = 0;
    DeferredTaskQueue::DrainResult result;

    REQUIRE(queue.Enqueue([&]() {
        started.count_down();
        release.wait();
        nestedExecutions = queue.Drain().Executed;
        ++executions;
    }));
    REQUIRE(queue.Enqueue([&]() { ++executions; }));
    std::jthread consumer([&]() { result = queue.Drain(); });
    started.wait();

    const size_t pendingWhileRunning = queue.PendingSize();
    constexpr int kProducers = 4;
    std::vector<std::jthread> producers;
    for (int i = 0; i < kProducers; ++i)
    {
        producers.emplace_back([&]() {
            if (queue.Enqueue([&]() { ++executions; }))
                ++accepted;
        });
    }
    producers.clear();
    const auto competing = queue.Drain();
    release.count_down();
    consumer.join();

    CHECK(pendingWhileRunning == 2);
    CHECK(accepted.load() == 0);
    CHECK(queue.DroppedOverflow() == kProducers);
    CHECK(queue.PeakPending() == 2);
    CHECK(competing.Executed == 0);
    CHECK(nestedExecutions == 0);
    CHECK(result.Executed == 2);
    CHECK(executions.load() == 2);
    CHECK(queue.PendingSize() == 0);
}

TEST_CASE("DeferredTaskQueue shutdown keeps the claimed callback and cancels the rest", "[runner.queue]")
{
    DeferredTaskQueue queue(2);
    std::latch started(1);
    std::latch release(1);
    bool secondRan = false;
    DeferredTaskQueue::DrainResult result;
    REQUIRE(queue.Enqueue([&]() {
        started.count_down();
        release.wait();
    }));
    REQUIRE(queue.Enqueue([&]() { secondRan = true; }));

    std::jthread consumer([&]() { result = queue.Drain(); });
    started.wait();
    queue.Shutdown();
    const bool accepted = queue.Enqueue([]() {});
    const size_t pendingWhileClosing = queue.PendingSize();
    release.count_down();
    consumer.join();

    CHECK_FALSE(accepted);
    CHECK_FALSE(secondRan);
    CHECK(pendingWhileClosing == 2);
    CHECK(result.Executed == 1);
    CHECK(result.Cancelled == 1);
    CHECK(queue.PendingSize() == 0);
}

TEST_CASE("DeferredTaskQueue accounts for cancelled captures until their destruction completes", "[runner.queue]")
{
    DeferredTaskQueue queue(1);
    std::latch destroying(1);
    std::latch release(1);
    auto capture = std::shared_ptr<int>(new int(0), [&](int* apValue) {
        destroying.count_down();
        release.wait();
        delete apValue;
    });
    REQUIRE(queue.Enqueue([capture]() {}, true));
    capture.reset();
    std::jthread canceller([&]() { queue.CancelSession(); });
    destroying.wait();

    const size_t pendingDuringDestruction = queue.PendingSize();
    const bool acceptedDuringDestruction = queue.Enqueue([]() {});
    release.count_down();
    canceller.join();

    CHECK(pendingDuringDestruction == 1);
    CHECK_FALSE(acceptedDuringDestruction);
    CHECK(queue.PendingSize() == 0);
    CHECK(queue.Enqueue([]() {}));
}


TEST_CASE("DeferredTaskQueue rejects a producer's old session before checking capacity", "[runner.queue]")
{
    DeferredTaskQueue queue(1);
    std::latch captured(1);
    std::latch submit(1);
    bool accepted = true;
    int executed = 0;
    std::jthread oldProducer([&]() {
        const uint64_t cOldSession = queue.GetSessionGeneration();
        captured.count_down();
        submit.wait();
        accepted = queue.EnqueueForSession(cOldSession, [&]() { executed += 100; });
    });
    captured.wait();

    const uint64_t cNewSession = queue.CancelSession();
    const bool validAccepted = queue.EnqueueForSession(cNewSession, [&]() { ++executed; });
    submit.count_down();
    oldProducer.join();

    CHECK(validAccepted);
    CHECK_FALSE(accepted);
    CHECK(queue.DroppedOverflow() == 0);
    CHECK(queue.Drain().Executed == 1);
    CHECK(executed == 1);
}

TEST_CASE("Equipment dispatch releases reservations when deferred callbacks are discarded", "[runner.queue]")
{
    auto state = std::make_shared<EngineBridge::EquipmentDispatchState>();
    DeferredTaskQueue queue(1);
    const auto enqueue = [&]() {
        auto slot = EngineBridge::EquipmentDispatchState::TryReserve(state, 1);
        if (!slot)
            return false;
        return queue.EnqueueForSession(queue.GetSessionGeneration(), [slot = std::move(slot)] {});
    };

    REQUIRE(enqueue());
    CHECK_FALSE(enqueue());
    queue.CancelSession();

    REQUIRE(queue.Enqueue([] {}));
    CHECK_FALSE(enqueue()); // A rejected queue submission must release its equipment slot.
    CHECK(queue.Drain().Executed == 1);
    REQUIRE(enqueue());
    CHECK(queue.Drain().Executed == 1);
    REQUIRE(enqueue());

    state->Close();
    CHECK_FALSE(state->IsAlive());
    queue.Shutdown();
    CHECK(EngineBridge::EquipmentDispatchState::TryReserve(state, 1));
}
