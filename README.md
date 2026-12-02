<div align="center">

<img src="branding/everbound-banner.jpg" alt="Two travelers looking out over a snow-covered mountain valley" width="1120">

# Skyrim Everbound

**Campaign co-op for Skyrim Special Edition**

An independent fork of Skyrim Together Reborn focused on keeping quests, NPCs, and inventories in sync across long multiplayer sessions.

[Português (Brasil)](README.pt-BR.md) · [Roadmap](ROADMAP.md) · [Compatibility](docs/COMPATIBILITY.md) · [Contributing](CONTRIBUTING.md)

</div>

> [!NOTE]
> **Pre-alpha · v0.2 Engine Integration**
>
> Automated checks have passed, and two-client testing in Skyrim has begun. Full campaign validation is still pending. [QA candidate](docs-everbound/EVB-CANDIDATE-MANIFEST.md) · [Release status](https://github.com/Luudzy/SkyrimEverbound/releases)

## One party, one story

**Protagonist Mode** is an experimental server option. The party leader advances the shared story while companions are free to explore, fight, and trade. NPC simulation can move between clients as players enter or leave an area.

Enable it on the server with `Gameplay:bProtagonistMode=true`. [Mode design and validation](docs-everbound/REQ-PROTAGONISTA-E-SYNC.md)

## What Everbound is improving

| Area | What it means in co-op |
| --- | --- |
| **Quest NPCs** | A pilot in *Dragon Rising* gives quest-spawned NPCs a shared identity so the same soldier can be recognized across clients. [Quest Entity Registry](docs-everbound/EVB-QER-MQ104.md) |
| **Inventory and equipment** | The server recognizes repeated inventory operations, and the client reconciles equipment state as actors load. [Inventory design](docs-everbound/EVB-INV-transacao-inventario.md) |
| **Actor ownership** | The network protocol tracks who simulates an actor and rejects stale updates after ownership changes. [Network protocol](docs/NETWORK.md) |

## Current test target

| | Target |
| --- | --- |
| **Game** | Skyrim Special Edition **1.7.104.0** on Steam, with the matching Address Library |
| **Platforms** | Windows x64 client · Windows or Linux x64 dedicated server |
| **Sessions** | Two-player campaign scenarios first |

Two clients have connected and exchanged equipment changes in an in-game pilot. Reconnection, cell transitions, and a full campaign playthrough remain part of the validation work. [Engine Integration evidence](docs-everbound/GATE-ENGINE-0.2-REVISAO.md) · [Pending in-game tests](docs-everbound/PENDENTE-INGAME.md)

## Build and contribute

Build the C++ client and server with **MSVC and xmake**. TPTests and the headless TestLab can test parts of the project without launching Skyrim. [Developer setup](docs/DEVELOPMENT.md) · [Testing guide](docs/TESTING.md) · [Architecture](docs/ARCHITECTURE.md) · [Security policy](SECURITY.md)

---

Everbound builds on [TiltedEvolution](https://github.com/tiltedphoques/TiltedEvolution) by Tilted Phoques and the Skyrim Together contributors. [GPL-3.0-or-later](LICENSE) · [Attribution](docs/ATTRIBUTION.md)
