<a id="top"></a>

<p align="center">
  <img src="branding/everbound-banner.jpg" alt="Two travelers looking out over a snow-covered mountain valley" width="1120" />
</p>

<h1 align="center">Skyrim Everbound</h1>

<p align="center">
  <a href="https://github.com/Luudzy/SkyrimEverbound/actions/workflows/windows.yml"><img alt="Windows Build" src="https://github.com/Luudzy/SkyrimEverbound/actions/workflows/windows.yml/badge.svg?branch=everbound-dev" height="20" /></a>
  <a href="https://github.com/Luudzy/SkyrimEverbound/actions/workflows/linux.yml"><img alt="Linux Server Build" src="https://github.com/Luudzy/SkyrimEverbound/actions/workflows/linux.yml/badge.svg?branch=everbound-dev" height="20" /></a>
  <a href="docs-everbound/EVERBOUND-V1-FINALIZATION-MATRIX.md"><img alt="Status: v1.0 Finalization" src="https://img.shields.io/badge/Status-v1.0%20Finalization-765d3d?style=flat-square" height="20" /></a>
  <a href="docs/COMPATIBILITY.md"><img alt="Skyrim SE 1.7.104.0" src="https://img.shields.io/badge/Skyrim%20SE-1.7.104.0-354b60?style=flat-square" height="20" /></a>
  <a href="docs/COMPATIBILITY.md"><img alt="Platforms" src="https://img.shields.io/badge/Platform-Win%20x64%20%7C%20Linux%20Server-25374a?style=flat-square" height="20" /></a>
  <a href="LICENSE"><img alt="GPL-3.0-or-later" src="https://img.shields.io/badge/License-GPL--3.0--or--later-354b60?style=flat-square" height="20" /></a>
</p>

<p align="center">
  <b>Reliability-first campaign co-op for Skyrim Special Edition</b><br />
  <sub>An independent fork of Skyrim Together Reborn built to keep quests, NPCs, combat, corpses, and inventories coherent across long multiplayer sessions — engineered with native 1.7.104.0 verification, ownership epochs, and mandatory Protagonist Mode.</sub>
</p>

<p align="center">
  <a href="README.pt-BR.md"><b>Português (Brasil)</b></a> ·
  <a href="#-quick-start">Quick Start</a> ·
  <a href="#-architecture--sync-model">Architecture</a> ·
  <a href="#-server-configuration">Configuration</a> ·
  <a href="#-building-from-source">Build</a> ·
  <a href="#-testing--native-validation">Testing</a> ·
  <a href="#-faq">FAQ</a> ·
  <a href="ROADMAP.md">Roadmap</a>
</p>

<br />

* **Protagonist-First Co-op**: Mandatory server-enforced Protagonist Mode keeps shared quest progression clean under the party leader while companions explore, fight, loot, and trade freely.
* **Authoritative Combat & Corpses**: Owner-authoritative death application, deferred 3D-safe kills, and Havok ragdoll corpse convergence keep dead enemies grounded, visual, and lootable at the exact same spot for every player.
* **Causal Identity & Inventory**: Revisioned causal inventory tracking, strict temporary-actor identity (`NativeInstanceId`), and ownership epochs eliminate stale actions, invisible players after spawn loss, and ghost state drift.
* **Proven Inside Live Skyrim 1.7.104.0**: Every release milestone is gated by C++ unit tests (`TPTests`), headless loopback/soak suites (`TestLab`), independent engineering review, and automated two-client live Skyrim verification (`ENVL`).

<br />

<details>
<summary>📖 <strong>Table of Contents</strong></summary>
<br />

* [➤ Current Status](#-current-status)
* [➤ What Makes Everbound Different](#-what-makes-everbound-different)
* [➤ Quick Start](#-quick-start)
  * [Prerequisites](#prerequisites)
  * [1. Install Client & Server](#1-install-client--server)
  * [2. Configure & Start the Dedicated Server](#2-configure--start-the-dedicated-server)
  * [3. Launch & Connect](#3-launch--connect)
* [➤ Architecture & Sync Model](#-architecture--sync-model)
* [➤ Server Configuration](#-server-configuration)
* [➤ Building from Source](#-building-from-source)
  * [Build Targets](#build-targets)
* [➤ Testing & Native Validation](#-testing--native-validation)
* [➤ Compatibility & Known Limitations](#-compatibility--known-limitations)
* [➤ Documentation Hub](#-documentation-hub)
* [➤ FAQ](#-faq)
* [➤ Contributing & Governance](#-contributing--governance)
* [➤ Attribution & License](#-attribution--license)

</details>

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-current-status)

## ➤ Current Status

> [!NOTE]
> **Active Milestone · Everbound v1.0 Finalization**
>
> Core reliability batches (ownership epochs, temporary-actor identity recovery, authoritative combat & dead ragdoll corpse convergence, mandatory Protagonist Mode, bounded faction batches, and graceful shutdown) are integrated on `everbound-dev` and verified live in two-client Skyrim SE **1.7.104.0** sessions (including a 10-minute multi-zone co-op endurance run).
>
> **Remaining before v1.0 Release Candidate freeze:** atomic two-endpoint inventory transfer protocol (`ADR-0017`, closing simultaneous container/corpse loot duplication `P-INV-2`) and final certification on the frozen RC package.
>
> [V1 Finalization Matrix](docs-everbound/EVERBOUND-V1-FINALIZATION-MATRIX.md) · [Release Checklist](docs-everbound/RELEASE-CHECKLIST-1.0.md) · [Pending In-Game Gates](docs-everbound/PENDENTE-INGAME.md) · [Releases](https://github.com/Luudzy/SkyrimEverbound/releases)

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-what-makes-everbound-different)

## ➤ What Makes Everbound Different

<table>
  <tr>
    <td width="224" align="center">
      <img src="branding/readme-protagonist.jpg" alt="Two travelers study a map by lamplight" width="208" />
    </td>
    <td>
      <strong>Protagonist Mode (Always-On)</strong><br />
      The party leader holds narrative authority for shared quest stages while companions stay free to explore, fight, barter, and interact with the world. Server-side enforcement prevents guest quest updates from desynchronizing or soft-locking the campaign, and protects completed <code>RunOnce</code> quests and per-player scenes (such as Riften North Gate <code>0xAA0B3</code>).<br />
      <a href="docs-everbound/REQ-PROTAGONISTA-E-SYNC.md">Mode design &amp; rules →</a>
    </td>
  </tr>
  <tr>
    <td width="224" align="center">
      <img src="branding/readme-quest-npcs.jpg" alt="A lone guard stands beneath a snow-covered stone arch" width="208" />
    </td>
    <td>
      <strong>Coherent NPCs, Combat &amp; Ragdoll Corpses</strong><br />
      Quest-spawned NPCs share canonical identity, remote players recover automatically from lost temporary spawns without door workarounds, non-owner hits respect owner death authority, essential NPCs bleed out safely instead of dying or sliding supine, and remote dead ragdolls converge onto the owner's settled rest position so visual bodies and loot prompts stay aligned.<br />
      <a href="docs-everbound/EVB-QER-MQ104.md">Quest Entity Registry →</a> · <a href="docs-everbound/EVB-ATLAS-NATIVO-1.7.104.md">Native 1.7.104.0 Atlas →</a>
    </td>
  </tr>
  <tr>
    <td width="224" align="center">
      <img src="branding/readme-inventory.jpg" alt="An open wooden chest holds a folded cloak and leather gloves" width="208" />
    </td>
    <td>
      <strong>Causal Inventory &amp; Equipment Sync</strong><br />
      Inventory mutations use ordered causal operation IDs, revisioned correction receipts, transport-admission tracking, and deferred equipment reconciliation when actors load 3D. Atomic two-sided container/corpse transfers (<code>ADR-0017</code>) are in final integration to guarantee strict item conservation under simultaneous looting.<br />
      <a href="docs-everbound/EVB-INV-transacao-inventario.md">Inventory transaction design →</a>
    </td>
  </tr>
</table>

### Reliability Highlights

| Pain Point in Co-op Skyrim | How Everbound Addresses It |
| --- | --- |
| **Floating / unlootable corpses on P2** | Translates settled remote Havok ragdoll bodies & reference anchor to owner rest position (`STAB-026`) |
| **Invisible remote player until door transition** | Preserves `NativeInstanceId` across FormID reuse and retries deferred spawns cleanly (`S1` / `BUG-05`) |
| **Standing "dead" enemies / broken essential bleedout** | Owner-authoritative death + 3D/High-process readiness gating + remote essential health clamp (`#645`) |
| **Guest accidentally advancing or breaking quests** | Server-enforced Protagonist Mode + completed `RunOnce` quest guard + non-syncable scene exclusions |
| **Stale actor packets after ownership handoff** | Monotonic `OwnershipEpoch` fencing on both server and clients + bounded faction/action payloads |
| **Frozen client or abrupt server kills** | `ExtraDataList` lock safety (`#937`), `LoadCell` promote-task guards, and graceful `/quit` 500 ms shutdown notices |

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-quick-start)

## ➤ Quick Start

### Prerequisites

| Requirement | Supported Target |
| --- | --- |
| **Game** | Steam **Skyrim Special Edition `1.7.104.0`** (clean install recommended; Anniversary Upgrade not required) |
| **Address Library** | Matching [Address Library for SKSE Plugins](docs/COMPATIBILITY.md) (`versionlib-1-7-104-0.bin`) |
| **Client OS** | Windows 10 / 11 x64 |
| **Server OS** | Windows x64 or Linux (`amd64` / `arm64`) |
| **Saves** | **Always use disposable saves / isolated profiles** while testing pre-release candidates |

> [!TIP]
> Never mix Skyrim Together Reborn and Skyrim Everbound binaries in the same directory or profile. Back up your personal saves before testing any multiplayer build. See [Operations & Rollback Guide](docs-everbound/EVB-GUIA-BETA-OPERACAO-E-ROLLBACK.md).

### 1. Install Client & Server

Download the matching playable package from [GitHub Releases](https://github.com/Luudzy/SkyrimEverbound/releases) (or [build from source](#-building-from-source)). Client and server binaries enforce **exact build identity matching** — always update both together.

### 2. Configure & Start the Dedicated Server

Generate a default configuration in a clean folder and start the dedicated server:

```powershell
# Generate a clean STServer.ini template (optional)
.\SkyrimTogetherServer.exe --generate-config

# Start the server (default UDP port 10578, Protagonist Mode always enabled)
.\SkyrimTogetherServer.exe
```

Use `/quit` in the server console to announce a graceful 500 ms shutdown notice to all connected players and exit cleanly (`code 0`).

### 3. Launch & Connect

```powershell
# Launch Skyrim SE through Everbound's immersive launcher
.\SkyrimTogether.exe --exePath "C:\Path\To\Skyrim Special Edition\SkyrimSE.exe"
```

1. Load a clean co-op save (or `coc` into a clean test cell when testing).
2. Open the in-game overlay (**Right Ctrl** / **F2**), connect to your server IP and port (`10578`).
3. Create a party — the party leader becomes the **Protagonist** for shared quest progression.

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-architecture--sync-model)

## ➤ Architecture & Sync Model

Everbound preserves a **client-authoritative simulation** paired with a **lightweight validating relay server** (the server never runs Havok or Skyrim's engine):

```mermaid
flowchart LR
    subgraph LeaderClient["Party Leader Client (Windows x64)"]
        LSim["Native Skyrim SE 1.7.104.0\nHooks · Havok · ECS (entt)"]
    end

    subgraph DedicatedServer["Dedicated Server (Win x64 / Linux)"]
        Auth["Build Identity & Protocol Gate"]
        World["World Model · Ownership Epochs\nProtagonist Quest Fence · Inventory State"]
    end

    subgraph CompanionClient["Companion Client (Windows x64)"]
        CSim["Native Skyrim SE 1.7.104.0\nRemote Replicas · Ragdoll Convergence"]
    end

    LSim -->|"Authoritative Quests\n+ Owned Actor State"| Auth
    Auth --> World
    World -->|"Validated Notify* Broadcasts\n(Epoch & Revision Fenced)"| CSim
    CSim -->|"Own Player + Locally Owned NPCs\n(Guest Quest Mutations Ignored)"| Auth

    classDef protagonist fill:#4a3928,stroke:#ab8959,color:#fff4e5
    classDef server fill:#1e2d3d,stroke:#718299,color:#eef3f8
    classDef companion fill:#25374a,stroke:#718299,color:#eef3f8
    class LSim protagonist
    class Auth,World server
    class CSim companion
```

* **Narrative Authority ≠ Simulation Ownership**: Only the party leader advances shared quests, while individual NPCs/creatures are simulated by whichever client currently owns them (and hand off smoothly across cell transitions via `OwnershipEpoch`).
* **Untrusted Client Validation**: The server validates session identity, protocol version, capabilities, ownership epochs, scope, and bounded payload budgets before mutating or relaying shared state.
* **No CommonLibSSE Dependency (`ADR-0011`)**: Engine structs live in reversed headers under `Code/client/Games/Skyrim/**` pinned with `static_assert(offsetof(...))` / `sizeof`, resolving functions exclusively through Address Library IDs.

For a deeper technical dive, see [ARCHITECTURE.md](docs/ARCHITECTURE.md) and [NETWORK.md](docs/NETWORK.md).

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-server-configuration)

## ➤ Server Configuration

Key settings in `config/STServer.ini` (verified directly against `Code/server/`):

| Setting | Type | Default | Description |
| --- | --- | --- | --- |
| `uPort` | `uint16` | `10578` | UDP port for client connections (GameNetworkingSockets). |
| `sPassword` | `string` | `""` | Optional server join password. |
| `sLogLevel` | `string` | `info` | Server log verbosity (`trace`, `debug`, `info`, `warn`, `err`). |
| `Gameplay:bProtagonistMode` | `bool` | **`true` (enforced)** | **Mandatory in Everbound 1.0.** Even if a legacy config sets `false`, the server normalizes it to `true` at startup so only the party leader advances shared quests. |
| `Gameplay:bAutoPartyJoin` | `bool` | `true` | Automatically joins players into the active party on private servers when a single party exists. |
| `Gameplay:bEnableItemDrops` | `bool` | `false` | *(Experimental)* Replicates player ground item drops. Disabled by default; ground drops remain local-only unless explicitly enabled. |
| `Gameplay:bEnableMiscQuestSync` | `bool` | `false` | *(Experimental)* Synchronizes miscellaneous quests. Not part of the certified v1.0 profile. |
| `Gameplay:bSyncPlayerCalendar` | `bool` | `false` | *(Experimental)* Synchronizes player calendar/day progression (may disturb timed quest scripts). |

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-building-from-source)

## ➤ Building from Source

**Requirements:** Windows 10/11 x64, Visual Studio 2022 (MSVC C++20), [xmake 3.x](https://xmake.io/), Git (with submodules `Libraries/Tilted*`), and Node.js + `pnpm` for the Angular overlay UI.

```powershell
# 1. Clone with submodules
git clone --recursive https://github.com/Luudzy/SkyrimEverbound.git
cd SkyrimEverbound

# 2. Configure & build native C++ client, launcher, server, and tests
xmake f -m releasedbg -y
xmake -y

# 3. Build & deploy the Angular overlay UI (optional if using prebuilt UI assets)
cd Code/skyrim_ui
pnpm install
pnpm deploy:production
cd ../..

# 4. Stage playable binaries into distrib/
xmake install -o distrib
```

### Build Targets

| Target | Output | Description |
| --- | --- | --- |
| `SkyrimImmersiveLauncher` | `SkyrimTogether.exe` | Immersive launcher linking `SkyrimTogetherClient` |
| `SkyrimTogetherServer` | `STServer.dll` | Dedicated server library (Windows x64 & Linux `amd64`/`arm64`) |
| `SkyrimServerRunner` | `SkyrimTogetherServer.exe` | Dedicated server console runner |
| `ImmersiveElf` | `EarlyLoad.dll` | Early launcher loader shim |
| `TPProcess` | `TPProcess.exe` | CEF overlay helper process |
| `TPTests` | `TPTests.exe` | Catch2 C++ unit & protocol regression suite |

See [DEVELOPMENT.md](docs/DEVELOPMENT.md) for Linux server builds, Visual Studio solution generation (`xmake project -k vsxmake`), and Address Library tooling (`Tools/Scripts/addrlib.py`).

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-testing--native-validation)

## ➤ Testing & Native Validation

Everbound separates **offline verification** from **live runtime certification** — compiling or passing unit tests never substitutes for proving behavior inside Skyrim:

```powershell
# Tier 1 — C++ Unit & Wire Contract Tests (Catch2)
xmake build TPTests Console_Tests Resources_Tests
xmake run TPTests

# Tier 2 — Headless Server, Protocol & Soak Suite (TestLab)
cd testlab
.\.venv\Scripts\python.exe -m pytest tests
```

| Verification Tier | Tooling | What It Proves |
| --- | --- | --- |
| **Tier 1 · Unit & ABI** | `TPTests`, `Console_Tests`, `Resources_Tests` | Guard policies, ownership epochs, golden wire vectors, causal inventory state machine, `static_assert` engine layouts |
| **Tier 2 · Headless Integration** | `testlab` + `everbound_headless` | Real server binary with 2/4/8 headless clients, packet loss/jitter/reordering, restart drills, 5-min multi-client soaks |
| **Tier 3 · Live Native (`ENVL`)** | Isolated 2-client Skyrim SE `1.7.104.0` + DevBench | End-to-end ragdoll convergence, combat, quests, inventories, reconnects, `/quit` notices, 10-min co-op endurance, zero personal save/registry leaks |

See [TESTING.md](docs/TESTING.md) and [ENGINEERING-REVIEW.md](docs-everbound/ENGINEERING-REVIEW.md) for full gate requirements.

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-compatibility--known-limitations)

## ➤ Compatibility & Known Limitations

* **Certified Target Runtime**: Steam Skyrim SE **`1.7.104.0`** (Windows x64). Build configuration for **`1.6.1170`** (`TP_SKYRIM_1_6_1170`) is preserved in source but is not the primary runtime validation target.
* **Two-Player Campaign First**: Live native certification focuses on two-player co-op campaigns on Windows x64. Headless server tests cover up to 8 clients, which does not substitute for 8-player native gameplay certification.
* **Explicit v1.0 Scope Boundaries**:
  * **Loose Havok clutter / free world props** (carts, plates, loose objects) remain client-local (`POST-V1`).
  * **Replicated player ground drops** (`Gameplay:bEnableItemDrops`) are experimental and **OFF by default**.
  * **Cross-restart durable world persistence** (`ADR-0012`) is deferred beyond v1.0; servers provide clean graceful shutdown and restart.
  * **Third-party mods**: No third-party mod list is pre-certified; see [COMPATIBILITY.md](docs/COMPATIBILITY.md) and [KNOWN_ISSUES.md](docs/KNOWN_ISSUES.md).

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-documentation-hub)

## ➤ Documentation Hub

| Document | Purpose |
| --- | --- |
| [ROADMAP.md](ROADMAP.md) | Milestone plan and quality objectives |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Engine hooks, ECS, client/server ownership model |
| [docs/NETWORK.md](docs/NETWORK.md) | Protocol versions, capabilities, server options, bandwidth policy |
| [docs/PROTOCOL-CONTRACT-MATRIX.md](docs/PROTOCOL-CONTRACT-MATRIX.md) | Wire contract guarantees and versioning matrix |
| [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md) | Runtime requirements, support tiers, and mod validation workflow |
| [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) | Toolchain setup, xmake commands, and reverse-engineering workflow |
| [docs/TESTING.md](docs/TESTING.md) | TPTests, TestLab, headless soaks, and release gates |
| [docs/KNOWN_ISSUES.md](docs/KNOWN_ISSUES.md) | Confirmed limitations and active workarounds |
| [docs-everbound/EVB-GUIA-BETA-OPERACAO-E-ROLLBACK.md](docs-everbound/EVB-GUIA-BETA-OPERACAO-E-ROLLBACK.md) | Beta operations, isolated profiles, and rollback checklist |
| [docs-everbound/EVB-ATLAS-NATIVO-1.7.104.md](docs-everbound/EVB-ATLAS-NATIVO-1.7.104.md) | Verified Skyrim SE 1.7.104.0 Address Library contracts & disassembly |
| [docs-everbound/ENGINEERING-REVIEW.md](docs-everbound/ENGINEERING-REVIEW.md) | Independent code review protocol and acceptance verdicts |

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-faq)

## ➤ FAQ

<details>
<summary><strong>How is Skyrim Everbound different from Skyrim Together Reborn?</strong></summary>
<br />
Everbound is an independent fork based on Skyrim Together Reborn v1.8.4 focused strictly on <strong>campaign reliability and co-op consistency</strong> rather than adding broad feature scope. It targets Skyrim SE 1.7.104.0, enforces Protagonist Mode for quest sanity, adds monotonic ownership epochs and temporary-actor identity tracking, converges dead Havok ragdolls to owner rest positions, and gates every change with independent code review and automated live two-client verification.
</details>

<details>
<summary><strong>Can companions still play normally with Protagonist Mode enabled?</strong></summary>
<br />
Yes. Protagonist Mode only restricts authoritative shared quest-stage progression to the party leader. Companions can freely explore, fight enemies, loot containers and corpses, use merchants/barter, and engage in ordinary gameplay without risking quest soft-locks.
</details>

<details>
<summary><strong>Does Everbound work with SKSE plugins and mods?</strong></summary>
<br />
Everbound is an immersive launcher (not an SKSE plugin itself) and loads SKSE if present so other SKSE plugins can keep working. However, only clean Skyrim SE 1.7.104.0 + Address Library is validated during v1.0 certification. Follow the one-mod-at-a-time workflow in <a href="docs/COMPATIBILITY.md">COMPATIBILITY.md</a>.
</details>

<details>
<summary><strong>Can I host the dedicated server on Linux while playing on Windows?</strong></summary>
<br />
Yes. The client and launcher are Windows x64 only, while the dedicated server compiles and runs on both Windows x64 and Linux (<code>amd64</code> and <code>arm64</code>). Ensure server and clients run the exact same Everbound build version.
</details>

<details>
<summary><strong>Why are ground item drops disabled by default?</strong></summary>
<br />
Replicated player ground drops (<code>Gameplay:bEnableItemDrops</code>) remain experimental because ground references can still diverge visually across clients. For reliable sharing, use containers (chests/barrels) or corpses. You can opt in via <code>STServer.ini</code> if you want to test drops experimentally.
</details>

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-contributing--governance)

## ➤ Contributing & Governance

Contributions focused on stability, native engine contracts, tests, and documentation are welcome. Before opening a pull request, please review:

* [CONTRIBUTING.md](CONTRIBUTING.md) — Branch conventions, testing expectations, and PR evidence checklist
* [CODE_GUIDELINES.md](CODE_GUIDELINES.md) — C++20 coding style, no-exception rules, and engine hook conventions
* [docs-everbound/ENGINEERING-REVIEW.md](docs-everbound/ENGINEERING-REVIEW.md) — Independent engineering review requirements
* [SECURITY.md](SECURITY.md) — Responsible vulnerability disclosure policy
* [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md) — Community standards

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-attribution--license)

## ➤ Attribution & License

Skyrim Everbound builds on [TiltedEvolution](https://github.com/tiltedphoques/TiltedEvolution) by **Tilted Phoques** and the **Skyrim Together** contributors.

Licensed under the **[GNU General Public License v3.0 or later (GPL-3.0-or-later)](LICENSE)**. See [docs/ATTRIBUTION.md](docs/ATTRIBUTION.md) for third-party notices and upstream credits.

<p align="right"><a href="#top">↑ Back to top</a></p>
