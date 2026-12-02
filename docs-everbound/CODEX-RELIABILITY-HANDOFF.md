# Codex reliability handoff

Branch `agent/codex-reliability` in `D:/tmp/everbound-codex-reliability`. The standalone Git mirror fetched the published `everbound-dev` at `7f490c89f5d0b4071e813960f2bd93cde3b2c6d2`. All four submodules were checked out at the recorded pins. The Everbound v0.2 gameplay gate is tracked in the canonical Obsidian ledger.

## Deferred execution

`b0d173447064784ba844a55159e5cc513e72b556` changes `Code/encoding/DeferredTaskQueue.h`, `Code/client/Services/RunnerService.h`, `Code/client/Services/Generic/RunnerService.cpp`, and `Code/tests/deferred_runner_test.cpp`.

- Reproduced on the published base with capacity 2. While two callbacks occupied the batch, a third enqueue succeeded and a nested drain ran it ahead of the older callback. With the fix the enqueue is rejected and the nested drain executes zero callbacks.
- A slot stays charged through batch extraction, invocation and capture destruction. A single drain owns the batch. Callbacks and capture destructors run outside the queue mutex, and budgeted leftovers retain FIFO order.
- Shutdown and disconnect invalidate unclaimed work. A claimed callback can finish. The World owner still needs to quiesce updates and event producers before object destruction. The regression holds a live callback across Shutdown and checks that the following callback is cancelled.
- The budget log reports outstanding depth, shallow task bytes, age of the oldest selected task at batch start, and drain time. Shallow bytes count task records. Heap captures and allocator retention need separate profiling.

## Verification

- MSVC 2026 x64 releasedbg. `xmake f -m releasedbg -y`, `xmake build -j 8 TPTests`, `xmake run TPTests` and `xmake build -j 8 SkyrimTogetherClient` exited 0. The final full TPTests run passed 114 cases and 62,828 assertions with no filter. The binaries contain the changes committed in `b0d17344` and were built before that commit.
- `TPTests.exe` SHA-256 `63cccb713db0dda2a35ee30b1896e17bc438197ae8a732e81c93623df1467a69`.
- `SkyrimTogetherClient.lib` SHA-256 `e6b2751570671c35f0bd9933a3509e05d425dc267e7c7aa452ed68fc3d41c19b`.
- MSVC x64 AddressSanitizer passed the 9 focused queue cases and 82 assertions. From a VS x64 developer prompt, build a Catch2 2.13.9 main and `Code/tests/deferred_runner_test.cpp` with `cl /std:c++20 /EHsc /Zi /fsanitize=address`, the Catch2 and `Code/encoding` include directories, then run with `[runner.queue]`. LLVM 23 clang-cl ASan gave 0xC0000005 for the existing concurrent-producer case on both the published base and candidate. MSVC provided the passing sanitizer run.
- Local MinGW 13.2 `-O2` microbenchmark used 25 warmup cycles and 250 measured cycles, each enqueueing 4,096 trivial callbacks and draining them in batches of 512. Three alternating runs per variant yielded baseline p95 drain of 23.4–24.0 µs and candidate p95 of 29.5–31.9 µs. Median enqueue plus drain per cycle ranged from 231.9–292.6 µs on baseline and 516.7–555.6 µs on the candidate. A standalone microbenchmark does not establish Skyrim frame-time impact.

## Follow-up

1. Audit critical overflow paths in RunnerService. Trigger currently discards its admission result, and QuestService has three unchecked QueueForSession calls. EquipmentDispatch handles rejection by logging it. A generation stamped at admission cannot identify work captured before a disconnect and submitted after the generation advanced. Establish producer-side session identity and operation-specific recovery before changing native or quest-specific code. Preserve Protagonist Mode.
2. Verify the transport path with real recipients. The pinned TiltedConnect `e6f5759364a64462e717db1153781a7eae26a13e` PacketView borrows its backing bytes, mutates the framing byte on construction, and clears its members before the owning base destructor can free them. Server::Send mutates the packet in place if Snappy shrinks it, then calls GameNetworkingSockets 1.4.1 SendMessageToConnection. The view is destroyed before ScopedSendBuffer releases the scratch reservation. Test consecutive distinguishable compressible and small global chat broadcasts in isolated TestLab clients and assert exact decoded payload and recipient counts. Audit transport send results and copy semantics separately.
3. Measure cache and snapshot retention. LatestActionCache caps entry count, with animation vector copies performed under a single mutex. Measure the vector capacities and update hold times before changing the policy. Check FormID reuse and disconnect by tracing producers to their cleanup paths. Extend TestLab resource monitoring and run progressive 2-, 4- and 8-client soaks.
4. Continue the network ordering, inventory and object invariants, production regressions, and replication profiles in the objective. Gameplay validation and certification remain open.
