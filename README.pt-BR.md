<a id="top"></a>

<p align="center">
  <img src="branding/everbound-banner.jpg" alt="Dois viajantes observam um vale montanhoso coberto de neve" width="1120" />
</p>

<h1 align="center">Skyrim Everbound</h1>

<p align="center">
  <a href="https://github.com/Luudzy/SkyrimEverbound/actions/workflows/windows.yml"><img alt="Build Windows" src="https://github.com/Luudzy/SkyrimEverbound/actions/workflows/windows.yml/badge.svg?branch=everbound-dev" height="20" /></a>
  <a href="https://github.com/Luudzy/SkyrimEverbound/actions/workflows/linux.yml"><img alt="Build Servidor Linux" src="https://github.com/Luudzy/SkyrimEverbound/actions/workflows/linux.yml/badge.svg?branch=everbound-dev" height="20" /></a>
  <a href="docs-everbound/EVERBOUND-V1-FINALIZATION-MATRIX.md"><img alt="Status: Finalização v1.0" src="https://img.shields.io/badge/Status-Finaliza%C3%A7%C3%A3o%20v1.0-765d3d?style=flat-square" height="20" /></a>
  <a href="docs/COMPATIBILITY.md"><img alt="Skyrim SE 1.7.104.0" src="https://img.shields.io/badge/Skyrim%20SE-1.7.104.0-354b60?style=flat-square" height="20" /></a>
  <a href="docs/COMPATIBILITY.md"><img alt="Plataformas" src="https://img.shields.io/badge/Plataforma-Win%20x64%20%7C%20Servidor%20Linux-25374a?style=flat-square" height="20" /></a>
  <a href="LICENSE"><img alt="GPL-3.0-or-later" src="https://img.shields.io/badge/Licen%C3%A7a-GPL--3.0--or--later-354b60?style=flat-square" height="20" /></a>
</p>

<p align="center">
  <b>Campanhas cooperativas com foco em confiabilidade para Skyrim Special Edition</b><br />
  <sub>Um fork independente de Skyrim Together Reborn projetado para manter missões, NPCs, combate, cadáveres e inventários coerentes em sessões multiplayer longas — com validação nativa em Skyrim SE 1.7.104.0, épocas de posse e Modo Protagonista obrigatório.</sub>
</p>

<p align="center">
  <a href="README.md"><b>English</b></a> ·
  <a href="#-início-rápido">Início Rápido</a> ·
  <a href="#-arquitetura-e-modelo-de-sincronização">Arquitetura</a> ·
  <a href="#-configuração-do-servidor">Configuração</a> ·
  <a href="#-compilando-do-código-fonte">Compilar</a> ·
  <a href="#-testes-e-validação-nativa">Testes</a> ·
  <a href="#-perguntas-frequentes-faq">FAQ</a> ·
  <a href="ROADMAP.md">Roadmap</a>
</p>

<br />

* **Cooperativo com Modo Protagonista**: O Modo Protagonista obrigatório no servidor mantém o avanço das missões compartilhadas sob autoridade do líder do grupo, enquanto os companheiros exploram, lutam, saqueiam e negociam livremente.
* **Combate e Cadáveres Autoritativos**: Aplicação de morte guiada pelo proprietário, mortes seguras com 3D ausente e convergência física de ragdolls Havok mantêm inimigos mortos no chão, visíveis e saqueáveis no mesmo ponto para todos os jogadores.
* **Identidade e Inventário Causais**: Rastreamento causal de inventário com recibos revisionados, proteção de identidade de atores temporários (`NativeInstanceId`) e épocas de posse eliminam ações atrasadas, jogadores invisíveis após perda de spawn e deriva silenciosa de estado.
* **Comprovado ao Vivo no Skyrim 1.7.104.0**: Cada avanço passa por testes unitários C++ (`TPTests`), suíte headless com falhas de rede e soak (`TestLab`), revisão independente de engenharia e certificação automatizada com dois clientes reais (`ENVL`).

<br />

<details>
<summary>📖 <strong>Índice</strong></summary>
<br />

* [➤ Status Atual](#-status-atual)
* [➤ O Que Torna o Everbound Diferente](#-o-que-torna-o-everbound-diferente)
* [➤ Início Rápido](#-início-rápido)
  * [Pré-requisitos](#pré-requisitos)
  * [1. Instalar Cliente e Servidor](#1-instalar-cliente-e-servidor)
  * [2. Configurar e Iniciar o Servidor Dedicado](#2-configurar-e-iniciar-o-servidor-dedicado)
  * [3. Abrir o Jogo e Conectar](#3-abrir-o-jogo-e-conectar)
* [➤ Arquitetura e Modelo de Sincronização](#-arquitetura-e-modelo-de-sincronização)
* [➤ Configuração do Servidor](#-configuração-do-servidor)
* [➤ Compilando do Código-Fonte](#-compilando-do-código-fonte)
  * [Alvos de Build](#alvos-de-build)
* [➤ Testes e Validação Nativa](#-testes-e-validação-nativa)
* [➤ Compatibilidade e Limitações Conhecidas](#-compatibilidade-e-limitações-conhecidas)
* [➤ Central de Documentação](#-central-de-documentação)
* [➤ Perguntas Frequentes (FAQ)](#-perguntas-frequentes-faq)
* [➤ Contribuição e Governança](#-contribuição-e-governança)
* [➤ Atribuição e Licença](#-atribuição-e-licença)

</details>

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-status-atual)

## ➤ Status Atual

> [!NOTE]
> **Marco Ativo · Finalização do Everbound v1.0**
>
> Os lotes centrais de confiabilidade (épocas de posse, recuperação de identidade de atores temporários, combate autoritativo e convergência de ragdolls de cadáveres, Modo Protagonista obrigatório, lotes limitados de facções e desligamento gracioso) já estão integrados em `everbound-dev` e validados ao vivo com dois clientes reais de Skyrim SE **1.7.104.0** (incluindo soak cooperativo multi-zona de 10 minutos).
>
> **Restante antes do freeze do Release Candidate v1.0:** integração do protocolo transacional de duas pontas para inventário (`ADR-0017`, encerrando a duplicação em saque simultâneo `P-INV-2`) e certificação final no pacote RC congelado.
>
> [Matriz de Finalização v1.0](docs-everbound/EVERBOUND-V1-FINALIZATION-MATRIX.md) · [Checklist de Release](docs-everbound/RELEASE-CHECKLIST-1.0.md) · [Pendências em Jogo](docs-everbound/PENDENTE-INGAME.md) · [Versões (Releases)](https://github.com/Luudzy/SkyrimEverbound/releases)

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-o-que-torna-o-everbound-diferente)

## ➤ O Que Torna o Everbound Diferente

<table>
  <tr>
    <td width="224" align="center">
      <img src="branding/readme-protagonist.jpg" alt="Dois viajantes estudam um mapa à luz de uma lamparina" width="208" />
    </td>
    <td>
      <strong>Modo Protagonista (Sempre Ativo)</strong><br />
      O líder do grupo detém a autoridade narrativa para avançar estágios de missões compartilhadas, enquanto os companheiros exploram, lutam, negociam e interagem normalmente. A aplicação no servidor impede que atualizações de convidados dessincronizem ou travem a campanha e protege quests <code>RunOnce</code> concluídas e cenas individuais (como o Portão Norte de Riften <code>0xAA0B3</code>).<br />
      <a href="docs-everbound/REQ-PROTAGONISTA-E-SYNC.md">Projeto e regras do modo →</a>
    </td>
  </tr>
  <tr>
    <td width="224" align="center">
      <img src="branding/readme-quest-npcs.jpg" alt="Um guarda solitário sob um arco de pedra coberto de neve" width="208" />
    </td>
    <td>
      <strong>NPCs, Combate e Cadáveres Coerentes</strong><br />
      NPCs criados por missões compartilham identidade canônica, jogadores remotos se recuperam automaticamente de falhas de spawn temporário sem precisar atravessar portas, golpes de não-donos respeitam a autoridade de morte do proprietário, NPCs essenciais entram em bleedout sem morrer nem deslizar deitados, e ragdolls remotos convergem para o repouso do dono para que o corpo visual e o ponto de saque fiquem alinhados.<br />
      <a href="docs-everbound/EVB-QER-MQ104.md">Registro de Entidades de Missão →</a> · <a href="docs-everbound/EVB-ATLAS-NATIVO-1.7.104.md">Atlas Nativo 1.7.104.0 →</a>
    </td>
  </tr>
  <tr>
    <td width="224" align="center">
      <img src="branding/readme-inventory.jpg" alt="Um baú aberto guarda um manto dobrado e luvas de couro" width="208" />
    </td>
    <td>
      <strong>Inventário Causal e Equipamentos</strong><br />
      Mutações de inventário utilizam IDs causais ordenados, recibos de correção revisionados, controle de admissão no transporte e reconciliação de equipamento ao carregar o 3D dos atores. As transferências atômicas entre origem e destino (<code>ADR-0017</code>) estão em integração final para garantir conservação estrita em saques simultâneos.<br />
      <a href="docs-everbound/EVB-INV-transacao-inventario.md">Projeto de transações de inventário →</a>
    </td>
  </tr>
</table>

### Destaques de Confiabilidade

| Problema Comum no Co-op de Skyrim | Como o Everbound Resolve |
| --- | --- |
| **Cadáveres flutuando ou impossíveis de saquear no P2** | Translada corpos rígidos Havok e âncora da referência para a posição final do proprietário (`STAB-026`) |
| **Jogador remoto invisível até interagir com uma porta** | Preserva `NativeInstanceId` durante reuso de FormID e retenta spawns deferidos automaticamente (`S1` / `BUG-05`) |
| **Inimigos mortos "em pé" ou NPCs essenciais quebrados** | Morte autoritativa do dono + checagem de 3D/High-process + clamp de vida em essenciais remotos (`#645`) |
| **Convidado quebrando ou avançando missões sem querer** | Modo Protagonista obrigatório no servidor + proteção `RunOnce` + exclusão de cenas individuais |
| **Pacotes antigos sobrescrevendo após troca de posse** | Cerca monotônica `OwnershipEpoch` em cliente e servidor + lotes limitados de facções e ações |
| **Travamentos e encerramentos abruptos do servidor** | Proteção de lock `ExtraDataList` (`#937`), guarda em `LoadCell` e aviso gracioso de `/quit` em 500 ms |

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-início-rápido)

## ➤ Início Rápido

### Pré-requisitos

| Requisito | Alvo Suportado |
| --- | --- |
| **Jogo** | **Skyrim Special Edition `1.7.104.0`** na Steam (instalação limpa recomendada; Anniversary Upgrade não é obrigatório) |
| **Address Library** | [Address Library para SKSE Plugins](docs/COMPATIBILITY.md) correspondente (`versionlib-1-7-104-0.bin`) |
| **Sistema do Cliente** | Windows 10 / 11 x64 |
| **Sistema do Servidor** | Windows x64 ou Linux (`amd64` / `arm64`) |
| **Saves** | **Use sempre saves descartáveis / perfis isolados** ao testar builds de pré-lançamento |

> [!TIP]
> Nunca misture binários de Skyrim Together Reborn e Skyrim Everbound no mesmo diretório ou perfil. Faça backup dos seus saves pessoais antes de testar qualquer versão multiplayer. Consulte o [Guia de Operação e Rollback](docs-everbound/EVB-GUIA-BETA-OPERACAO-E-ROLLBACK.md).

### 1. Instalar Cliente e Servidor

Baixe o pacote jogável correspondente em [GitHub Releases](https://github.com/Luudzy/SkyrimEverbound/releases) (ou [compile do código-fonte](#-compilando-do-código-fonte)). Cliente e servidor exigem **identidade de build exata** — atualize ambos sempre juntos.

### 2. Configurar e Iniciar o Servidor Dedicado

Gere a configuração padrão em uma pasta isolada e inicie o servidor dedicado:

```powershell
# Gerar um modelo limpo de STServer.ini (opcional)
.\SkyrimTogetherServer.exe --generate-config

# Iniciar o servidor (porta UDP padrão 10578, Modo Protagonista sempre ativo)
.\SkyrimTogetherServer.exe
```

Digite `/quit` no console do servidor para enviar o aviso de encerramento gracioso (janela de 500 ms) aos jogadores conectados e sair com código `0`.

### 3. Abrir o Jogo e Conectar

```powershell
# Iniciar Skyrim SE através do launcher do Everbound
.\SkyrimTogether.exe --exePath "C:\Caminho\Para\Skyrim Special Edition\SkyrimSE.exe"
```

1. Carregue um save limpo para cooperativo (ou use `coc` em uma célula limpa ao realizar testes).
2. Abra a interface no jogo (**Ctrl Direito** / **F2**) e conecte-se ao IP e porta (`10578`) do servidor.
3. Crie um grupo — o líder assume o papel de **Protagonista** para a progressão das missões compartilhadas.

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-arquitetura-e-modelo-de-sincronização)

## ➤ Arquitetura e Modelo de Sincronização

O Everbound mantém uma **simulação autoritativa nos clientes** combinada a um **servidor dedicado leve de validação e repasse** (o servidor nunca simula física Havok nem o motor do Skyrim):

```mermaid
flowchart LR
    subgraph LeaderClient["Cliente do Líder (Windows x64)"]
        LSim["Skyrim SE 1.7.104.0 Nativo\nHooks · Havok · ECS (entt)"]
    end

    subgraph DedicatedServer["Servidor Dedicado (Win x64 / Linux)"]
        Auth["Identidade de Build & Protocolo"]
        World["Modelo de Mundo · Épocas de Posse\nCerca Protagonista · Estado de Inventário"]
    end

    subgraph CompanionClient["Cliente do Companheiro (Windows x64)"]
        CSim["Skyrim SE 1.7.104.0 Nativo\nRéplicas Remotas · Convergência de Ragdoll"]
    end

    LSim -->|"Quests Autoritativas\n+ Estado dos Atores Possuídos"| Auth
    Auth --> World
    World -->|"Broadcasts Notify* Validados\n(Cercados por Época e Revisão)"| CSim
    CSim -->|"Jogador Próprio + NPCs Locais\n(Mutações de Quest de Convidado Ignoradas)"| Auth

    classDef protagonist fill:#4a3928,stroke:#ab8959,color:#fff4e5
    classDef server fill:#1e2d3d,stroke:#718299,color:#eef3f8
    classDef companion fill:#25374a,stroke:#718299,color:#eef3f8
    class LSim protagonist
    class Auth,World server
    class CSim companion
```

* **Autoridade Narrativa ≠ Posse de Simulação**: Apenas o líder do grupo avança missões compartilhadas, enquanto NPCs e criaturas são simulados pelo cliente que detém sua posse no momento (transferida de forma segura em transições de célula via `OwnershipEpoch`).
* **Validação de Clientes Não Confiáveis**: O servidor valida sessão, versão de protocolo, capabilities, épocas de posse, escopo e orçamentos de pacote antes de alterar ou repassar estado compartilhado.
* **Sem Dependência de CommonLibSSE (`ADR-0011`)**: As estruturas do motor vivem em cabeçalhos próprios em `Code/client/Games/Skyrim/**` fixados por `static_assert(offsetof(...))` / `sizeof`, resolvendo funções exclusivamente via Address Library.

Para aprofundamento técnico, consulte [ARCHITECTURE.md](docs/ARCHITECTURE.md) e [NETWORK.md](docs/NETWORK.md).

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-configuração-do-servidor)

## ➤ Configuração do Servidor

Principais opções de `config/STServer.ini` (conferidas diretamente em `Code/server/`):

| Opção | Tipo | Padrão | Descrição |
| --- | --- | --- | --- |
| `uPort` | `uint16` | `10578` | Porta UDP para conexões dos clientes (GameNetworkingSockets). |
| `sPassword` | `string` | `""` | Senha opcional para entrada no servidor. |
| `sLogLevel` | `string` | `info` | Nível de log do servidor (`trace`, `debug`, `info`, `warn`, `err`). |
| `Gameplay:bProtagonistMode` | `bool` | **`true` (obrigatório)** | **Obrigatório no Everbound 1.0.** Mesmo se um arquivo legado definir `false`, o servidor normaliza para `true` na inicialização para garantir autoridade do líder nas quests. |
| `Gameplay:bAutoPartyJoin` | `bool` | `true` | Insere jogadores automaticamente no grupo ativo em servidores privados quando há apenas um grupo. |
| `Gameplay:bEnableItemDrops` | `bool` | `false` | *(Experimental)* Replica itens soltos no chão pelos jogadores. Desativado por padrão; drops permanecem locais a menos que habilitado explicitamente. |
| `Gameplay:bEnableMiscQuestSync` | `bool` | `false` | *(Experimental)* Sincroniza missões diversas (*miscellaneous*). Fora do perfil certificado v1.0. |
| `Gameplay:bSyncPlayerCalendar` | `bool` | `false` | *(Experimental)* Sincroniza calendário/passagem de dias do jogador (pode interferir em timers de quests). |

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-compilando-do-código-fonte)

## ➤ Compilando do Código-Fonte

**Requisitos:** Windows 10/11 x64, Visual Studio 2022 (MSVC C++20), [xmake 3.x](https://xmake.io/), Git (com submódulos `Libraries/Tilted*`) e Node.js + `pnpm` para a UI Angular do overlay.

```powershell
# 1. Clonar com submódulos
git clone --recursive https://github.com/Luudzy/SkyrimEverbound.git
cd SkyrimEverbound

# 2. Configurar e compilar cliente C++, launcher, servidor e testes
xmake f -m releasedbg -y
xmake -y

# 3. Compilar e empacotar a UI Angular do overlay (opcional se usar assets prontos)
cd Code/skyrim_ui
pnpm install
pnpm deploy:production
cd ../..

# 4. Reunir binários em distrib/
xmake install -o distrib
```

### Alvos de Build

| Alvo | Saída | Descrição |
| --- | --- | --- |
| `SkyrimImmersiveLauncher` | `SkyrimTogether.exe` | Launcher imersivo com `SkyrimTogetherClient` linkado |
| `SkyrimTogetherServer` | `STServer.dll` | Biblioteca do servidor dedicado (Windows x64 e Linux `amd64`/`arm64`) |
| `SkyrimServerRunner` | `SkyrimTogetherServer.exe` | Executável de console do servidor dedicado |
| `ImmersiveElf` | `EarlyLoad.dll` | Carregador inicial do launcher |
| `TPProcess` | `TPProcess.exe` | Processo auxiliar do overlay CEF |
| `TPTests` | `TPTests.exe` | Suíte C++ Catch2 de regressões unitárias e protocolo |

Consulte [DEVELOPMENT.md](docs/DEVELOPMENT.md) para build do servidor Linux, geração da solução Visual Studio (`xmake project -k vsxmake`) e utilitários da Address Library (`Tools/Scripts/addrlib.py`).

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-testes-e-validação-nativa)

## ➤ Testes e Validação Nativa

O Everbound separa rigorosamente **verificação offline** de **certificação nativa em runtime** — compilar ou passar em testes unitários nunca substitui provar o comportamento dentro do Skyrim:

```powershell
# Nível 1 — Testes Unitários C++ e Contratos de Protocolo (Catch2)
xmake build TPTests Console_Tests Resources_Tests
xmake run TPTests

# Nível 2 — Servidor, Protocolo e Soaks Headless (TestLab)
cd testlab
.\.venv\Scripts\python.exe -m pytest tests
```

| Nível de Verificação | Ferramentas | O Que Comprova |
| --- | --- | --- |
| **Nível 1 · Unitário e ABI** | `TPTests`, `Console_Tests`, `Resources_Tests` | Políticas de guarda, épocas de posse, vetores wire congelados, máquina de estados causal de inventário e layouts `static_assert` |
| **Nível 2 · Integração Headless** | `testlab` + `everbound_headless` | Servidor real com 2/4/8 clientes headless, perda/jitter/reordenação de pacotes, reinícios e soaks de 5 min |
| **Nível 3 · Nativo ao Vivo (`ENVL`)** | 2 clientes isolados de Skyrim SE `1.7.104.0` + DevBench | Convergência de ragdoll, combate, quests, inventário, reconexão, `/quit`, soak de 10 min e guarda de integridade de saves/registro |

Veja [TESTING.md](docs/TESTING.md) e [ENGINEERING-REVIEW.md](docs-everbound/ENGINEERING-REVIEW.md) para os critérios completos de aceite.

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-compatibilidade-e-limitações-conhecidas)

## ➤ Compatibilidade e Limitações Conhecidas

* **Runtime Alvo Certificado**: Steam Skyrim SE **`1.7.104.0`** (Windows x64). A configuração de build para **`1.6.1170`** (`TP_SKYRIM_1_6_1170`) é preservada no código-fonte, mas não é o alvo principal de validação em runtime.
* **Foco Inicial em Campanhas de Dois Jogadores**: A certificação nativa ao vivo prioriza sessões cooperativas de dois jogadores no Windows x64. Testes headless cobrem até 8 clientes, o que não equivale a certificação nativa de gameplay com 8 jogadores.
* **Limites Explícitos de Escopo da v1.0**:
  * **Objetos soltos de física Havok (*clutter*)** (carroças, pratos e itens livres no cenário) permanecem locais por cliente (`POST-V1`).
  * **Drops replicados no chão** (`Gameplay:bEnableItemDrops`) são experimentais e vêm **desativados por padrão**.
  * **Persistência durável de mundo entre reinícios** (`ADR-0012`) fica para além da v1.0; o servidor oferece desligamento e reinício limpos.
  * **Mods de terceiros**: Nenhuma lista de mods é pré-certificada; consulte [COMPATIBILITY.md](docs/COMPATIBILITY.md) e [KNOWN_ISSUES.md](docs/KNOWN_ISSUES.md).

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-central-de-documentação)

## ➤ Central de Documentação

| Documento | Finalidade |
| --- | --- |
| [ROADMAP.md](ROADMAP.md) | Plano de marcos e objetivos de qualidade |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Hooks nativos, ECS e modelo de posse cliente/servidor |
| [docs/NETWORK.md](docs/NETWORK.md) | Versões de protocolo, capabilities, opções do servidor e banda |
| [docs/PROTOCOL-CONTRACT-MATRIX.md](docs/PROTOCOL-CONTRACT-MATRIX.md) | Matriz de contratos wire e versionamento |
| [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md) | Requisitos de runtime, níveis de suporte e fluxo de validação de mods |
| [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) | Toolchain, comandos xmake e fluxo de engenharia reversa |
| [docs/TESTING.md](docs/TESTING.md) | TPTests, TestLab, soaks headless e gates de release |
| [docs/KNOWN_ISSUES.md](docs/KNOWN_ISSUES.md) | Limitações confirmadas e contornos conhecidos |
| [docs-everbound/EVB-GUIA-BETA-OPERACAO-E-ROLLBACK.md](docs-everbound/EVB-GUIA-BETA-OPERACAO-E-ROLLBACK.md) | Operação beta, perfis isolados e checklist de rollback |
| [docs-everbound/EVB-ATLAS-NATIVO-1.7.104.md](docs-everbound/EVB-ATLAS-NATIVO-1.7.104.md) | Contratos verificados e desmontagem da Address Library 1.7.104.0 |
| [docs-everbound/ENGINEERING-REVIEW.md](docs-everbound/ENGINEERING-REVIEW.md) | Protocolo de revisão independente e critérios de aprovação |

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-perguntas-frequentes-faq)

## ➤ Perguntas Frequentes (FAQ)

<details>
<summary><strong>Qual é a diferença do Skyrim Everbound para o Skyrim Together Reborn?</strong></summary>
<br />
O Everbound é um fork independente baseado no Skyrim Together Reborn v1.8.4 focado estritamente em <strong>confiabilidade de campanha e consistência cooperativa</strong>, em vez de expandir indefinidamente o escopo. Ele tem como alvo o Skyrim SE 1.7.104.0, mantém o Modo Protagonista obrigatório para proteger missões, adiciona épocas de posse e rastreamento de identidade de atores temporários, converge ragdolls de cadáveres para a posição de repouso do dono e exige revisão independente e testes reais com dois clientes antes da liberação.
</details>

<details>
<summary><strong>Os companheiros conseguem jogar normalmente com o Modo Protagonista ligado?</strong></summary>
<br />
Sim. O Modo Protagonista restringe apenas o avanço autoritativo dos estágios das missões compartilhadas ao líder do grupo. Os companheiros podem explorar, combater, saquear baús e cadáveres, usar mercadores/comércio e jogar normalmente sem risco de quebrar a progressão da campanha.
</details>

<details>
<summary><strong>O Everbound funciona com plugins SKSE e mods?</strong></summary>
<br />
O Everbound é um launcher imersivo (não um plugin SKSE) e carrega o SKSE automaticamente quando presente para que outros plugins continuem funcionando. Contudo, apenas o perfil limpo de Skyrim SE 1.7.104.0 + Address Library faz parte da certificação da v1.0. Siga o fluxo de validação de um mod por vez descrito em <a href="docs/COMPATIBILITY.md">COMPATIBILITY.md</a>.
</details>

<details>
<summary><strong>Posso hospedar o servidor dedicado no Linux e jogar no Windows?</strong></summary>
<br />
Sim. O cliente e o launcher são exclusivos de Windows x64, enquanto o servidor dedicado compila e executa tanto em Windows x64 quanto em Linux (<code>amd64</code> e <code>arm64</code>). Garanta apenas que servidor e clientes usem exatamente a mesma versão de build do Everbound.
</details>

<details>
<summary><strong>Por que os drops de itens no chão vêm desativados por padrão?</strong></summary>
<br />
A replicação de itens soltos no chão (<code>Gameplay:bEnableItemDrops</code>) permanece experimental pois referências de chão ainda podem divergir visualmente entre clientes. Para compartilhar itens de forma confiável, utilize baús/contêineres ou cadáveres. Caso queira testar, a opção pode ser ativada em <code>STServer.ini</code>.
</details>

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-contribuição-e-governança)

## ➤ Contribuição e Governança

Contribuições focadas em estabilidade, contratos nativos do motor, testes e documentação são bem-vindas. Antes de abrir um pull request, consulte:

* [CONTRIBUTING.md](CONTRIBUTING.md) — Convenções de branch, expectativas de teste e evidências em PRs
* [CODE_GUIDELINES.md](CODE_GUIDELINES.md) — Estilo C++20, regras sem exceções e convenções de hooks
* [docs-everbound/ENGINEERING-REVIEW.md](docs-everbound/ENGINEERING-REVIEW.md) — Requisitos de revisão independente de engenharia
* [SECURITY.md](SECURITY.md) — Política de divulgação responsável de vulnerabilidades
* [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md) — Código de conduta da comunidade

[![-----------------------------------------------------](branding/divider-nordic.svg)](#-atribuição-e-licença)

## ➤ Atribuição e Licença

O Skyrim Everbound é construído sobre o [TiltedEvolution](https://github.com/tiltedphoques/TiltedEvolution), da equipe **Tilted Phoques** e dos colaboradores do **Skyrim Together**.

Licenciado sob a **[GNU General Public License v3.0 ou posterior (GPL-3.0-or-later)](LICENSE)**. Veja [docs/ATTRIBUTION.md](docs/ATTRIBUTION.md) para créditos de terceiros e atribuições do projeto original.

<p align="right"><a href="#top">↑ Voltar ao topo</a></p>
