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

## Broadcast fanout and transport lifetime

- The published base advanced to `f5c6f7a8027bb969f3dfff06134b3fd08c688e49`. It was merged into the isolated reliability branch at `05bd196eb0136e85b750be61eac2ad4a09ff60a5`. `509e7698` is the independent regression for this task.
- `testlab/headless/main.cpp` sends global chat after receiving the sender's player assignment and records decoded global chat on every client. `testlab/tests/test_replication_broadcast.py` waits for authentication, then checks exact text, sender name, delivery order and cardinality in 2- and 8-client sessions. Each client sees two distinct 768-byte repetitive texts with a short text between them, followed by the reliable shutdown sentinel. The repetitive texts exercise the Snappy-success case implied by the pinned compressor and payload shape. Raw frame headers were not captured.
- Production path is `OverlayService::HandleChatMessage` → `GameServer::SendToPlayers` → `TiltedConnect::Server::Send` → normal loopback transport → `TiltedConnect::Client::OnMessage` and typed headless decode. On the first successful compressed send the view's header and size change in place. Subsequent recipients use that header and data. For payloads where compression does not shrink the buffer, TiltedConnect keeps its original header and tries compression again per recipient.
- `ScopedSendBuffer` holds the thread-local scratch reservation through the view's destruction and uses a separate buffer for nested sends. The pinned view borrows storage and clears its base members on destruction. The Valve v1.4.1 send API allocates an owned message and copies the input payload before enqueueing it. This makes subsequent scratch reuse safe for accepted sends. TiltedConnect does not surface the send result through this API. [GameNetworkingSockets v1.4.1 send implementation](https://github.com/ValveSoftware/GameNetworkingSockets/blob/v1.4.1/src/steamnetworkingsockets/clientlib/steamnetworkingsockets_connections.cpp#L1963-L2017)
- Rebuilt with `xmake f -c -m releasedbg -y`, `xmake build -j 8 SkyrimServerRunner` and `xmake build -P testlab/headless -j 4 everbound_headless`. Source identity `v1.8.4-119-g05bd196e`. SHA-256 `STServer.dll` `2625fef7171deb9b384ff1f9fb15ab7c370e5c2c317a46764a7caff546e95efe`, `SkyrimTogetherServer.exe` `40fbf1316262b8f5c022e9e9cd0ef9940272e21ceb22a1c67465c188dcb84a22`, and `everbound_headless.exe` `a6fd914dc13503c1a9da6b58c7acadb85c1b4e4f4168758bc713d30202be77c7`.
- From `testlab/`, `.venv/Scripts/python.exe -m pytest -q tests/test_replication_broadcast.py tests/test_protocol_version.py tests/test_network_fault_injection.py tests/test_server_soak.py` passed all 9 selected tests in 95.81 s. Earlier broadcast cases decoded all messages and then timed out waiting for headless shutdown. Both probe modes now close when they receive the reliable shutdown notice.

## Follow-up

1. Audit critical overflow paths in RunnerService. Trigger currently discards its admission result, and QuestService has three unchecked QueueForSession calls. EquipmentDispatch handles rejection by logging it. A generation stamped at admission cannot identify work captured before a disconnect and submitted after the generation advanced. Establish producer-side session identity and operation-specific recovery before changing native or quest-specific code. Preserve Protagonist Mode.
2. Measure send-result failures and validate raw frame choices if needed for transport changes. Test non-global recipient filters independently of the verified global broadcast path.
3. Measure cache and snapshot retention. LatestActionCache caps entry count, with animation vector copies performed under a single mutex. Measure the vector capacities and update hold times before changing the policy. Check FormID reuse and disconnect by tracing producers to their cleanup paths. Extend TestLab resource monitoring and run progressive 2-, 4- and 8-client soaks.
4. Continue the network ordering, inventory and object invariants, production regressions, and replication profiles in the objective. Gameplay validation and certification remain open.
