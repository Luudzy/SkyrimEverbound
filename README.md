<div align="center">

# 🐉 Skyrim Everbound

### *One world. Many adventures.*

**A stability-first fork of Skyrim Together Reborn for reliable cooperative Skyrim campaigns.**

[![Status](https://img.shields.io/badge/status-pre--alpha-orange?style=for-the-badge)](ROADMAP.md)
[![Game](https://img.shields.io/badge/Skyrim_SE-1.7.104-8a2be2?style=for-the-badge)](docs/COMPATIBILITY.md)
[![Platform](https://img.shields.io/badge/client-Windows_x64-0078d4?style=for-the-badge)](docs/DEVELOPMENT.md)
[![License](https://img.shields.io/badge/license-GPL--3.0--or--later-brightgreen?style=for-the-badge)](docs/ATTRIBUTION.md)
[![Based on](https://img.shields.io/badge/based_on-TiltedEvolution_v1.8.4-informational?style=for-the-badge)](https://github.com/tiltedphoques/TiltedEvolution)

[🇧🇷 Português](README.pt-BR.md) · [🗺️ Roadmap](ROADMAP.md) · [🏗️ Architecture](docs/ARCHITECTURE.md) · [🧪 Testing](docs/TESTING.md) · [🤝 Contributing](CONTRIBUTING.md)

</div>

---

> [!WARNING]
> **Pre-alpha.** Everbound is under active development. Every fix listed here is verified **offline** (unit tests and a headless client on loopback). **Nothing has been validated in-game yet.** Do not use experimental builds on your only save.

## ✨ What is Everbound?

Skyrim Together lets friends share a Skyrim world. In long campaigns it can still duplicate NPCs, lose items, block quests or desynchronise. **Everbound keeps the freedom of the original and makes it dependable**: every change is measurable, reproducible and reversible, and stability always comes before new features.

| | |
|---|---|
| 🛡️ **Stability first** | Root-cause fixes over workarounds; hardened network parsing; no silent failures. |
| 🧭 **Protagonist Mode** | The host drives the story; guests stay free to explore, fight and trade. |
| 🆔 **Canonical entities** | One identity per quest-created actor, no matter how many clients create a local copy. |
| 🔁 **Ownership epochs** | Stale or forged events from a former simulator are rejected, never replayed. |
| 🧪 **Evidence over claims** | A headless test lab, protocol fuzzing and a written record for every finding. |

## 🧭 Protagonist Mode

A co-op campaign has **one story**, but everyone plays at once. Everbound separates three things that used to be tangled together:

```mermaid
flowchart LR
    H["👑 Host / Protagonist<br/><b>narrative authority</b><br/>quest stages, story choices"]
    G["🧑‍🤝‍🧑 Guest / Companion<br/>explore · fight · trade · listen"]
    S{{"🖥️ Dedicated server<br/><b>canonical identity</b><br/>entities · ownership epochs"}}
    W(["🌍 Simulation authority<br/>whoever has the actor loaded"])
    H -- "advances the story" --> S
    G -- "independent play" --> S
    S -- "shared quest state" --> G
    S <-- "who simulates which NPC" --> W
```

- **Narrative authority** → the party leader (host). Guest quest updates are rejected by the server.
- **Simulation authority** → whichever client has the actor loaded; it can move between players without changing the story.
- **Canonical identity** → the server's single, stable id of an entity, independent of any client's local reference.

Guests keep merchants, services, combat and free exploration. Enable it with `Gameplay:bProtagonistMode=true`.

## 🆔 Quest Entity Registry (QER)

Some quest actors, such as the Whiterun soldiers in *Dragon Rising* (MQ104), are **created separately by every client** that runs the quest. That produced duplicated guards. The registry gives them one identity:

```mermaid
sequenceDiagram
    participant Host
    participant Server
    participant Guest
    Host->>Server: register alias "Soldier1" (quest MQ104)
    Server-->>Host: canonical entity #A, you own it
    Guest->>Server: register alias "Soldier1" (its own local copy)
    Server-->>Guest: entity #A, you hold a replica
    Note over Server: key = quest + alias + quest instance + generation<br/>never actor base, name or local FormID alone
```

Verified against the real quest data (aliases that *create* a reference vs. persistent unique actors), a respawned dead actor becomes a **new generation**, and a restarted quest opens a **new instance**. Details: [ADR-0014](docs/adr/0014-quest-entity-registry.md) · [EVB-QER-MQ104](docs-everbound/EVB-QER-MQ104.md).

## 📡 Protocol v3

- Handshake carries a **protocol version** and **capability bits**.
- `DrawWeaponRequest` and `RequestActionEvents` carry the sender's **ownership epoch**. For v3 peers it is **mandatory**: omitted, zero or stale epochs are rejected. A legacy peer is accepted on the owner check only (explicit policy).
- Bounded readers for untrusted counts and strings; mutation fuzzing in CI-ready tests.
- Idempotent inventory transactions (`OperationId`) and a deferred snapshot/equipment reconciliation on the client.

See [Network protocol](docs/NETWORK.md).

## 📊 Status

| Area | State |
|---|---|
| Server hardening, protocol v3, epoch fences | ✅ implemented, offline-verified |
| Dynamic actor adoption (duplicate guards) | ✅ implemented, offline-verified |
| Quest Entity Registry — MQ104 pilot | ✅ implemented, offline-verified |
| Deferred inventory / equipment reconciliation | ✅ implemented, **not** game-verified |
| Protagonist Mode — server side | ✅ implemented, offline-verified |
| Protagonist Mode — client dialogue control | 🚧 research (INFO classifier ready, no blocking yet) |
| Dragon Rising scene and dragon landing sync | 🚧 designed, not implemented |
| Furniture / ragdoll synchronisation | ⛔ blocked: no validated native contracts yet |
| Truncated / malformed packet rejection (N2) | ✅ strict decoding in the message factories, offline-verified |
| In-game validation | ⏳ pending the first two-player MQ104 session |

Offline test totals: **TestLab 67 passed / 2 skipped**, **TPTests all passing** (no expected failures).

## 🎯 Support target

| Component | Target (not yet certified) |
|---|---|
| Game | Skyrim Special Edition (Steam) **1.7.104** (1.6.1170 builds but is not validated) |
| Client | Windows x64 |
| Dedicated server | Windows and Linux x64 |
| Players | 2 initially, 2–8 for v1.0 validation |
| Mods | Clean baseline plus required dependencies |

VR, Oldrim, consoles and arbitrary modlists are outside the initial scope.

## 🚀 Getting started

There is **no Everbound release yet**. Developers:

```bash
# Windows x64, Visual Studio (MSVC v143 14.44) + xmake
xmake config -m releasedbg --skyrim_version=latest --vs_toolset=14.44
xmake -y                                             # client, server and unit tests
powershell -File Tools/Scripts/run-unit-tests.ps1    # Skyrim-independent unit tests

# loopback test lab (isolated server + headless client, no game needed)
cd testlab
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements.txt
.\.venv\Scripts\python.exe -m pytest
```

Full instructions in the [development guide](docs/DEVELOPMENT.md). Players should read [compatibility](docs/COMPATIBILITY.md). For the original mod see the [upstream wiki](https://wiki.tiltedphoques.com/tilted-online/).

## 🗺️ Roadmap

```mermaid
flowchart LR
    A["0.0.1<br/>Foundation"] --> B["0.1<br/>Stability"] --> C["0.2<br/>Engine"] --> D["0.3<br/>Network"] --> E["0.4<br/>World"] --> F["0.5<br/>Quests"] --> G["0.6<br/>Combat · Inventory"] --> H["0.7<br/>Persistence"] --> I["0.9<br/>Public beta"] --> J["1.0<br/>Stable"]
```

Milestones are gated by **evidence**, not dates. See the [full roadmap](ROADMAP.md).

## 📚 Documentation

| Document | Purpose |
|---|---|
| [Roadmap](ROADMAP.md) | Milestones, dependencies and release gates |
| [Architecture](docs/ARCHITECTURE.md) | Current topology and proposed evolution |
| [Development](docs/DEVELOPMENT.md) | Build, debugging and Git workflow |
| [Engineering standards](docs/ENGINEERING.md) | C++, engine and network conventions |
| [Testing](docs/TESTING.md) | Regression matrix and quality targets |
| [Protocol](docs/NETWORK.md) | Replication, ownership and recovery contracts |
| [ADRs](docs/adr/) | Architecture decisions (EngineBridge, protocol negotiation, QER…) |
| [QER MQ104 report](docs-everbound/EVB-QER-MQ104.md) | Pilot design, audit and in-game test plan |
| [Compatibility](docs/COMPATIBILITY.md) | Support tiers and mod policy |
| [Backlog](docs/BACKLOG.md) | Triage and implementation tasks |
| [Governance](docs/GOVERNANCE.md) | Responsibilities and decisions |

## 🤝 Contributing

Start with [CONTRIBUTING.md](CONTRIBUTING.md), follow the inherited code conventions and keep changes small and independently testable. Report security issues privately as described in [SECURITY.md](SECURITY.md). The original upstream README is preserved in [README.upstream.md](README.upstream.md).

## ⚖️ Credits and license

Everbound is an independent continuation of [TiltedEvolution](https://github.com/tiltedphoques/TiltedEvolution) by the Skyrim Together / Tilted Phoques team and contributors. Upstream copyright notices, history and the **GPL-3.0-or-later** license are preserved; derivative code must comply with it. See [attribution and licensing](docs/ATTRIBUTION.md). *The Elder Scrolls V: Skyrim* and related marks belong to their owners; no affiliation or endorsement by Bethesda or the upstream team is implied. No game assets are distributed by this repository.

<div align="center"><sub>Built to make a shared adventure last until the credits roll. 🐉</sub></div>
