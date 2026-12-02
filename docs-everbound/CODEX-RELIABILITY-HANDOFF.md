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
- `testlab/headless/main.cpp` sends global chat after receiving the sender's player assignment and records decoded global chat on every client. `testlab/tests/test_replication_broadcast.py` waits for authentication, then checks exact text, sender name, delivery order and cardinality in 2- and 8-client sessions. Each client sees two distinct 768-byte repetitive texts with a short text between them, followed by the reliable shutdown sentinel. The repetitive texts exercise the Snappy-success case implied by the pinned compressor and payload shape. Raw frame capture remains pending.
- Production path is `OverlayService::HandleChatMessage` → `GameServer::SendToPlayers` → `TiltedConnect::Server::Send` → normal loopback transport → `TiltedConnect::Client::HandleMessage` and typed headless decode. On the first successful compressed send the view's header and size change in place. Subsequent recipients use that header and data. For payloads where compression does not shrink the buffer, TiltedConnect keeps its original header and tries compression again per recipient.
- `ScopedSendBuffer` holds the thread-local scratch reservation through the view's destruction and uses a separate buffer for nested sends. The pinned view borrows storage and clears its base members on destruction. The Valve v1.4.1 send API allocates an owned message and copies the input payload before enqueueing it. This makes subsequent scratch reuse safe for accepted sends. TiltedConnect does not surface the send result through this API. [GameNetworkingSockets v1.4.1 send implementation](https://github.com/ValveSoftware/GameNetworkingSockets/blob/v1.4.1/src/steamnetworkingsockets/clientlib/steamnetworkingsockets_connections.cpp#L1963-L2017)
- Rebuilt with `xmake f -c -m releasedbg -y`, `xmake build -j 8 SkyrimServerRunner` and `xmake build -P testlab/headless -j 4 everbound_headless`. Source identity `v1.8.4-119-g05bd196e`. SHA-256 `STServer.dll` `2625fef7171deb9b384ff1f9fb15ab7c370e5c2c317a46764a7caff546e95efe`, `SkyrimTogetherServer.exe` `40fbf1316262b8f5c022e9e9cd0ef9940272e21ceb22a1c67465c188dcb84a22`, and `everbound_headless.exe` `a6fd914dc13503c1a9da6b58c7acadb85c1b4e4f4168758bc713d30202be77c7`.
- From `testlab/`, `.venv/Scripts/python.exe -m pytest -q tests/test_replication_broadcast.py tests/test_protocol_version.py tests/test_network_fault_injection.py tests/test_server_soak.py` passed all 9 selected tests in 95.81 s. Earlier broadcast cases decoded all messages and then timed out waiting for headless shutdown. Both probe modes now close when they receive the reliable shutdown notice.

## Phased server resource sampling

`98435ac5` adds an optional `--recovery` interval to `testlab/scripts/server_soak.py`. Sampling continues on the same PID after the reconnect workers finish, with steady clients connected. `testlab/lab/monitor.py` labels the samples and reports per-phase private bytes, RSS, thread and handle counts, and CPU. Missing private-byte data remains null. The default zero-duration recovery keeps the existing smoke and soak workload.

Ran serially with `--clients 2/4/8`, `--hold-clients 1/2/3`, `--duration 30/60/120`, `--recovery 15 --interval 1 --client-timeout-ms 8000 --pause-ms 150 --churn-modes valid,inv-origin-converge,dup-assign-dynamic,stale-epoch-events`. Artifacts are in `testlab/runs/reliability-soaks-20261201-231420`, with a `soak_result.json` per configuration. Each recovered phase contains 15 samples with private-byte summaries verified against the raw samples. All servers shut down with exit 0 and zero parse errors.

| Clients | Workload | Successful / failed churn | RSS start / peak / end (MiB) | Private start / peak / end (MiB) | Private after churn (MiB) | Max threads | Handles start / peak / end |
|---|---:|---:|---:|---:|---:|---:|---:|
| 2 | 30 s | 26 / 0 | 17.031 / 18.488 / 18.488 | 71.109 / 72.504 / 72.504 | 72.504 to 72.504 | 12 | 192 / 193 / 191 |
| 4 | 60 s | 59 / 8 | 17.039 / 19.113 / 19.035 | 71.047 / 72.984 / 72.867 | 72.961 to 72.867 | 12 | 193 / 193 / 191 |
| 8 | 120 s | 278 / 40 | 17.008 / 21.957 / 21.957 | 71.090 / 75.609 / 75.609 | 75.609 to 75.609 | 12 | 192 / 193 / 191 |

The 4- and 8-client mixed runs failed due to churn errors, all sampled in `inv-origin-converge`. Under that workload the short post-churn private-byte windows were flat or fell slightly. Entity counts, allocator traces and longer steady-state windows remain necessary to classify retained memory.

### Concurrent convergence fixture

The diagnostic under `testlab/runs/reliability-soaks-20261201-231420/diagnose_inv.py` launches two existing convergence probes on one server, either serially or staggered by 350 ms. Both serial probes passed. In three staggered repeats both probes bound to the same actor in epoch 1. The first received its final snapshot and left. Server debug logs confirmed ownership transfer to the remaining client and epoch 1 to 2. The remaining client's oracle kept the epoch from its initial assignment and timed out with two pushed snapshots and no matching final solicited response. The observed source path uses the old epoch from `m_assignResponses.front()`. This isolates a headless fixture failure and provides a production handoff scenario for separate regression coverage. Preserve the shared-actor case when making the performance workload use independent actor identities.

## Inventory handoff regression and isolated soak rerun

`56b0b0a3` changes `testlab/headless/main.cpp`, `testlab/tests/test_inventory_fixtures.py`, and `testlab/scripts/server_soak.py`.

- The shared-actor loopback test holds an epoch-1 owner until the receiver enters the cell. The owner closes, the server transfers the same actor to epoch 2, and the receiver sends two reliable snapshot requests. The epoch-1 cookie 900 produces no reply, and the epoch-2 cookie 901 returns the same actor and its five gold. The test synchronizes on assignment, cell entry, and ownership transfer.
- Soak workers running `inv-origin-converge` now get separate NPC reference IDs and interior cells. The default standalone fixture retains its original actor and cell. The shared-actor case has its own regression rather than being inferred from timeouts in a resource run.
- `xmake build -P testlab/headless -j 4 everbound_headless` passed. From `testlab/`, `.venv/Scripts/python.exe -m pytest -q tests/test_inventory_fixtures.py tests/test_movement_order.py tests/test_replication_broadcast.py tests/test_network_fault_injection.py` passed all 23 selected tests in 54.68 s. The server binaries and auth version are the recorded `05bd196e` build. The new headless executable contains `56b0b0a3` fixture changes and has SHA-256 `7b2baf500eccab432971ae0a4b5a2856010806a596671c62be13c31328dbe6bc`. The executable was compiled before the test commit. Auth version remains `v1.8.4-119-g05bd196e`.
- Repeated the same mixed modes, hold counts, and 30/60/120 s workload durations with 15 s afterward. All 634 churn cycles passed, including 160 inventory convergence probes. Every server exited 0 after sending shutdown notices to every hold client, with zero parse errors. Windows 11 build 26200, Ryzen 5 5600GT, 6 cores and 12 logical CPUs. Raw resource samples and per-mode counts are under `testlab/runs/reliability-isolated-soaks-20261201-232443`.

| Clients | Churn cycles | RSS start / peak / end (MiB) | Private start / peak / end (MiB) | CPU (% of one core) | Max threads | Handles start / peak / end |
|---|---:|---:|---:|---:|---:|---:|
| 2 | 26 | 17.047 / 18.496 / 18.496 | 71.066 / 72.535 / 72.535 | 0.405 | 12 | 193 / 193 / 191 |
| 4 | 100 | 17.090 / 19.496 / 19.496 | 71.117 / 73.465 / 73.453 | 0.755 | 12 | 193 / 193 / 191 |
| 8 | 508 | 17.074 / 23.645 / 23.645 | 71.098 / 77.352 / 77.352 | 1.142 | 12 | 193 / 193 / 191 |

Private bytes were constant over each set of 15 post-churn samples. The old and new workloads differ in how many operations finish, so these rows characterize the successful repeats and should stay separate from memory improvement claims.

### PID-scoped Windows heap trace

`testlab/runs/reliability-isolated-soaks-20261201-232443/trace_heap.py` used `wpr -snapshotconfig heap -pid <pid> enable`, a named `HeapSnapshot` instance, and three PID-scoped snapshots. The snapshot command needs the same `-instancename` as start and stop. The first attempt exposed that requirement. The successful run recorded idle and two post-churn phases on PID 10424. Each wave completed 16 operations across the four modes and four workers. The ETL is `heap-probe-retry/server-heap.etl` in that run directory, with `os-samples.json` for phase alignment. The trace stopped and the PID setting was disabled. [Microsoft WPR heap snapshot procedure](https://learn.microsoft.com/en-us/windows-hardware/test/wpt/record-heap-snapshot)

`xperf -a heapsnapshot -instance -count` found three snapshots for PID 10424, and trace statistics reported zero lost events or buffers. OS private bytes were 74,555,392 → 76,197,888 → 76,394,496. The `xperf -a heapsnapshot -data` decoder reported instance and stack-data count mismatches, so the trace currently supports capture verification only. Per-allocation byte totals, custom allocator retention, live entity cardinality, and longer quiet windows remain open.

## Inventory correction ordering

The isolated branch incorporated published `2fd6b02e4fbb02590b78653077eaa6153401127a` at `cbe55131155787bedeecf74de304cd17b7f7aede`. The upstream change updates the health broadcast fixture.

- `e0cb1ea3` adds the `inv-origin-burst` headless probe and TestLab regression. A single authenticated session owns two epoch-1 NPCs with five gold each. Two consecutive reliable requests each remove nine. Subsequent assignments verify that both canonical inventories reach zero. The first unsolicited snapshot arrives and the second remains absent through the 2.2 s observation after the canonical replies. Raw probe in `testlab/runs/inventory-correction-burst-repro/probe.log`. The test marks only this exact known outcome XFAIL and still asserts successful auth, two distinct canonical identities, and both committed mutations. The loss occurs when the second push consumes the same one-second budget used for solicited recovery. A repair needs causal ordering with later optimistic local edits. Replaying an older snapshot after the one-second window can erase an edit that the server has yet to acknowledge.
- `d815a614` replaces the client-wide 2,048-key convergence map with a monotonic revision on each live `LocalComponent` and `ObjectComponent`. The previous global clear erased the stale-snapshot guard for unrelated live bindings, even when refreshing an already known key. The new cursor accepts equal revisions for no-op corrections. After native application the service rechecks the original entity, form, server ID and actor epoch where applicable before recording the revision. Object ID or form rebinding gives the component a fresh cursor. Assignment, ownership transitions and disconnect already create or clear the local components. Native hooks and wire messages retain their existing paths.
- `xmake build -j 8 TPTests`, `xmake run TPTests '[inventory.revision]'`, `xmake run TPTests`, and `xmake build -j 8 SkyrimTogetherClient` passed. Focused revision tests passed 2 cases and 11 assertions, including more than 2,048 live bindings, same-revision eligibility, rebinding, and entity destruction. Full TPTests passed 117 cases and 38,224 assertions. Client sources match `d815a614`, compiled before the commit with generated auth identity `v1.8.4-127-ge0cb1ea3`. SHA-256 `TPTests.exe` `b7eecf98deccb330d0fddb731ca63a2524801cd42480f367748871dbd54f7183`, `SkyrimTogetherClient.lib` `f08c961e45285f30f8c48ab64b1521f155b61dfc436611c101050bcab4cb7012`. In-game application of client snapshots remains pending.
- `.venv/Scripts/python.exe -m pytest -q -rx tests/test_inventory_fixtures.py tests/test_health_broadcast.py` ran from `testlab/` with the server and headless auth identity `v1.8.4-119-g05bd196e`. Headless SHA-256 `75d1b2f4ebfa22ff4e6219c2956a6190645413bc80fa688cc3fca4afde29e18b` includes the burst probe. Result was 14 passed and 1 XFAIL in 116.44 s. These are production server handler tests plus headless decoding. The C++ component tests and the client build cover the separate revision fix.

Rechecked on the branch including published `13661572`: `pytest -q -rx tests/test_inventory_fixtures.py -k two_clamped_operations` reproduced the same XFAIL. `NotifyInventorySnapshot.Revision` orders canonical revisions. It does not identify the prefix of origin operations included. The native hook paths enqueue the inventory event before calling the original game function, and `InventoryService::OnInventoryChangeEvent` assigns the operation ID only when the runner dispatches the event. A sent-operation watermark alone therefore misses mutations already captured by the runner. An end-to-end repair must order the bounded correction against both transmitted and deferred local mutations and recheck the live binding before applying. A timer-only resend cannot prove that invariant.

## Live replication entities and allocator retention

The isolated branch incorporated published `27f338201056f3d30828215c3ed8456626aff664` at `3bfc909ad9451427238f4ee98d34bf18c0cd26f9`. `1c88809e` adds the read-only local server console command `/replicationstats <sample-id>` in `Code/server/ReplicationStats.cpp`. TestLab can sample the pinned EnTT registry on the server update thread at baseline, mid-workload, and after churn. `live` is `registry.alive()`; `slots` is `registry.size()` and includes free slots. The report also records authenticated players and the character, object, and inventory component counts. The command emits a correlated row to the server log, and entity sampling is opt-in in the soak script.

`xmake f -c -m releasedbg -y`, `xmake build -j 8 SkyrimServerRunner`, and `xmake build -P testlab/headless -j 4 everbound_headless` passed. The final server build contains the telemetry changes and predates their commit. Authentication identity `v1.8.4-132-g3bfc909a`. SHA-256 `STServer.dll` `89690dedae6b5c4dc9f208a1eb1e8a9c3ac50d5ff469a93dc7e4a2206742a5ce`, `SkyrimTogetherServer.exe` `6721c54d9a36ae83ff0d80b091880055356e6e80bf86f2714132066bc1498f37`, and `everbound_headless.exe` `61833ca4c7dd546270e4187069ffc3cfee7579e67201bf25d37c8facad955c14`.

`.venv/Scripts/python.exe -m pytest -q tests/test_server_soak.py` passed all four tests in 79.30 s. The controlled object test registered one actor and two objects, each with an inventory component, and returned all live counts to zero on clean disconnect. EnTT kept three reusable slots. The first smoke used the earlier console-only output and failed to collect samples. The final logger and matching builds delivered the expected output.

Ran the same progressive mixed soak with `--entity-samples`, 2/4/8 client slots, 1/2/3 hold clients, durations 30/60/120 s, 15 s after churn, 1 s process-resource sampling, and the same four churn modes. All 635 cycles passed, with zero parse errors and exit code 0 on each server. Artifact directory `testlab/runs/reliability-entity-soaks-20261201-234751`.

| Client slots | Cycles | Midpoint players | Midpoint live / slots | After-churn live / slots | Private start → end (MiB) | RSS end (MiB) |
|---|---:|---:|---:|---:|---:|---:|
| 2 | 26 | 1 | 0 / 1 | 0 / 1 | 71.098 → 72.516 | 18.516 |
| 4 | 99 | 4 | 2 / 2 | 0 / 2 | 71.113 → 73.289 | 19.375 |
| 8 | 510 | 7 | 4 / 5 | 0 / 5 | 71.117 → 77.770 | 23.691 |

Baseline live and slot counts were zero in all three runs. After churn all live actor, object, and inventory counts returned to zero while 1, 2, and 3 authenticated hold clients remained. The three samples describe those instants. Allocation attribution for the retained process bytes remains open.

`llvm-nm --undefined-only` on the pinned TiltedCore 0.2.9 library exposed its dependencies on mimalloc allocation functions. A standalone MSVC probe linked to the installed mimalloc 2.2.4 ran `mi_stats_get` before allocating 6 MiB, after allocation, and after `mi_free`. Reserved bytes were 0 → 1 GiB → 1 GiB and committed bytes were 0 → 32 MiB → 32 MiB. Requested, normal, and huge live-byte fields stayed zero with this build. The standalone result demonstrates allocator retention and confirms those live-byte fields are unsuitable for attributing the dedicated server's retained bytes with the current library. Source and command are `allocator-probe.cpp` and `run-allocator-probe.cmd` in the same artifact directory.

### Independent native-path review

`8e8f4048` routes incoming equipment through `ActorBindingTracker::ExecuteRemoteOperation`. The caller in `InventoryService::OnNotifyEquipmentChanges` ignores the returned verdict after handling the explicit `WaitingFor3D` case. A transient native actor lookup failure can return `NotReady` for a still-current epoch, record a cancellation, and leave the persistent equipment update without a recovery marker. The source path warrants a runtime case for a registered remote binding whose actor is temporarily unavailable. Use the existing epoch-scoped equipment recovery path when readiness returns. Gameplay evidence remains pending.

## Equipment callback lifetime across session changes

The isolated branch incorporated published `e829b10da2e4165d6053627a3993ada63618c720` at `391948db037bc25481d99ed853924799dc01f308`. `2e3c8a97` changes `DeferredTaskQueue.h`, `RunnerService.h`, the EngineBridge equipment dispatch wrapper and its reservation state, and `Code/tests/deferred_runner_test.cpp`.

- The old pilot decremented its 1,024-slot counter only on callback execution or rejection. The reproduction uses the pinned pre-change queue and original counter logic at capacity one. Cancelling the session left runner pending at zero and equipment pending at one, so the next session's submission failed. Source in `testlab/runs/equipment-dispatch-lifetime/baseline/reservation-repro.cpp`.
- Each accepted equipment slot now belongs to the callback capture and is freed when its final copy is destroyed. This covers execution, rejection, disconnect and shutdown while holding the existing pilot cap. The state shared by the reservation outlives callback destruction without accessing the dispatch object. Execution still uses the existing World quiescence contract.
- The equipment producer captures a runner generation before it reads the ownership stamp. Admission checks that generation under the queue mutex before charging capacity. A stale producer cannot place a task in the new session or consume its overflow budget. The tests suspend an old producer across cancellation and a current admission, then prove only the current callback runs. The reservation regression covers cancellation, failed global admission, execution and shutdown. Quest-specific producers still use the admission-time API.
- `xmake build -j 8 TPTests`, focused `[runner.queue]`, full TPTests and `xmake build -j 8 SkyrimTogetherClient` passed. Focused 11 cases / 97 assertions, including the MSVC AddressSanitizer run. Full 124 cases / 39,836 assertions. SHA-256 `TPTests.exe` `ac94c2f17b1dae6f8a1b26a2f2da47c70b6a0f49867d5b275527ba470eef2db6`. `SkyrimTogetherClient.lib` `1bd2bb7ab35e50164f5a9660c43b9dfcf1ce8f981f008120f0607e4310dd91b6`. The source includes `2e3c8a97` and was compiled before that commit. The incremental build retained generated auth identity `v1.8.4-132-g3bfc909a`. A fresh coherent launcher/server candidate remains a separate QA step.
- The reservation adds one shared ownership control block per equipment callback. The local MinGW `-O2` harness `testlab/runs/equipment-dispatch-lifetime/reservation-bench.cpp` compared the counter and reservation on the same queue, with 25 warmup and 250 measured batches of 1,024 callbacks and drains of 512. Across three runs, old median 98.3–162.3 ns/task and p95 151.3–207.1 ns/task, new median 145.5–183.5 ns/task and p95 239.4–306.1 ns/task. These timings apply to the standalone harness. Equipment hook cost in game remains open.

## Controlled movement replication

`9f971f1b2483956a2b8b11b1634495fb9300afc5` adds per-peer transport measurements to `Code/server/ReplicationStats.cpp` and extends TestLab in `headless/main.cpp`, `scripts/server_soak.py`, `scripts/replication_profile.py`, and `tests/test_server_soak.py`. The console command samples authenticated players through the same pinned GameNetworkingSockets v1.4.1 interface used by TiltedConnect. The sample ID ties per-peer RTT, recent inbound and outbound byte rates, and pending reliable bytes to the entity counter on the server update thread.

- One source entered a shared interior and assigned ordinary actors, then sent epoch-bound movement batches every 100 ms with the production unreliable no-Nagle flag. Every observer decoded movement for all assigned actors before measurement started. Each sample required the exact actor and peer population and positive total traffic in both directions. The script also required a graceful server shutdown, an exit code of zero from every client and no server parse errors.
- From `testlab`, run `./.venv/Scripts/python.exe scripts/replication_profile.py --clients 8 --actors 32 --seconds 8 --out runs/profile-8x32`. The six runs at `testlab/runs/reliability-replication-profile-20261202-000930` each captured four transport samples after warmup. The source and the observers shared one Windows host.

| Clients | Actors | CPU (% of one core) | Peak RSS (MiB) | Peak private (MiB) | Server TX (B/s) | Server RX (B/s) |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 2 | 4 | 1.36 | 18.29 | 72.28 | 922–1,102 | 892–1,068 |
| 2 | 32 | 0.19 | 18.54 | 72.27 | 3,920–4,328 | 3,843–4,201 |
| 4 | 4 | 0.39 | 18.45 | 72.33 | 2,788–3,196 | 927–1,248 |
| 4 | 32 | 0.97 | 18.64 | 72.27 | 11,700–12,734 | 3,926–4,378 |
| 8 | 4 | 0.39 | 18.63 | 72.48 | 6,366–7,969 | 943–1,598 |
| 8 | 32 | 0.39 | 19.33 | 72.46 | 27,247–30,223 | 3,937–4,733 |

TX and RX ranges use the minimum and maximum of the sum across peers at each sample. These are the transport's recent byte-rate estimates. RTT was 0 ms and pending reliable bytes were 0 at every sample. The RTT resolution gives no useful latency distribution on this loopback run. The short CPU windows show substantial variation and do not establish a scaling curve. The workloads used a steady owner, one interior and synthetic movement with empty animation variables. Source-to-observer timing follows below. The sections below measure loopback handoff timing. The seeded tests below add adverse packet conditions. The results still use one interior and one owner cohort.

The server and headless builds succeeded with `xmake build -j 8 SkyrimServerRunner` and `xmake build -P testlab/headless -j 4 everbound_headless`. They contain the change committed in `9f971f1b` and were built before the commit. The server startup identity was `v1.8.4-139-g4237735e`. SHA-256 values are `7cbcfb26f4fdcda0cdf4f8fd9f114a488e81931c5b05b8fe6a9da6049d782e8b` for `SkyrimTogetherServer.exe`, `107c3850ba1f069e976fb89169e72e045fb30a15cb78eb40c79e43f8d567cdf0` for `STServer.dll`, and `c21b68c1ae49d4a9921f456ab4d2e60ef9bbbb64216bce3546e410605021bb93` for `everbound_headless.exe`.

A 60-second run with 8 clients and 128 actors added 30 transport samples in `testlab/runs/reliability-replication-stress-20261202-001348`. All seven observers decoded all 128 actors before the sampling window. Server TX was 89,396–98,433 B/s and RX was 12,819–14,419 B/s. The process averaged 1.369% of one core over 59.349 sampled seconds. Its peaks were 21.08 MiB RSS and 49.31 MiB private. RTT and pending reliable bytes remained zero at the sample points. This is one 60-second observation under a larger actor load.

From `testlab`, `./.venv/Scripts/python.exe -m pytest -q tests/test_server_soak.py tests/test_replication_broadcast.py tests/test_movement_order.py` passed all 14 cases in 110.92 s. Coverage includes peer telemetry on object registration and cleanup, compressed multi-recipient chat, and capture-tick ordering after A-to-B-to-A ownership transfer.

### Source-to-observer latency

TestLab correlates the source timestamp immediately before movement serialization with the timestamp after each observer decodes the full movement batch. The production relay preserves the capture tick used to join those timestamps. All clients used the same Windows performance counter, measured at 10 MHz. The trace uses the existing wire capture tick. The headless trace keeps at most 4,096 samples per process and writes them after shutdown. The first diagnostic run included the generic packet log before the observer timestamp. The matrix below was rerun after moving the observer measurement ahead of that log and suppressing generic per-movement logging in profile mode. [Windows performance counter guidance](https://learn.microsoft.com/en-us/windows/win32/sysinfo/acquiring-high-resolution-time-stamps)

| Clients | Actors | Window (s) | Source batches | Full observer batches | Observer median range (ms) | Observer p95 range (ms) | Maximum (ms) |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 2 | 32 | 12 | 110 | 110 | 15.413 | 16.262 | 18.033 |
| 4 | 32 | 12 | 110 | 330 | 10.523–15.609 | 17.073–17.794 | 19.369 |
| 8 | 32 | 12 | 110 | 770 | 11.898–15.585 | 16.600–17.979 | 26.157 |
| 8 | 128 | 60 | 548 | 3,836 | 12.163–15.356 | 17.485–18.267 | 27.063 |

Zero missing and duplicate full batches in the four measured windows. The numbers include client and server update scheduling and decoding. They cover TestLab loopback and steady ownership. The next section measures ownership release to resumed movement. Game simulation and WAN latency remain unmeasured.

Raw artifacts: `testlab/runs/reliability-relay-latency-final-20261202-002736`. From `testlab`, run `./.venv/Scripts/python.exe scripts/replication_profile.py --clients 8 --actors 128 --seconds 60 --out runs/profile-latency-8x128`. Each observer reports a nearest-rank p95 and counts of missing or duplicate full batches. `tests/test_replication_profile.py` verifies window boundaries, reordered, missing and duplicate batches, the percentile values and rejection of negative elapsed time.

The source builds passed with `xmake build -j 8 SkyrimServerRunner` and `xmake build -P testlab/headless -j 4 everbound_headless`. The server startup identity was `v1.8.4-143-g4baffff3`. SHA-256: `fdbc08a390c758c4bfb3f3a361836ed5732100087aa40b5e406cc84fcd84745c` (runner), `b117627f84230dccfa5cd06a14755f835708030657c8bcfc1c6b3b85be01ea49` (server DLL), `6e72510615dfd2a6bdbeef9f768c44fc88af46c1ce5bf432aa8b689e231f2bd1` (headless).

The headless binary contains the source committed in `fcaa2b7bec4efc668318c036549c73d2a582533d` and was built before the commit. From `testlab`, `./.venv/Scripts/python.exe -m pytest -q -rx tests/test_replication_profile.py tests/test_replication_broadcast.py tests/test_movement_order.py tests/test_health_broadcast.py tests/test_inventory_fixtures.py` reported 26 passed and one expected failure in 96.74 s. The expected failure is the confirmed second origin correction loss.

### Ownership handoff under replication load

The opt-in `--ownership-handoff` phase starts after the steady profile. The current owner sends ordinary reliable `RequestOwnershipTransfer(Relinquish)` messages for each loaded NPC. All peers must decode the same successor and the next epoch for every actor. A successor resumes ordinary movement immediately after processing its grant and continues at the steady cadence. The profile requires the first epoch-two movement for every actor at every other peer, including the former owner. The same Windows performance counter times each release, the successor's decoded grant, and each observer's first decoded movement. The parser tests also reject missing observers and disagreement about the successor.

| Clients | Actors | Run | Release to grant p95 (ms) | Release to observer movement p95 (ms) | First release to all observers (ms) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 2 | 4 | 1 | 15.866 | 31.559 | 31.559 |
| 2 | 32 | 1 | 26.277 | 31.689 | 31.716 |
| 4 | 4 | 1 | 17.627 | 32.703 | 32.703 |
| 4 | 32 | 1 | 20.141 | 35.785 | 35.809 |
| 8 | 4 | 1 | 29.338 | 47.172 | 47.194 |
| 8 | 32 | 1 | 14.004 | 31.982 | 32.022 |
| 8 | 128 | 1 | 20.666 | 36.823 | 36.913 |
| 8 | 128 | 2 | 21.047 | 36.969 | 37.180 |
| 8 | 128 | 3 | 20.520 | 36.685 | 36.803 |

All nine runs passed, covering 492 individual transfers and 3,084 actor-observer pairs. All clients stayed in the same interior, and the server chose one successor per run. Actor and connected-peer counts remained unchanged in the post-handoff samples. The release timings start as the source submits each request after the control file is observed. The p95 for movement uses actor-observer pairs. The final column measures the whole burst from the first release to the last expected observation. The workload uses simultaneous voluntary transfers of fresh actors with small state in loopback. It leaves WAN conditions, repeated churn in a single long-lived session, and native engine application open.

Artifacts are in `testlab/runs/reliability-ownership-handoff-20261202-003636`. Reproduce one run from `testlab` with `./.venv/Scripts/python.exe scripts/replication_profile.py --clients 8 --actors 128 --seconds 6 --ownership-handoff --out runs/handoff-8x128`. The steady-only CLI also passed with 2 clients and 4 actors.

The headless target built with `xmake build -P testlab/headless -j 4 everbound_headless`. SHA-256 `d50007d65ae9541ffff981bdde28845fd8a216055654849de4d56998c8d6a673`. This phase used the server binaries and startup identity recorded above.

The headless binary contains the source committed in `90870695bf3a454c4726acd0a45bd37e73479dd5` and was built before that commit. From `testlab`, `./.venv/Scripts/python.exe -m pytest -q -rx tests/test_replication_profile.py tests/test_movement_order.py tests/test_replication_broadcast.py tests/test_health_broadcast.py tests/test_inventory_fixtures.py` returned 29 passes and one expected inventory correction failure in 96.72 s.

### Seeded UDP faults and shutdown isolation

`769435f9215cefaceab43ca2593ce0e1ea68a93b` wraps each client's production UDP connection in a pair of seeded TestLab channels. Each relay socket is bound to loopback and pins the source to the client that opens that path. The adapter forwards the original datagram bytes and records deliberate drops, forwarded duplicates and actual overtaking of a prior ingress sequence. A deterministic virtual-clock test verifies all three and checks a packet whose jitter puts it ahead of its nominal arrival time. The real adapter uses `perf_counter_ns`. The initial Windows CPython 3.10 diagnostic used `monotonic_ns`, which returned GetTickCount64 with 15.625 ms resolution. The final evidence uses QueryPerformanceCounter with 100 ns resolution in that environment. The fault sequence is deterministic for an identical ingress sequence and timing. Live GameNetworkingSockets retransmission and scheduling may change the input sequence between runs.

The coarse-clock diagnostic at `testlab/runs/reliability-seeded-udp-20261202-004457/8-clients-32-actors-seed-377` exposed extra ownership transfers during the server shutdown drain. All clients received the original notice. Two processed further transfer notifications in the same receive batch and failed the bounded profile trace. The deterministic baseline at `testlab/runs/20261202-004947/shutdown-ownership` uses direct loopback with no emulator. The observer stays connected for 250 ms after the notice, the owner closes immediately, and the observer received exactly four epoch-two transfers after the notice. The regression failed on this behavior and passed after the fix.

The fixed server stops dispatching gameplay messages when shutdown is requested and keeps existing authentication rejection. It still erases the admin session and invokes the existing script quit callback when a connection closes. During the drain, player records stay alive until World teardown so remaining ECS owners still point to valid storage. Disconnect skips the ordinary leave events, actor adoption and gameplay broadcasts in this phase. Ordinary ownership handoff before shutdown is covered separately.

The final profiles used 30 ms base delay per direction, ±15 ms jitter, 4% drop probability, 3% duplicate probability, and 10% probability of adding another 90 ms. All ran for 12 s before releasing the actor cohort. The five runs at `testlab/runs/reliability-seeded-udp-fixed-20261202-005212` passed.

| Clients | Actors | Seed | Datagram drops | Forwarded duplicates | Overtaking | Missing full batches | Worst observer steady p95 (ms) | Handoff p95 (ms) | Whole handoff (ms) |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 2 | 32 | 377 | 19 | 5 | 4 | 11 | 171.755 | 140.097 | 140.130 |
| 4 | 32 | 377 | 29 | 23 | 20 | 21 | 177.258 | 187.155 | 187.189 |
| 8 | 32 | 377 | 69 | 39 | 42 | 62 | 174.245 | 265.842 | 265.932 |
| 8 | 128 | 377 | 114 | 75 | 651 | 114 | 238.653 | 266.404 | 266.573 |
| 8 | 128 | 2049 | 108 | 95 | 659 | 109 | 259.983 | 274.493 | 296.354 |

Observers decoded 2,415 full steady movement batches out of 2,732 possible, with zero decoded duplicates. All 352 actor transfers reached a successor and all 2,144 actor-observer pairs decoded epoch-two movement. The relay recorded zero queue-overflow drops and a peak depth of six datagrams on one direction. From `testlab`, reproduce with `./.venv/Scripts/python.exe scripts/replication_profile.py --clients 8 --actors 128 --seconds 12 --ownership-handoff --fault-seed 2049 --out runs/fault-profile-8x128`. This scope covers a configured fault mix on loopback and one voluntary transfer per actor. Repeated transfers in one long-lived session, regional routing and application in the game remain open.

`xmake build -j 8 SkyrimServerRunner` and `xmake build -P testlab/headless -j 4 everbound_headless` passed. Startup identity `v1.8.4-149-g769435f9`. SHA-256 `59e508cba929365c853c23c3b84f67a08067316b4a9f323f51b7beea23a66046` (server runner), `fad3f581af063ecea325ba6aed090c84b09ffa74cbedfe695efa7699fe589ee8` (server DLL), `d73fd27956eb2f8f7e7a54821ef584fd4f07b8059f3406408f882cece556d354` (headless). The direct fixed run is `testlab/runs/20261202-005148/shutdown-ownership`.

The runner and headless binaries were built before committing the tested sources as `17c477966ee650032239c92dacb36d6a86141cc5`. In the fixed direct run, the first connection ended 35 ms after the notice was sent and the second 233 ms later. Both clients received the notice and the remaining observer decoded zero ownership transfers during that interval. From `testlab`, `./.venv/Scripts/python.exe -m pytest -q tests/test_replication_profile.py tests/test_netsim.py tests/test_protocol_version.py tests/test_movement_order.py tests/test_replication_broadcast.py tests/test_server_smoke.py` returned 30 passes in 84.00 s. The normal-disconnect control `./.venv/Scripts/python.exe -m pytest -q tests/test_inventory_fixtures.py -k snapshot_rejects_previous_epoch_after_owner_disconnect` passed and verified that normal ownership handoff still advances the epoch.

## Independent review of ESLoader exclusion

The remotely published `13661572a910c427c3fd3337c8fd9fb8fb48d98f` was integrated into the isolated branch at `4baffff3`. The commit guards the null collection case in `ESLoader_Tests`. A non-null empty collection still passes those guards.

- `xmake build -j 6 ESLoader_Tests` passed. The executable SHA-256 was `5ed20bcfbf2a129e07b7b5ef5cbaddbfce30d12b5a1495f6da1a34e9c4a6cf43`. Local logs are under `testlab/runs/esloader-disposition-13661572`.
- With no `Data` directory, the full suite returned 1 with eight normal assertion failures. With a comment-only `Data/loadorder.txt`, `ESLoaderTest.BuildRecordCollection` passed because `ESLoader.cpp:47` returns an empty non-null collection while `LoadFiles()` is disabled.
- With the same fixture, `--gtest_filter=ESLoaderTest.GetContainerPersonalChest` showed a zero-sized `m_objects` vector followed by Google Test catching SEH `0xC0000005`, then returned 1. In `ESLoaderTest.cpp:79–81`, `EXPECT_EQ` permits execution to continue into indexing element zero. Change the size assertion to `ASSERT_EQ` before indexing and require `HasAnyRecords()` in the collection test when testing actual loading. Keep the known-fail disposition until the populated record queries work.

The isolated `xmake build -j 8 SkyrimTogetherClient` passed at `4baffff3` with generated BuildInfo `v1.8.4-143-g4baffff3`. The client library SHA-256 is `38e92cdbf73e3c989db0cc23d67cae36ff0763219861530e8d163ee44ebf9a44`. The build verifies the new compile-time assertions. Allocation and Engine Fixes chaining still need runtime evidence.

## Animation cache memory and descriptor ownership

`7e859fcf42264a910683df4178d221af90aa3012` changes `Code/encoding/LatestActionCache.h` and `Code/tests/latest_action_cache.cpp`. Replacing vector and string contents through copy assignment kept the largest allocations ever used by a cached actor until erase or eviction. The baseline regression exercised the actual cache with a counting allocator. A large action followed by an action with three integers retained 27,616 requested heap bytes. The final regression observed 12 bytes after that replacement and zero after `Clear()`. The input had a separate scoped allocator, whose live bytes returned to zero on destruction, and the replacement retained the correct payload and LRU order. See `testlab/runs/latest-action-cache-baseline.log` and `testlab/runs/latest-action-cache-final-verify.log`.

When replacing an action would leave at least 4 KiB of spare buffer capacity and that spare capacity equals or exceeds the new payload, the cache rebuilds the entry using its existing allocator and promotes it under the same mutex. Smaller changes keep buffer reuse. The stock descriptor constructor limits packed flags to 64 and numeric variables to 63, or at most 260 bytes for those table values before names and allocator overhead. Modded descriptors can add variables. The cache keeps the existing 1,024-entry count limit and can hold large legitimate current payloads. The 4 KiB policy limits excessive retention from superseded payloads. The isolated allocator test measures bytes requested and still owned by the cache. Process RSS and allocator page retention require separate measurement.

The MSVC 2026 x64 releasedbg `TPTests` run passed all 125 cases and 49,525 assertions. The focused `[actor.extension]` run passed 3 cases and 29 assertions, as did the separate MSVC AddressSanitizer build of the test and cache. The first ASan link rejected different standard-library vector, string and optional annotations in the prebuilt dependencies. The focused build sets their `_DISABLE_*_ANNOTATION` switches while keeping address instrumentation on the test translation units and the regression's malloc-backed payload allocations. The three bench pairs per thread count used the pinned cache headers with only the mutex type replaced for timing. Each ran 20,000 operations per thread over 1,024 populated entries with 75% stores and 25% reads. With one and four threads, both variants reported 100 ns p95 wait and 100 ns p95 hold for these small same-sized actions, at the observed timer granularity. This probe covers the common path and leaves game-thread contention and cost of large replacements open. Source and logs are in `testlab/runs/latest-action-cache-probes` with `build-probes.cmd` and `run-probes.cmd`.

`565779f94c3a5f435750f81bdbba8c10aed6488f` changes `Code/client/ModCompat/BehaviorVar.cpp`. The old registration allocated a descriptor and a `Builder` without transferring either allocation to an owner. The registry stores the value passed to `Builder` by copy/move, so neither original allocation was released. The replacement builds the same three sorted lookup tables in a scoped descriptor and passes it by move to a scoped builder. The registry still owns the registered value. The client compiled `BehaviorVar.cpp` and rebuilt successfully. Native modded-behavior execution remains to be verified in Skyrim.

Discovery compares loaded numeric FormIDs. `CharacterService::OnActorRemoved` erases the cached FormID, and disconnect clears the cache. A reused numeric ID seen in consecutive discovery passes can leave the old entry visible if no removal is observed. The producer also passes through the original engine action before storing and carries no cache generation. The source scan establishes what fences exist. It leaves actual FormID reuse and concurrent native callbacks unverified in Skyrim.

The final client and test builds were made before committing these tested changes and carried generated identity `v1.8.4-151-ga874fc8f`. SHA-256 `48c0fb6d6f36d4dc227fef56ad0273b54c63b6162d510d2eb506f405b96d9e68` (TPTests), `bfcc19090ab82cc14e4bcced0413f48b8dd98dc5b286e77a3aea524214f51c6a` (client library), and `fb900c48241ab457fdaaaba4cf86680670eb137d68dc4953a0e44773a1e36d3a` (focused ASan executable).

## Server default-heap memory and soak teardown

`0e665a4bb416275b873d35bb3a89ba370d9a30c7` adds `/allocatorstats <sample>` and the TestLab `--allocator-samples` option. The dedicated runner executes console commands on its update thread. The command visits areas of that thread's default mimalloc 2.2.4 heap and sums block count, padded used block bytes, committed area bytes and reserved area bytes. The area-only path reads metadata without visiting blocks or collecting delayed frees, so used totals may include frees the owning heap has yet to process. Other threads' heaps and allocator arenas outside the visited pages require separate coverage. [Pinned mimalloc implementation](https://github.com/microsoft/mimalloc/blob/v2.2.4/src/heap.c)

Calibration with the exact installed mimalloc package showed one 64-byte anchor, then 6,291,520 used bytes after a 6 MiB allocation, then 64 bytes after free. With the same allocator and TiltedCore 0.2.9, a scoped `Buffer(1 << 20)` raised used bytes from 64 to 1,048,640 and returned to 64 at destruction. This establishes the footprint of the type used by the server's thread-local `ScopedSendBuffer`. The server sample itself has no call stacks. Both commands, probe sources and output are in `testlab/runs/allocator-area-calibration`.

Loopback soaks used 0 hold clients, churn modes `valid,inv-origin-converge,dup-assign-dynamic,stale-epoch-events`, and 8 s of quiet recovery. The 2/4/8-client matrix completed 742/742 cycles and returned to zero live ECS entities after every run. The retained ECS slot counts were 2, 4 and 8. Samples took at most 5 µs in these runs.

| Clients | Workload (s) | Successful cycles | Used block bytes, baseline / mid / after | Committed bytes, baseline / mid / after | Peak private (MiB) | Peak RSS (MiB) |
| ---: | ---: | ---: | --- | --- | ---: | ---: |
| 2 | 20 | 35 | 81,760 / 2,137,952 / 2,139,296 | 207,968 / 2,781,776 / 2,781,776 | 72.641 | 18.188 |
| 4 | 40 | 141 | 81,760 / 2,142,368 / 2,140,944 | 207,968 / 2,811,968 / 2,811,968 | 73.828 | 19.504 |
| 8 | 80 | 566 | 81,760 / 2,162,800 / 2,155,224 | 207,968 / 2,818,624 / 2,812,480 | 77.965 | 23.598 |

The after-churn heap totals were close across these three fresh processes. For the 8-client run, 657,256 bytes of committed area space were outside accounted used blocks after churn. The residual used blocks require allocation attribution. The 2,155,224 bytes correspond to roughly 2.06 MiB of accounted blocks on this heap and do not cover the whole process. Raw data is under `testlab/runs/reliability-allocator-areas-20261202-073822`. From `testlab`, reproduce with `./.venv/Scripts/python.exe scripts/server_soak.py --clients 8 --hold-clients 0 --duration 80 --recovery 8 --pause-ms 100 --client-timeout-ms 8000 --churn-modes valid,inv-origin-converge,dup-assign-dynamic,stale-epoch-events --entity-samples --allocator-samples --out runs/heap-8x80`.

The first 2-client focused run at `testlab/runs/20261202-073615/soak-2x15s-stateful` showed a 30.752 s gap between server events and a flat sampled process CPU counter after about 3 s. The replication command arrived late, two churn clients timed out and the hold client left before the shutdown notice. Heap samples took 2–3 µs. The gap started before the midpoint heap sample. The exact configuration passed on retry at `testlab/runs/20261202-073756/soak-2x15s-stateful`. The update-thread stall remains unexplained.

The runner and headless were built with `xmake build -j 8 SkyrimServerRunner` and `xmake build -P testlab/headless -j 4 everbound_headless`. Startup identity `v1.8.4-151-ga874fc8f`. The binaries were built before the allocator commit from the branch incorporating `aa0fe78a`. SHA-256 values are `da1e6d0ebd1be1857b80f2be494969ca609f1bd4232ba4d750793bacc050d0b3` (server DLL), `195a71d977a3def24a8dea82380272dad68093621277bbc98bc9a3e0117c3b79` (runner), and `f3cf0e55bbbff3868255695d561ae57f4d9af748d9851d3f2665edf75a25100e` (headless).

Published `aa0fe78a530702fdaaabc93d1b24629172b11cc1` was incorporated at `2656465c`. A new `ESLoader_Tests` build ran the prior empty-collection chest fixture with `--gtest_catch_exceptions=0`. It exited 1 via the size assertion without an access violation. The known-fail disposition for the unpopulated collection remains. Raw output `testlab/runs/esloader-recheck-aa0fe78a.log`.

## TestLab hold lifetime through server shutdown

`00a268a8` updates the headless hold mode, the soak harness and its regression. The hold timeout covers the workload, each bounded worker join, recovery, enabled console samples and the graceful quit budget. A hold probe closes its connection when it decodes the shutdown notice. Results retain the exit code and distinguish a forced cleanup from a clean exit.

The 8-client run `testlab/runs/20261202-074134/soak-8x20s-mixed` completed 15 churn cycles. Its 25 s hold deadline elapsed during the 26.875 s pre-quit window, so zero of three hold probes received the notice. The regression stubs one 7 s churn cycle while retaining the real server and hold probe. Before the change, `20261202-074447/soak-hold-worker-drain` recorded zero notices. With only the longer timeout, `20261202-074752/soak-hold-worker-drain` recorded the 500 ms notice but a nonzero exit. With both changes, `20261202-075155/soak-hold-worker-drain` recorded the 500 ms notice, exit 0 and no forced cleanup.

The isolated branch fast-forwarded to published `8fd5f5761d4835f7d62e07a67ba1bcde8a7d5702`. The server runner and headless rebuilt. From `testlab/`, `./.venv/Scripts/python.exe -m pytest -q tests/test_server_soak.py tests/test_protocol_version.py tests/test_replication_profile.py -k "soak or shutdown"` returned 0 with 7 passed and 8 deselected in 104.27 s. The normal 2/4/8-client test cases completed 13/42/142 successful churn cycles and all six hold probes received the notice and exited cleanly. The selection also includes the dedicated graceful notice and no-transfer shutdown regressions. Raw output is in `testlab/runs/soak-shutdown-verify.log`.

These builds used the current files with an older generated authentication tag `v1.8.4-158-g0e665a4b`. Local SHA-256 values are `4a9cf0660cc6007a4e09186a3dd0723e5798f2d9baae708662a74b0f7ba69d11` (server DLL), `6d0c16b4e32e41a704043d6636ea1a7c4b10afc6594996fa58912ba2f64dfdc4` (runner) and `a9663a0364625159403e09da73920fbe34fe1fcf224472f75eb0f7e6b73abfdd` (headless). Separately, the first timeout-only 8-client run at `20261202-074654` had seven churn failures with slow server event handling. The passing rerun does not establish the cause of those timeouts or the earlier 30.752 s stall.

## Consecutive ownership handoffs in one session

`f2f97e6f` adds `--handoff-rounds` to the existing replication profile. Each release uses the actor's current ownership epoch and goes through `CharacterService::OnOwnershipTransferRequest`. The headless clients keep their connections and the original actors. Before opening the next round, each client must decode all grants and see movement from every actor it does not own. The oracle checks exact actor and epoch coverage, the releasing player's identity, peer agreement about the successor, and timing from release through first movement. The 2-client case forces ownership to return to the original source on the second transfer. Existing steady-only and single-transfer modes still pass.

From `testlab/`, `./.venv/Scripts/python.exe -m pytest -q tests/test_replication_profile.py` passed 11 tests without exclusions in 41.22 s. The selection includes an oracle check that rejects a release attributed to a former owner, a three-round live test with UDP fault seed 377, and the shutdown regression. Logs under `testlab/runs/20261202-075840/replication-faults` preserve the four actors through epochs 1 through 4.

| Clients | Actors | Rounds | UDP fault seed | Transfers | Observer first movements | Release-to-movement p95 (ms) | Slowest round to resume all observers (ms) |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 2 | 4 | 6 | — | 24 | 24 | 31.674 | 31.693 |
| 4 | 32 | 6 | — | 192 | 576 | 33.812 | 33.898 |
| 8 | 128 | 8 | — | 1,024 | 7,168 | 40.529 | 41.266 |
| 8 | 128 | 8 | 2057 | 1,024 | 7,168 | 372.114 | 436.803 |

All four commands exited 0. The faulted 8-client run recorded 125 dropped datagrams, 80 forwarded duplicates, and 597 overtaking events across both directions. Each round's duration starts at its first release and ends at its last first movement. Raw logs and JSON are in `testlab/runs/repeated-handoff-20261202-075923`. To repeat the heavy case from `testlab/`, run `./.venv/Scripts/python.exe scripts/replication_profile.py --clients 8 --actors 128 --seconds 6 --ownership-handoff --handoff-rounds 8 --fault-seed 2057 --out runs/repeat-8x128`.

The server DLL and runner retained the hashes from the previous section. The headless rebuild used `xmake build -P testlab/headless -j 4 everbound_headless` and had SHA-256 `327875e525fed6f9213d28432bc041a58f688ba73b122ff8eace7a03394e16ca`. The paired artifacts used the older embedded authentication tag `v1.8.4-158-g0e665a4b`. This profile measures the production server and headless decode. Native application and explicit rejection of stale movement after an A–B–A transfer still need dedicated evidence.

### Deferred lock-state recovery boundary

`HookLockChange` in `Code/client/Games/Skyrim/TESObjectREFR.cpp:1155` calls the native operation before emitting the lock event through Runner. Rejected admission therefore leaves a local change that never entered the canonical server path in `Code/server/Services/ObjectService.cpp:247`. The server updates a registered object's absolute lock state and relays it within scope. Pulling an older server value cannot recover a locally committed lock that was never sent. A recovery path for this event needs a producer-side session and stable reference identity, coalescing with ordered publication, and a defined outcome when the reference can no longer be resolved. Coordinate the native producer change before editing the hook.

## Follow-up

1. Audit critical overflow paths in RunnerService. Trigger currently discards its admission result, and QuestService has three unchecked QueueForSession calls. EquipmentDispatch handles rejection by logging it. A generation stamped at admission cannot identify work captured before a disconnect and submitted after the generation advanced. Extend producer-side session identity beyond the equipment wrapper and define operation-specific recovery for critical overflow. Coordinate native and quest-specific changes. Preserve Protagonist Mode.
2. Measure send-result failures and validate raw frame choices if needed for transport changes. Test non-global recipient filters independently of the verified global broadcast path.
3. Attribute dedicated-server allocations and measure snapshot retention. Validate LatestActionCache FormID reuse, callback ordering and contention with actual modded descriptors in an isolated Skyrim session.
4. Continue the network ordering, inventory and object invariants, production regressions, and replication profiles in the objective. Gameplay validation and certification remain open.
