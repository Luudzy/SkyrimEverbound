# Upstream reliability campaign handoff

- **Status** Issue triage and #368 ready for review. Runtime and correction gates remain open.
- **Engineering worktree** `D:/tmp/everbound-codex-reliability`
- **Review branch** `agent/codex-reliability`
- **Everbound base** `facd74cef25ab3c4ecc1e428b00578ba7dc97fc9`
- **Pinned upstream** `v1.8.4` / `54b3a858e228dc8807ed65bc3f9ac3c3f81b610d`
- **Upstream comparison** `upstream/dev` at `13ff0b5a` on 2026-12-02

## Catalog and evidence

GitHub REST pagination returned 428 issues through #952. There were 355 closed issues (287 completed, 66 not planned, two duplicates) and 73 open issues, five of which had been reopened. The focused set below contains all 31 requested issues. GitHub GraphQL timelines distinguish reference commits from actual closers. Closure labels alone establish the issue state. [TiltedEvolution issues](https://github.com/tiltedphoques/TiltedEvolution/issues?q=is%3Aissue)

Evidence under `testlab/reports/upstream-reliability/`:

| File | SHA-256 |
| --- | --- |
| `tiltedevolution-issues.jsonl` | `cc4d38b54465ce18fb07a4feca8acab1518ac147ffa5a2c795521f33a221971e` |
| `prioritized-timelines.json` | `b5836442c2bc0029cdf2f1f1791fd361acab13183abffb410d2b5e0e5222939f` |

The full-catalog title screen surfaced 13 memory/performance, 27 inventory, 20 replication, and 20 startup candidates. These counts overlap. Adjacent reports include #870 (Proton/domain performance), #593 (quest item pickup feature), #414 (container synchronization), #395 (shared junk/dropped items feature), and #71 (remote light effects). The second pass below reviewed additional open matches.

A second screen applied higher-specificity patterns to each title and body after removing HTML template comments. `full-catalog-screen.json` records every issue ID and its matches (SHA-256 `2370ee23fa8dae5157b71cb1a3dc863264c94491eb8ff00f405c264a30bb43e1`). It flagged 15 memory, 44 inventory, 28 replication and three startup candidates. Those narrower matches complement the title pass. The additional open reports received this source/gate disposition:

- #810, remote NPC weapon draw after leader changes cell. Compare the upstream sequence with the current A–B–A server fixture and the recent native weapon visibility patch `a7d5b0a7`. A passing relay does not certify the actor's AI and weapon state after transfer. Neon review.
- #835, stuck remote imagespace effect, and #71, lingering light spell effect. Treat as native effect lifetime and removal scenarios. Capture the active effect and both clients before editing.
- #792, follower state after disconnect. Requires two isolated saves and a reference/AI transition trace. Neon review.
- #435, crafted potion exchange. Needs the exact item metadata and interaction route before selecting a conservation fixture. #414 lacks a specific supported container and a reproducible action.
- #593, #395 and #325 are requested features. Preserve their existing quest item, world container and trade boundaries.
- #870 uses a Proton client and a domain-name topology distinct from the supported Windows client gate.

Baseline ancestry is checked with `git merge-base --is-ancestor <commit> v1.8.4`; a nonzero result is interpreted only after verifying the Git object exists. For submodules, verify both the parent's pinned gitlink and the submodule's commit ancestry. Post-baseline references are called out in the table.

## Prioritized dispositions

| Issue | Upstream disposition | v1.8.4 and Everbound evidence | Regression or integration dependency |
| --- | --- | --- | --- |
| [#940](https://github.com/tiltedphoques/TiltedEvolution/issues/940#issuecomment-6858832454) | Closed, completed. Maintainer confirmed the TiltedUI patch in dev for 1.8.5. | Pinned `0bec46b1`; merged `TiltedUI#20` (`c7789de2`) and parent gitlink update `ed46728c` are absent. `869aa9ea` is a separate referenced redraw patch. | Obtain a paired 1.7.104.0 PresentMon trace with overlay closed, F2, debug HUD, and party combat under equal workloads. |
| [#105](https://github.com/tiltedphoques/TiltedEvolution/issues/105) | Closed, completed. No public diagnostic or closer commit. | mimalloc 2.2.4 (`187d9ede`) is present. Attribution to this fragmenting crash is unverified. | Use churn measurements and allocator used/committed data separately. Engine-side classification depends on a matching trace. |
| [#77](https://github.com/tiltedphoques/TiltedEvolution/issues/77) | Closed, completed. Report explicitly lacked reliable steps. | No identified fix. | Reopening requires a trace for the reported cell-dependent freeze. Keep it distinct from the observed server-only stall. |
| [#242](https://github.com/tiltedphoques/TiltedEvolution/issues/242#issuecomment-3411424296) | Closed, completed. Maintainers identified the reported AppData files as Windows dumps and reported a fix in 1.7. | Recursive in-process dumping guard `5c68b91a` is present. The Windows mechanism is external to the server and launcher dump policy. | Measure process-owned diagnostics separately from WER. Preserve the user's dump folders and system settings. |
| [#538](https://github.com/tiltedphoques/TiltedEvolution/issues/538) | Closed, completed. Source history identifies the crash-flush changes. | `58e4ffab` (#539) and synchronous shutdown/flush `17731bf5` (#857) are both present. | Retain the baseline fix. Runtime durability after an actual process crash remains distinct from source ancestry. |
| [#148](https://github.com/tiltedphoques/TiltedEvolution/issues/148) | Open. Worker allegedly survives abnormal parent exit. | No closing change. Requires the exact CEF worker build and abnormal-exit observation. | Place parent/worker process lifetimes in the trace for an isolated launcher run. |
| [#66](https://github.com/tiltedphoques/TiltedEvolution/issues/66#issuecomment-3411636211) | Closed, completed. Maintainer called the report stale and the fix probable. | D3D11 renderer/device initialization patch `5c4d52e6` is present. The original OnPaint failure remains unattributed. | Collect a symbolized OnPaint/device-loss report before proposing a patch. |
| [#700](https://github.com/tiltedphoques/TiltedEvolution/issues/700) | Closed, completed by merged #893. | `59669245` is present in the tag and the reliability base. | Retest distinct jail containers after normal scope and reconnect. Any native detection change belongs with Neon. |
| [#285](https://github.com/tiltedphoques/TiltedEvolution/issues/285#issuecomment-1184192728) | Closed, completed. Maintainer identified 1.1 as fixed. | The matching empty-chest fix `71651c83` is present in v1.8.4. Current guest chest recovery awaits in-game validation. | Run Diplomatic Immunity with separate host/guest inventory accounting. Neon owns Papyrus/native application. |
| [#787](https://github.com/tiltedphoques/TiltedEvolution/issues/787#issuecomment-3424363488) | Closed, completed following a log request and a failed reproduction. Community workaround is recorded. | No linked fix. Current inventory native guards alone do not establish the reported menu behavior. | Capture the follower form, menu state, build, and stack in a disposable profile. |
| [#409](https://github.com/tiltedphoques/TiltedEvolution/issues/409#issuecomment-1220556511) | Closed, completed. Maintainer linked repeated loot to killmove/death handling and stated it was fixed. | `575727dd` and `1c9d5f6b` cover related death-loot paths in the base. Runtime parity for the specific killmove scenario remains open. | Keep one canonical death/loot generation per actor across repeat damage. Neon owns native execution. |
| [#365](https://github.com/tiltedphoques/TiltedEvolution/issues/365#issuecomment-1188779726) | Closed, completed after the maintainer asked for the issue template. | Custom enchantment sync commits `0bc2e1b7` and `8a37d7b9` are present. The report lacks a validated fixture. | Verify enchanted stack metadata survives transfer and reconnect before changing the native hook. |
| [#363](https://github.com/tiltedphoques/TiltedEvolution/issues/363#issuecomment-1193170512) | Closed, completed. Maintainer redirected to #387, Prevent consumable sync. | `227c9a95` is present in v1.8.4. The pinned EquipManager filters consumables from equipment sync, including the later queued-equip guard `e27bb373`. | Three-client use-once regression belongs on the actual equip/consumption path. |
| [#233](https://github.com/tiltedphoques/TiltedEvolution/issues/233) | Closed, completed. Reports corroborated repeat loot on already dead actors. | Infinite-loot/death-loot changes `575727dd`, `1c9d5f6b` are present. Exact issue closer had no commit. | Treat as a regional reproduction of the death/loot invariant alongside #409. |
| [#274](https://github.com/tiltedphoques/TiltedEvolution/issues/274#issuecomment-1182544157) | Closed as not planned. Maintainer pointed to documented inventory behavior. | No fix attributed to this closure. | Use conservation on committed transactions. Record player-owned state separately from shared objects and corpses. |
| [#548](https://github.com/tiltedphoques/TiltedEvolution/issues/548#issuecomment-1416797148) | Open. Maintainer identified one-sided projectile pickup as a known physics issue. | No merged fix identified for the reported pickup behavior. | Neon owns native projectile identity. Record server ownership and inventory deltas after the native replay is reproducible. |
| [#74](https://github.com/tiltedphoques/TiltedEvolution/issues/74) | Closed, completed. No public closing explanation. | Exact ExtraDataList lifetime patch unresolved. | Run a native lifetime trace of AddObjectToContainer with an exact form and stack, under Neon. |
| [#100](https://github.com/tiltedphoques/TiltedEvolution/issues/100#issuecomment-1086588788) | Closed, completed. Maintainer supplied the last-arrow trigger. | `092a14f2` addresses a baseline unequip crash. Exact recursion disposition still requires call-path proof. | Confirm exclusion/re-entry in an isolated native last-arrow run. |
| [#212](https://github.com/tiltedphoques/TiltedEvolution/issues/212#issuecomment-2121166297) | Closed, completed. Maintainer expected 1.6.5 to have resolved it. | Exact fix unlinked. v1.8.4 has inventory capture and relay code. | Use actor assignment with populated, empty, and delayed snapshots. Compare against current conservation checks. |
| [#343](https://github.com/tiltedphoques/TiltedEvolution/issues/343#issuecomment-1186300277) | Closed, completed. Maintainer requested the template. | The matching book-activation filter landed as `69fcaece` / #594 (`3c9a7f51`) and is present. | Retain the filter. Reading and explicitly taking a book should be tested as distinct engine actions. |
| [#214](https://github.com/tiltedphoques/TiltedEvolution/issues/214) | Open. Report describes simultaneous local and remote components during follower travel. | Server authority grants `1f488f6f` are present; Everbound adds epoch fencing and churn coverage. | Run production ownership/reconnect suites. Local ECS exclusivity and follower travel require the in-engine trace. |
| [#64](https://github.com/tiltedphoques/TiltedEvolution/issues/64#issuecomment-1065912188) | Closed, completed. Maintainer points to `1f1b605`. | `1f1b6055` and subsequent WaitingFor3D fix `ef580ac3` are present. | Preserve under delayed 3D and re-entry. Application still needs Skyrim. |
| [#610](https://github.com/tiltedphoques/TiltedEvolution/issues/610) | Open. Report concerns visibility after cell load. | No identified fix for the supplied sequence. | Measure server delivery under cell change; validate game-side visibility independently. |
| [#215](https://github.com/tiltedphoques/TiltedEvolution/issues/215) | Open. Report concerns disappearing actors. | No identified closing change or stable reproduction. | Collect actor identity, owner, range, and both client observations before attribution. |
| [#230](https://github.com/tiltedphoques/TiltedEvolution/issues/230#issuecomment-1180024489) | Open. Maintainers raised unsupported objects and in-game logic. | No general fix identified. Eligibility and registered object scope are distinct checks. | Exercise registered objects in production handlers and report excluded objects separately. |
| [#180](https://github.com/tiltedphoques/TiltedEvolution/issues/180) | Open. Report provides no reproducible drift sample. | No linked fix. | Trace party clock authority, snapshot delivery, and in-game interpolation at controlled times. |
| [#368](https://github.com/tiltedphoques/TiltedEvolution/issues/368) | Open. Issue references external contributor commits `51f129ab` and `5877b88c`. | Those commits are absent. Existing Everbound server expiry, ID keys, and consumed invitations overlap substantially. The UI still sets a permanent flag. | Reproduced and repaired the outgoing UI retry in `653466c3`. Full server invitation lifecycle and a two-client in-game run remain separate. |
| [#952](https://github.com/tiltedphoques/TiltedEvolution/issues/952) | Open. Kubuntu 26.04 report uses upstream 1.8.4 and points to the GameNetworkingSockets OpenSSL signing assertion. | The issue documents failure on the pinned version. Local Windows build cannot certify the reported Linux configuration. | Requires a supported Linux runner and the reported OpenSSL/transport dependency trace. WSL is uninstalled and Docker CLI is unavailable. |
| [#922](https://github.com/tiltedphoques/TiltedEvolution/issues/922) | Open. Report cites 1.6.1170, SKSE 2.2.6, and a downstream 1.8.5 build with name resolution through an added DLL directory. | v1.8.4 differs from the reported downstream build. Current loader still adds user search directories in PathRerouting and SteamLoader. | Validate actual dependency resolution on the supported 1.7.104.0 loader before changing search policy. |
| [#468](https://github.com/tiltedphoques/TiltedEvolution/issues/468#issuecomment-1257064183) | Open. Historical DNS/connection-drop report. | No linked fix or current reproduction. The claimed DNS effect co-occurs with server discovery and LAN topology. | Vary local name resolution and direct-IP connectivity independently. Avoid modifying host DNS settings. |
| [#531](https://github.com/tiltedphoques/TiltedEvolution/issues/531) | Open. Follow-up to #468 with on-LAN packet receipt loss. | No linked fix. Headless loopback fault tests do not reproduce the reported two-PC setup. | Require two protected test peers and independent transport/announcement traces. |

## Reproductions and execution

The paired Windows x64 server and headless test binaries were rebuilt from `facd74ce`, using:

```powershell
xmake f -c -m releasedbg --skyrim_version=latest --vs_toolset=14.44 -y
xmake build -j 8 SkyrimServerRunner
xmake build -P testlab/headless -j 4 everbound_headless
```

`verify_build_identity.py` reported `CONSISTENT` and one embedded tag, `v1.8.4-177-gfacd74ce`, across the runner, DLL and headless client. Exact binary digests and submodule pins are in `baseline-identity.txt`.

The first production inventory check was run from `testlab/`:

```powershell
.\.venv\Scripts\python.exe -m pytest -q -rx tests/test_inventory_fixtures.py -k "origin_inventory_correction_survives or originat or snapshot_rejects"
```

Result: two passed, nine deselected, one expected failure. Both clamped mutations committed and the shared snapshot budget dropped the second correction. The protocol change requires an ordering boundary for locally captured operations before a delayed full snapshot can safely overwrite inventory. Client-native application and producer capture belong in the Neon split.

The progressive baseline runs use the existing `server_soak.py` against the production dedicated server and headless clients, with ECS and default mimalloc heap observations. Runs and warmup-adjusted slopes are recorded below as they complete.

### Progressively longer server soaks

From `testlab/`, run each row with its client count, hold count and duration:

```powershell
.\.venv\Scripts\python.exe scripts/server_soak.py --clients 8 --hold-clients 2 --duration 300 --interval 1 --recovery 12 --entity-samples --allocator-samples --out reports/upstream-reliability/soak-8c-300s
```

All three runs used `v1.8.4-177-gfacd74ce`. Runner SHA-256: `6f2eb3c49a441690912fad20b1faad9ea32da967f512cc8fd5de9557c09faf4f`. DLL: `217a0d060728d8efbf85f0a8faceee0f70c43648227a58d6f313559440483d77`. Headless: `3dd7cdf908e7164082a2398b10e85f9a6361301bf76f5c8cb16a461d0efba75c`.

Slopes are ordinary least squares in MiB/minute using `workload` samples from `soak_result.json`. Warmup was `max(5, min(30, 0.2 × duration_s))` seconds after the first workload sample. Recovery and shutdown samples are excluded.

| Workload | Warmup / samples | Reconnects | RSS slope | Private slope | Live ECS after churn | Default heap used after churn |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| 2 clients, 1 held, 30s | 6s / 24 | 40/40 | +1.8754 | +0.7773 | 0 | 1,146,936 B |
| 4 clients, 2 held, 120s | 24s / 96 | 320/320 | +1.3927 | +1.3665 | 0 | 1,163,984 B |
| 8 clients, 2 held, 300s | 30s / 268 | 1,712/1,727 | +2.6122 | +2.3906 | 0 | 1,172,480 B |

The 300s run failed on 15 client timeouts and the two missing workload console observations. Baseline and post-churn diagnostics succeeded and graceful quit returned 0. Private memory fell to 59.984 MiB at the last workload sample after starting the fitted interval at 75.297 MiB. The default heap had 1,429,568 B committed after churn, including 257,088 B outside used blocks. Its scope is the update thread's default mimalloc heap. Peak RSS and a positive fitted slope alone leave process-wide leak attribution unresolved.

The resource sampler stayed within 1.045s between samples. The server's own log contains 6.499s between consecutive authentication log statements on the same server thread, at `GameServer.cpp:1088–1089`, and a separate 10.615s gap between disconnect messages under churn. The runner uses synchronous rotating-file and Windows console sinks. This narrows the next comparison to sink latency or scheduling around the two contiguous log calls. The existing trace cannot attribute the wait to either. The recovery interval is intentionally idle and its 12.122s log gap is excluded. The game and overlay were absent from this workload. The external discovery HTTP request runs on a separate future and can still be attempted when the server is unlisted, so private registration behavior needs a separate network control before any fix to #468 or #531.

The 8-client 120s diagnostic repeated the failure at the same binary identity. It completed 648/660 reconnects with 12 timeouts, observed 0 live ECS entities after churn, and quit with code 0. The fitted 98 post-warmup samples gave +2.7109 MiB/min RSS and +3.0070 MiB/min private bytes. The recovered default heap used 1,157,568 B. The largest production main-thread log gap was 16.458s during active authentication. WPR could not enable the profiling policy on this workstation, so this repeat used the same resource and log observations. Logs: `soak-8c-120s-repeat/soak_result.json`, `stall-etw.log`.

### Party invitation retry (#368)

Commit `653466c35b3f188296c92c3ab3ebe44c83f4851e` adapts the outgoing cooldown proposed in upstream `51f129ab`. The existing server path already keys invitations by player ID, checks expiry during acceptance, and consumes accepted invitations. The observed defect was an outgoing UI flag that survived an unanswered request indefinitely. The patch uses a three-second per-recipient cooldown, clears timers on lifecycle exits, and preserves the server protocol and game engine code. [Upstream proposal](https://github.com/tiltedphoques/TiltedEvolution/commit/51f129ab936394b10f135a7fbede25bf2fb3887d)

The regression launched the production Angular overlay with its existing mock CEF bridge. On the old service it sent once, then timed out waiting seven seconds for the button to re-enable. On the new code it observed both bridge calls for the same recipient. All three Group specs passed in 13.3s, including invite/kick and launch/leave. The older Invite & Kick selector addressed a fourth player-list cell that the current HTML no longer contains. The patch points it at the actual invite button.

From `Code/skyrim_ui/`, use Node 20.20.2, pnpm 9.15.9 with `--frozen-lockfile`, and Playwright 1.35.1. The installed Angular e2e builder could not resolve its `@snuggery/snuggery` peer. The recorded run invoked the installed Playwright CLI directly:

```powershell
npm exec --yes --package=node@20.20.2 -- node node_modules/.pnpm/@playwright+test@1.35.1/node_modules/@playwright/test/cli.js test --config playwright/results/upstream-reliability.config.ts --workers 1 --grep Group --output out/upstream-reliability-results
```

The local ESM config in the ignored `playwright/results/` directory uses `testDir: ../specs`, headless Chromium, and a web server command `node ./node_modules/@angular/cli/bin/ng.js serve --configuration=browser --host 127.0.0.1 --port 4268` from the UI root, with `baseURL` and health URL `http://127.0.0.1:4268`. The downloaded browser directory is selected via `PLAYWRIGHT_BROWSERS_PATH`. Logs: `party-invite-before-esm.log`, `party-invite-after-selectors.log`.

### Production state and replication regression suite

From `testlab/` on the same paired binaries:

```powershell
.\.venv\Scripts\python.exe -m pytest -q -rx tests/test_inventory_fixtures.py tests/test_health_broadcast.py tests/test_object_service.py tests/test_movement_order.py tests/test_protagonist_mode.py tests/test_quest_entity_registry.py
```

43 passed and one expected failure in 292.21s. Covered existing conservation, duplicate operations, ownership epochs, concurrent loot, stale snapshots after disconnect, registered object scope, movement after ownership churn, and narrative scope. `production-regressions.log` records the exact xfail. Causal correction still needs both a bounded server retry and a client ordering contract for pending local work. A server-only retry of the old snapshot shape can overwrite local actions that the server has yet to process.

### Logging control and seeded UDP

Two sequential 90s controls held the same eight connections, two held clients, five-second authentication deadline and 12s recovery. The control ran `server_soak.run_soak` with its optional console samples disabled in both arms. A TestLab-only subclass supplied `[general] sLogLevel=info` or `warn` when staging each run's INI. The binaries matched the earlier soaks. The `info` arm had 726 authentication records and the `warn` arm had zero, confirming that the treatment took effect.

| Log level | Reconnects | Warmup / samples | RSS slope | Private slope | Quit |
| --- | --- | --- | ---: | ---: | ---: |
| info | 724/724 | 18s / 73 | +4.0532 | -16.8448 | 0 |
| warn | 723/723 | 18s / 73 | +4.0466 | +4.0232 | 0 |

Both arms passed. The intermittent stall did not occur in either control, so the comparison leaves logging causality unresolved. It also used a shorter workload and omitted the mid-run console samples, which prevents comparison with the failing 120s and 300s runs as a single-variable experiment. Control code and outputs: `logging-control.py`, `logging-control.log`, `soak-8c-90s-log-info/`, `soak-8c-90s-log-warn/`.

The seeded UDP cases exercised one and multiple ownership handoffs on the same paired binaries under dropped, duplicated, and reordered datagrams. From `testlab/`, `.venv/Scripts/python.exe -m pytest -q tests/test_replication_profile.py -k seeded_datagram_faults` passed both selected tests in 33.19s. Output: `seeded-udp-regressions.log`.

### Additional source boundaries

- #940. The pinned `OverlayService.cpp` runs debug publication every 1,000 ms and party publication every 500 ms. Pinned TiltedUI's `OnPaint` maps a D3D11 texture. The CPU/IO evidence from the headless server cannot establish GPU frame-time behavior. The local diagnostic machine denied WPR with `0xc5585011` while enabling the system performance policy. A paired Skyrim/CEF trace with ETW permissions is the integration gate for applying the post-baseline upstream renderer patch.
- #148. The pinned `OverlayProc.cpp` contains an unused `ExitCheck` for the parent process. Its thread launch is commented out. The abnormal-exit fixture needs the production launcher plus its CEF worker, with an isolated executable and disposable game profile. Test both valid parent departure and worker termination during normal shutdown.
- #952. The fork's Linux CI builds Ubuntu 24.04 amd64 and arm64. The report requires a Kubuntu 26.04 OpenSSL/GNS run and an actual client handshake. Build-only CI cannot qualify the reported assertion.

### Causal inventory recovery acceptance

- A correction must identify the originating session, binding, epoch and last mutation it accounts for. A bounded retry may coalesce newer work only while those identities remain current.
- Exercise two clamped targets in one budget window and a second local mutation on the same target before the first correction arrives. The first case is already an xfail. The second needs a regression at the client apply boundary.
- Check delayed delivery after rebind and after reconnect. Preserve authorized remote loot, nonnegative counts, metadata and the player's own inventory boundary.
- Server scheduling and negotiated wire changes can proceed once the client producer and application ownership is agreed with Neon. Queue semantics and native application must be reviewed together.

## Coordination and integration

Engine-native work to route to Neon: jail/Papyrus stash behavior, follower menus and ExtraData lifetime, repeated death loot, final-ammo unequip, projectile recovery, 3D/visibility and local ECS transitions. The review lane is catalog evidence, production-path regressions, server/network state and overlay JavaScript. Current native fixes through `facd74ce` are already inherited.

Maestri reports that this terminal lacks `MAESTRI_PIPE`. No Neon target was returned from accessible conversation listings. Direct acknowledgment is pending. Integration handoff is review-only; the worktree stays on `agent/codex-reliability`.
