# Agent Development Guide

**Skyrim Together** (codename TiltedEvolution) is a multiplayer mod for Skyrim Special Edition: co-op
questing, combat and exploration for 2-8 players.

- Stack: C++20 / MSVC, xmake 3.x (deps pinned in the root `xmake.lua`, `Libraries/Tilted*` are
  submodules). The UI is Angular (`Code/skyrim_ui`).
- Platforms: the client and launcher are Windows x64 only. The server also runs on Linux (amd64 and arm64),
  so keep server and shared code portable.
- Game versions: SE **1.7.104.0** is the primary Everbound certification target (`kSupportedGameVersions` in `Code/client/main.cpp`).
  The existing 1.6.1170 build configuration is retained (guarded by `#ifdef TP_SKYRIM_1_6_1170`). Engine code and address IDs are
  effectively identical.
- Branches: target `everbound-dev` for Everbound development. Upstream branch conventions apply only to upstream work.
- Logs: `build\windows\x64\<mode>\logs`.

## Architecture

**Client-authoritative, the server mostly relays.** Clients run the simulation. The server keeps a light world
model (players, parties, cells, which actors and objects exist, who owns them) and decides who receives what.
It never simulates Skyrim.

- The party leader effectively hosts the world. Quest progress, weather, time etc. come from the leader and
  are applied on the members' clients.
- Every synced actor or object has one owner client that runs the real AI and physics and streams its state.
  Other clients show a *remote* copy that replays it. Ownership moves when the owner leaves the cell or
  disconnects. Players are always owned by their own client.
- Clients are untrusted for shared-state mutations. Validate authorization, ownership, scope, and input before changing or relaying shared state.

**Engine integration (not an SKSE plugin).** `SkyrimTogether.exe` (`Code/immersive_launcher`) loads
`SkyrimSE.exe` into its own process, with the client (`Code/client`) linked in. `Code/client/main.cpp` loads
the Address Library, checks the game version, installs hooks, then loads SKSE if present so that other SKSE
plugins keep working.

- Resolve game functions and globals through Address Library IDs, never raw addresses.
- Hooks are MinHook detours added with `TP_HOOK` in a static `TiltedPhoques::Initializer` at the bottom of the
  engine file, calling the original through a saved pointer. Copy `Code/client/Games/Skyrim/Actor.cpp`.
- We don't use CommonLibSSE. Engine types are our own reversed headers in `Code/client/Games/Skyrim/**`
  (`Actor`, `TESObjectREFR`, `ExtraData`, `Havok`...), with layouts pinned by `static_assert(offsetof(...))`/
  `sizeof`. Add members and asserts as needed. A local CommonLibSSE checkout is fine as a reference; in its
  `Offsets*.h` the 1.6.x IDs are in the first `#ifdef SKYRIM_SUPPORT_AE` block.
- `GameFiles/Skyrim` holds what ships alongside the binaries: the ESPs, Papyrus scripts, meshes and behavior
  files.

**Data flow.**
1. Upstream: an engine hook or per-frame service poll notices a change. Hooks often run on engine worker
   threads, so queue the work onto the main thread through the runner service. A client service then sends a
   request through the transport service.
2. Server: a service handles the request with the sending player, updates its world model and relays a
   `Notify*` to everyone, players in range or the party, usually excluding the sender.
3. Downstream: a client service subscribed to the `Notify*` applies it to the game. While applying remote
   changes, guard against local hooks echoing them back upstream (existing services show how).

**ECS (`entt`).** Client and server each have a `World` (an `entt::registry` subclass) and an `entt::dispatcher`.

- **Services** (`Code/{client,server}/Services`): long-lived singletons in `World::ctx()` holding feature
  logic. They connect in their constructors (`aDispatcher.sink<T>().connect<&Svc::Fn>(this)`) and keep the
  connections in `entt::scoped_connection` members.
- **Components** (`Code/{client,server}/Components`): plain data. Data that belongs to an actor or object
  goes in a component on its entity. Use a service-side map keyed by form ID only if there's no other
  option. On the client, `FormIdComponent` links an entity to its form and `LocalComponent`/`RemoteComponent`
  mark the owner side.
- **Systems** (`Code/client/Systems`): near-stateless helpers over components (interpolation, animation...).
- **Events** (`Code/{client,server}/Events`): small structs passed through the dispatcher.

## Network protocol

- Transport is `Libraries/TiltedConnect` (Valve GameNetworkingSockets). All messages live in `Code/encoding`
  (`SkyrimEncoding`), shared by client and server. New messages follow the existing ones' naming, structure
  and registration.
- Reuse payload types from `Code/encoding/Structs`: `GameId` (`ModId` + `BaseId`, **never raw runtime form
  IDs**), `Vector3_NetQuantize`, `Rotator2_NetQuantize`.
- The server enforces build identity and negotiates protocol versions and capabilities. Preserve explicitly supported legacy behavior, validate wire changes on both sides, and version new contracts.
- Watch bandwidth. Sends are reliable by default; send high-rate, loss-tolerant data (movement) unreliably.

## Building

From the repo root (VS 2022 developer shell or PowerShell with MSVC):

```sh
xmake f -m releasedbg -y                 # configure (debug | releasedbg | release); first run fetches deps
xmake -y                                 # build everything
xmake build SkyrimTogetherClient         # one target; also SkyrimImmersiveLauncher, SkyrimTogetherServer
xmake build TPTests && xmake run TPTests # main unit tests (Catch2)
xmake project -k vsxmake                 # regenerate the VS solution; rerun after adding/removing files
```

- The solution is `vsxmake2022/<repo dir>.sln`. Most contributors build and debug from it; agents don't need it.
- UI: `cd Code/skyrim_ui && pnpm install && pnpm deploy:production`. `xmake install -o distrib` gathers
  binaries.
- Main targets:
  - `SkyrimImmersiveLauncher` → `SkyrimTogether.exe`, with the `SkyrimTogetherClient` static lib linked in
  - `SkyrimTogetherServer` → `STServer.dll`, run by `SkyrimServerRunner` → `SkyrimTogetherServer.exe`
  - `ImmersiveElf` → `EarlyLoad.dll` (launcher early loader), `TPProcess` (UI overlay helper process)
  - Shared static libs: `SkyrimEncoding`, `CommonLib`, `BaseLib`
  - Tests: `TPTests`, plus `Console_Tests`, `ESLoader_Tests` and `Resources_Tests` for the component libs
    in `Code/components`

## Testing

- **Most gameplay features can only be verified by hand:** run a local server plus two or more game clients
  on one machine and exercise the feature from both sides. Say plainly when a change still needs an
  in-game test. Compiling is not proof that it works.
- Add deterministic, engine-independent regressions where they protect a confirmed contract. Automated tests for the active Everbound scope are authorized. Use isolated profiles and disposable saves for runtime tests.

## Reverse engineering

- Verify native contracts before invasive changes. Use available MCPs, Ghidra headless, existing scripts, or disassembly. If evidence is incomplete, defer the invasive change and continue independent work.
- For changes that depend on engine behavior, the PR body must list what was verified (IDA/Ghidra evidence)
  and what remains assumed; cite the actual evidence, including offline binary analysis where applicable.
- Check the Skyrim SE 1.7.104.0 binary first for Everbound certification. Label evidence for other runtimes separately.
- Map Address Library IDs to IDB addresses and back with `python Tools/Scripts/addrlib.py <decimal id | IDB address>...`
  (1.6.1170 by default, `-v 1.7.104` for another version; usage at the top of the script).
- `Tools/Scripts` has other helpers for addresses, RTTI dumps and IDB matching.

## Conventions

- **Match the surrounding style.** Hungarian-style prefixes where the file uses them: `a` arguments, `c` const,
  `p` pointers, combined as needed (`acEvent`, `apActor`). No `r` prefix for references.
- Members use `m_` (plain-data structs use bare `PascalCase` fields). Statics use `s_`, globals `g_`; hook originals are
  `Real<Name>`, constants `k<Name>`. Types and functions are `PascalCase`, and most functions are `noexcept`.
  Reversed engine types keep the game's names (`hCaster`, `slotType`).
- No exceptions and no throwing STL calls. No `auto` for primitive types.
- Use `TiltedPhoques` containers (`String`, `Vector`, `UniquePtr`...) where the surrounding code does. Log
  with `spdlog`.
- Gate debug-only UI and behavior with `IS_MASTER` / `DEBUG`. Mod compatibility shims live in
  `Code/client/ModCompat`.
- Commits: short imperative title describing the user-visible effect ("Fix X when Y", "Stop X doing Y"), and
  a short body explaining why.

## Independent engineering review

- Use the independent, read-only `everbound-code-critic` reviewer for the initial project audit and every implementation batch. The principal engineer is the sole implementation writer. Run the critic in a separate context whenever supported and give it the exact source diff, native evidence and test logs.
- Use [the engineering review protocol](docs-everbound/ENGINEERING-REVIEW.md) for review domains, evidence-based findings, severity and one verdict per scope. Hold unapproved scopes from integration and publication. Resolve blocking findings, rerun affected verification and obtain independent re-review of the actual corrective diff. Escalate material disagreements or missing evidence.
- Record and verify each verdict, corrective commit, regression and remaining blocker in the Obsidian engineering review ledger linked from the canonical execution ledger. Compilation, offline validation, critic approval, runtime validation and certification each require their own evidence. Preserve all milestone approvals.

## Everbound development continuity

- Integrate focused changes into everbound-dev. Preserve unrelated local edits and review explicit staged paths before every commit.
- Keep Protagonist Mode supported, including legitimate guest exploration, combat, commerce, and ordinary dialogue. Keep narrative authority separate from actor simulation ownership.
- Use the project checkpoint in the Obsidian vault under 06-Projetos/Skyrim-EverBound/docs and consult docs-everbound/GATE-ENGINE-0.2-REVISAO.md and docs-everbound/PENDENTE-INGAME.md for current acceptance evidence.
- Run TestLab from testlab/ using its virtual environment and pytest configuration, or point pytest directly at testlab/tests. The reports directory can contain third-party test suites.
- Use isolated profiles and disposable saves for gameplay. Record build identities and distinguish offline checks from runtime certification. Advance to v0.3 only after the Engine Integration gate passes and the maintainer explicitly approves.
- CommonLibSSE adoption was declined in ADR-0011. Reopen only with new evidence and explicit approval.
- Keep the canonical Obsidian engineering ledger current and record tested source identities, authorized Git commits, evidence, and blockers.
