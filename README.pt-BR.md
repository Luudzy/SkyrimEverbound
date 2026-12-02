<div align="center">

<img src="branding/everbound-banner.jpg" alt="Dois viajantes observam um vale montanhoso coberto de neve" width="1120">

# Skyrim Everbound

**Campanhas cooperativas em Skyrim Special Edition**

Um fork independente de Skyrim Together Reborn que busca manter missões, NPCs e inventários sincronizados em sessões multiplayer longas.

[English](README.md) · [Roadmap](ROADMAP.md) · [Compatibilidade](docs/COMPATIBILITY.md) · [Como contribuir](CONTRIBUTING.md)

</div>

> [!NOTE]
> **Pré-alpha · v0.2 Integração com o motor**
>
> Os testes automatizados passaram, e os testes com dois clientes no Skyrim já começaram. A validação da campanha completa segue pendente. [Candidato de QA](docs-everbound/EVB-CANDIDATE-MANIFEST.md) · [Status das versões](https://github.com/Luudzy/SkyrimEverbound/releases)

## Um grupo, uma história

O **Modo Protagonista** é uma opção experimental do servidor. O líder do grupo avança a história compartilhada, enquanto os companheiros podem explorar, lutar e negociar. A simulação dos NPCs pode passar de um cliente para outro à medida que os jogadores entram ou saem de uma área.

Ative no servidor com `Gameplay:bProtagonistMode=true`. [Como o modo funciona e o que foi testado](docs-everbound/REQ-PROTAGONISTA-E-SYNC.md)

## O que o Everbound está melhorando

| Área | O que muda no cooperativo |
| --- | --- |
| **NPCs de missão** | Um piloto em *Dragon Rising* dá aos NPCs criados pela missão uma identidade compartilhada, para que os clientes reconheçam o mesmo soldado. [Registro de entidades de missão](docs-everbound/EVB-QER-MQ104.md) |
| **Inventário e equipamento** | O servidor reconhece operações de inventário repetidas, e o cliente reconcilia o equipamento quando os atores são carregados. [Projeto de inventário](docs-everbound/EVB-INV-transacao-inventario.md) |
| **Simulação dos atores** | O protocolo registra quem simula cada ator e rejeita atualizações antigas após a troca de responsável. [Protocolo de rede](docs/NETWORK.md) |

## Alvo atual de testes

| | Alvo |
| --- | --- |
| **Jogo** | Skyrim Special Edition **1.7.104.0** na Steam, com a Address Library correspondente |
| **Plataformas** | Cliente Windows x64 · servidor dedicado Windows ou Linux x64 |
| **Sessões** | Campanha com dois jogadores como foco inicial |

Dois clientes se conectaram e sincronizaram trocas de equipamento em um piloto dentro do jogo. Reconexão, transições entre áreas e uma partida completa de campanha seguem na pauta de validação. [Evidências da integração com o motor](docs-everbound/GATE-ENGINE-0.2-REVISAO.md) · [Testes pendentes em jogo](docs-everbound/PENDENTE-INGAME.md)

## Compilar e contribuir

Compile o cliente e o servidor C++ com **MSVC e xmake**. O TPTests e o TestLab headless permitem testar partes do projeto sem abrir o Skyrim. [Guia de desenvolvimento](docs/DEVELOPMENT.md) · [Guia de testes](docs/TESTING.md) · [Arquitetura](docs/ARCHITECTURE.md) · [Política de segurança](SECURITY.md)

---

Everbound é baseado em [TiltedEvolution](https://github.com/tiltedphoques/TiltedEvolution), da equipe Tilted Phoques e dos colaboradores de Skyrim Together. [GPL-3.0-or-later](LICENSE) · [Atribuição](docs/ATTRIBUTION.md)
