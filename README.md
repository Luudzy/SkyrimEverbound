<div align="center">

<img src="branding/everbound-banner.jpg" alt="Two travelers looking out over a snow-covered mountain valley" width="1120">

# Skyrim Everbound

**Campaign co-op for Skyrim Special Edition**

An independent fork of Skyrim Together Reborn focused on keeping quests, NPCs, and inventories in sync across long multiplayer sessions.

[![Pre-alpha status](https://img.shields.io/badge/Status-pre--alpha-765d3d?style=flat-square)](docs-everbound/EVB-CANDIDATE-MANIFEST.md) [![Skyrim SE 1.7.104.0](https://img.shields.io/badge/Skyrim%20SE-1.7.104.0-354b60?style=flat-square)](docs/COMPATIBILITY.md) [![GPL-3.0-or-later license](https://img.shields.io/badge/License-GPL--3.0--or--later-354b60?style=flat-square)](LICENSE)

[Português (Brasil)](README.pt-BR.md) · [Roadmap](ROADMAP.md) · [Compatibility](docs/COMPATIBILITY.md) · [Contributing](CONTRIBUTING.md)

</div>

> [!NOTE]
> **Pre-alpha · v0.2 Engine Integration**
>
> Automated checks have passed, and two-client testing in Skyrim has begun. Full campaign validation is still pending. [QA candidate](docs-everbound/EVB-CANDIDATE-MANIFEST.md) · [Release status](https://github.com/Luudzy/SkyrimEverbound/releases)

## The co-op experience

<table>
  <tr>
    <td><img src="branding/readme-protagonist.jpg" alt="Two travelers study a map by lamplight" width="208"></td>
    <td><strong>Protagonist Mode</strong><br>An experimental server option that lets the party leader advance shared quests while companions are free to explore, fight, and trade.<br><a href="docs-everbound/REQ-PROTAGONISTA-E-SYNC.md">Mode design and validation</a></td>
  </tr>
  <tr>
    <td><img src="branding/readme-quest-npcs.jpg" alt="A lone guard stands beneath a snow-covered stone arch" width="208"></td>
    <td><strong>Quest NPCs</strong><br>A pilot in <em>Dragon Rising</em> gives each quest-spawned soldier a shared identity so both clients recognize the same NPC.<br><a href="docs-everbound/EVB-QER-MQ104.md">Quest Entity Registry</a></td>
  </tr>
  <tr>
    <td><img src="branding/readme-inventory.jpg" alt="An open wooden chest holds a folded cloak and leather gloves" width="208"></td>
    <td><strong>Inventory and equipment</strong><br>The server recognizes repeated inventory operations, and the client reconciles equipment state as actors load.<br><a href="docs-everbound/EVB-INV-transacao-inventario.md">Inventory design</a></td>
  </tr>
</table>

## How quest progress is shared

```mermaid
flowchart LR
    Leader["Party leader"] -->|"Advances the quest"| Server["Dedicated server"]
    Server -->|"Relays progress"| Companions["Companions"]
    classDef protagonist fill:#4a3928,stroke:#ab8959,color:#fff4e5
    classDef participant fill:#25374a,stroke:#718299,color:#eef3f8
    class Leader protagonist
    class Server,Companions participant
```

Enable Protagonist Mode with `Gameplay:bProtagonistMode=true`. NPC simulation can move between clients as players enter or leave an area. The protocol can discard outdated actions from the client that previously simulated the actor. [Network protocol](docs/NETWORK.md)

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
