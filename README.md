# Skyrim Everbound

**Stability-focused co-op for Skyrim Special Edition.**

Everbound is an independent fork of Skyrim Together Reborn. It aims to make long co-op campaigns more reliable by improving how quests, NPCs, and inventories stay in sync.

[Português (Brasil)](README.pt-BR.md) · [Roadmap](ROADMAP.md) · [Compatibility](docs/COMPATIBILITY.md) · [Developer guide](docs/DEVELOPMENT.md)

> **Pre-alpha.** Automated tests and limited in-game checks have been run. Full campaign validation is pending. [Public release pending](https://github.com/Luudzy/SkyrimEverbound/releases) · [In-game test progress](docs-everbound/GATE-ENGINE-0.2-REVISAO.md)

## Project focus

- **Protagonist Mode.** An experimental server option that lets the party leader advance shared quests while guests can explore, fight, and trade.
- **Quest and NPC synchronization.** A pilot in *Dragon Rising* gives NPCs created by the quest a shared identity to prevent duplicates across clients. [Pilot notes](docs-everbound/EVB-QER-MQ104.md)
- **Shared inventory.** Reconciliation and regression tests target lost or duplicated items and equipment that appears differently to each player. [Testing guide](docs/TESTING.md)

## Getting started

The current test target is **Skyrim Special Edition 1.7.104.0 (Steam)** with a **Windows x64** client and a dedicated server on **Windows or Linux x64**. Two-player sessions are the initial focus.

To build from source or run the tests, see the [developer guide](docs/DEVELOPMENT.md). [Contributing](CONTRIBUTING.md) · [Security policy](SECURITY.md)

## Credits and license

Everbound builds on [TiltedEvolution](https://github.com/tiltedphoques/TiltedEvolution) by Tilted Phoques and the Skyrim Together contributors. [GPL-3.0-or-later](LICENSE) · [Attribution](docs/ATTRIBUTION.md)
