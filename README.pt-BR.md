<div align="center">

<img src="branding/everbound-banner.jpg" alt="Dois viajantes observam um vale montanhoso coberto de neve" width="1120">

# Skyrim Everbound

**Campanhas cooperativas em Skyrim Special Edition**

Um fork independente de Skyrim Together Reborn que busca manter missões, NPCs e inventários sincronizados em sessões multiplayer longas.

[![Status pré-alpha](https://img.shields.io/badge/Status-pr%C3%A9--alpha-765d3d?style=flat-square)](docs-everbound/EVB-CANDIDATE-MANIFEST.md) [![Skyrim SE 1.7.104.0](https://img.shields.io/badge/Skyrim%20SE-1.7.104.0-354b60?style=flat-square)](docs/COMPATIBILITY.md) [![Licença GPL-3.0-or-later](https://img.shields.io/badge/Licen%C3%A7a-GPL--3.0--or--later-354b60?style=flat-square)](LICENSE)

[English](README.md) · [Roadmap](ROADMAP.md) · [Compatibilidade](docs/COMPATIBILITY.md) · [Como contribuir](CONTRIBUTING.md)

</div>

> [!NOTE]
> **Pré-alpha · v0.2 Integração com o motor**
>
> Os testes automatizados passaram, e os testes com dois clientes no Skyrim já começaram. A validação da campanha completa segue pendente. [Candidato de QA](docs-everbound/EVB-CANDIDATE-MANIFEST.md) · [Status das versões](https://github.com/Luudzy/SkyrimEverbound/releases)

## A experiência cooperativa

<table>
  <tr>
    <td><img src="branding/readme-protagonist.jpg" alt="Dois viajantes estudam um mapa à luz de uma lamparina" width="208"></td>
    <td><strong>Modo Protagonista</strong><br>Uma opção experimental do servidor em que o líder avança as missões compartilhadas, enquanto os companheiros podem explorar, lutar e negociar.<br><a href="docs-everbound/REQ-PROTAGONISTA-E-SYNC.md">Como o modo funciona</a></td>
  </tr>
  <tr>
    <td><img src="branding/readme-quest-npcs.jpg" alt="Um guarda solitário sob um arco de pedra coberto de neve" width="208"></td>
    <td><strong>NPCs de missão</strong><br>Um piloto em <em>Dragon Rising</em> dá a cada soldado criado pela missão uma identidade compartilhada, para que os dois clientes reconheçam o mesmo NPC.<br><a href="docs-everbound/EVB-QER-MQ104.md">Registro de entidades de missão</a></td>
  </tr>
  <tr>
    <td><img src="branding/readme-inventory.jpg" alt="Um baú aberto guarda um manto dobrado e luvas de couro" width="208"></td>
    <td><strong>Inventário e equipamento</strong><br>O servidor reconhece operações de inventário repetidas, e o cliente reconcilia o equipamento quando os atores são carregados.<br><a href="docs-everbound/EVB-INV-transacao-inventario.md">Projeto de inventário</a></td>
  </tr>
</table>

## Como o progresso é compartilhado

```mermaid
flowchart LR
    Leader["Líder do grupo"] -->|"Avança a missão"| Server["Servidor dedicado"]
    Server -->|"Repassa o progresso"| Companions["Companheiros"]
    classDef protagonist fill:#4a3928,stroke:#ab8959,color:#fff4e5
    classDef participant fill:#25374a,stroke:#718299,color:#eef3f8
    class Leader protagonist
    class Server,Companions participant
```

O servidor Everbound 1.0 mantém o Modo Protagonista ativo para a progressão de quests em grupo. A simulação dos NPCs pode passar de um cliente para outro à medida que os jogadores entram ou saem de uma área. O protocolo pode descartar ações atrasadas do cliente que antes simulava o ator. [Protocolo de rede](docs/NETWORK.md)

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
