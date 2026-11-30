<div align="center">

# 🐉 Skyrim Everbound

### *Um mundo. Muitas aventuras.*

**Um fork de Skyrim Together Reborn focado em estabilidade, para campanhas cooperativas confiáveis.**

[![Status](https://img.shields.io/badge/status-pr%C3%A9--alpha-orange?style=for-the-badge)](ROADMAP.md)
[![Jogo](https://img.shields.io/badge/Skyrim_SE-1.7.104-8a2be2?style=for-the-badge)](docs/COMPATIBILITY.md)
[![Plataforma](https://img.shields.io/badge/cliente-Windows_x64-0078d4?style=for-the-badge)](docs/DEVELOPMENT.md)
[![Licen%C3%A7a](https://img.shields.io/badge/licen%C3%A7a-GPL--3.0--or--later-brightgreen?style=for-the-badge)](docs/ATTRIBUTION.md)
[![Base](https://img.shields.io/badge/base-TiltedEvolution_v1.8.4-informational?style=for-the-badge)](https://github.com/tiltedphoques/TiltedEvolution)

[🇬🇧 English](README.md) · [🗺️ Roadmap](ROADMAP.md) · [🏗️ Arquitetura](docs/ARCHITECTURE.md) · [🧪 Testes](docs/TESTING.md) · [🤝 Contribuir](CONTRIBUTING.md)

</div>

---

> [!WARNING]
> **Pré-alpha.** O Everbound está em desenvolvimento ativo. Tudo o que está descrito aqui foi verificado **offline** (testes unitários e um cliente headless em loopback). **Nada foi validado dentro do jogo ainda.** Não use versões experimentais no seu único save.

## ✨ O que é o Everbound?

O Skyrim Together permite que amigos compartilhem um mundo de Skyrim. Em campanhas longas ele ainda pode duplicar NPCs, perder itens, travar quests ou dessincronizar. **O Everbound mantém a liberdade do original e o torna confiável**: toda mudança é mensurável, reproduzível e reversível, e a estabilidade vem sempre antes de funcionalidades novas.

| | |
|---|---|
| 🛡️ **Estabilidade primeiro** | Correção da causa raiz, não remendos; leitura de rede endurecida; sem falhas silenciosas. |
| 🧭 **Modo Protagonista** | O host conduz a história; os convidados seguem livres para explorar, lutar e comerciar. |
| 🆔 **Entidades canônicas** | Uma identidade por ator criado por quest, não importa quantos clientes criem uma cópia local. |
| 🔁 **Épocas de posse** | Eventos antigos ou forjados de um ex-simulador são rejeitados, nunca reaplicados. |
| 🧪 **Evidência, não promessa** | Laboratório de testes headless, fuzzing de protocolo e registro escrito de cada achado. |

## 🧭 Modo Protagonista

Uma campanha cooperativa tem **uma só história**, mas todos jogam ao mesmo tempo. O Everbound separa três coisas que antes eram misturadas:

```mermaid
flowchart LR
    H["👑 Host / Protagonista<br/><b>autoridade narrativa</b><br/>estágios de quest, escolhas da história"]
    G["🧑‍🤝‍🧑 Convidado / Companheiro<br/>explora · luta · comercia · ouve"]
    S{{"🖥️ Servidor dedicado<br/><b>identidade canônica</b><br/>entidades · épocas de posse"}}
    W(["🌍 Autoridade de simulação<br/>quem está com o ator carregado"])
    H -- "avança a história" --> S
    G -- "jogo independente" --> S
    S -- "estado compartilhado das quests" --> G
    S <-- "quem simula qual NPC" --> W
```

- **Autoridade narrativa** → o líder do grupo (host). Atualizações de quest vindas de convidados são rejeitadas pelo servidor.
- **Autoridade de simulação** → o cliente que está com o ator carregado; pode passar de um jogador a outro sem mudar a história.
- **Identidade canônica** → o id único e estável da entidade no servidor, independente da referência local de qualquer cliente.

Convidados mantêm comerciantes, serviços, combate e exploração livre. Ative com `Gameplay:bProtagonistMode=true`.

## 🆔 Registro de Entidades de Quest (QER)

Alguns atores de quest, como os soldados de Whiterun em *Dragon Rising* (MQ104), são **criados separadamente por cada cliente** que executa a quest. Isso gerava guardas duplicados. O registro dá a eles uma só identidade:

```mermaid
sequenceDiagram
    participant Host
    participant Servidor
    participant Convidado
    Host->>Servidor: registra o alias "Soldier1" (quest MQ104)
    Servidor-->>Host: entidade canônica #A, você é o dono
    Convidado->>Servidor: registra o alias "Soldier1" (cópia local própria)
    Servidor-->>Convidado: entidade #A, você segura uma réplica
    Note over Servidor: chave = quest + alias + instância da quest + geração<br/>nunca só a base do NPC, o nome ou o FormID local
```

Verificado contra os dados reais da quest (aliases que *criam* uma referência versus atores únicos persistentes): um ator morto que renasce vira uma **nova geração** e uma quest reiniciada abre uma **nova instância**. Detalhes: [ADR-0014](docs/adr/0014-quest-entity-registry.md) · [EVB-QER-MQ104](docs-everbound/EVB-QER-MQ104.md).

## 📡 Protocolo v3

- O handshake leva **versão de protocolo** e **bits de capacidade**.
- `DrawWeaponRequest` e `RequestActionEvents` levam a **época de posse** do remetente. Para clientes v3 ela é **obrigatória**: época omitida, zero ou obsoleta é rejeitada. Um cliente antigo é aceito só pela checagem do dono (política explícita).
- Leitores limitados para contagens e strings não confiáveis; fuzzing por mutação nos testes.
- Transações de inventário idempotentes (`OperationId`) e reconciliação adiada de snapshot e equipamento no cliente.

Veja o [protocolo de rede](docs/NETWORK.md).

## 📊 Situação

| Área | Estado |
|---|---|
| Endurecimento do servidor, protocolo v3, cercas de época | ✅ implementado, verificado offline |
| Adoção de ator dinâmico (guardas duplicados) | ✅ implementado, verificado offline |
| Registro de Entidades de Quest — piloto MQ104 | ✅ implementado, verificado offline |
| Reconciliação adiada de inventário e equipamento | ✅ implementado, **sem** validação em jogo |
| Modo Protagonista — lado do servidor | ✅ implementado, verificado offline |
| Modo Protagonista — controle de diálogo no cliente | 🚧 pesquisa (classificador de INFO pronto, sem bloqueio ainda) |
| Sincronização da cena e do pouso do dragão | 🚧 desenhado, não implementado |
| Sincronização de mobília e ragdoll | ⛔ bloqueado: ainda não há contratos nativos validados |
| Rejeição de pacote truncado ou malformado (N2) | ✅ decodificação estrita nas fábricas de mensagens, verificada offline |
| Validação em jogo | ⏳ aguardando a primeira sessão de dois jogadores no MQ104 |

Totais dos testes offline: **TestLab 67 passam / 2 ignorados**, **TPTests todos passam** (sem falhas esperadas).

## 🎯 Alvo de suporte

| Componente | Alvo (ainda não certificado) |
|---|---|
| Jogo | Skyrim Special Edition (Steam) **1.7.104** (1.6.1170 compila, mas não é validado) |
| Cliente | Windows x64 |
| Servidor dedicado | Windows e Linux x64 |
| Jogadores | 2 no início, de 2 a 8 na validação da v1.0 |
| Mods | Base limpa mais as dependências necessárias |

VR, Oldrim, consoles e listas de mods arbitrárias ficam fora do escopo inicial.

## 🚀 Como começar

Ainda **não existe versão do Everbound para jogar**. Para desenvolvedores:

```bash
# Windows x64, Visual Studio (MSVC v143 14.44) + xmake
xmake config -m releasedbg --skyrim_version=latest --vs_toolset=14.44
xmake -y                                             # cliente, servidor e testes unitários
powershell -File Tools/Scripts/run-unit-tests.ps1    # testes unitários independentes do Skyrim

# laboratório em loopback (servidor isolado + cliente headless, sem precisar do jogo)
cd testlab
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements.txt
.\.venv\Scripts\python.exe -m pytest
```

Instruções completas no [guia de desenvolvimento](docs/DEVELOPMENT.md). Jogadores devem ler a [compatibilidade](docs/COMPATIBILITY.md). Para o mod original veja a [wiki do upstream](https://wiki.tiltedphoques.com/tilted-online/).

## 🗺️ Roadmap

```mermaid
flowchart LR
    A["0.0.1<br/>Fundação"] --> B["0.1<br/>Estabilidade"] --> C["0.2<br/>Motor"] --> D["0.3<br/>Rede"] --> E["0.4<br/>Mundo"] --> F["0.5<br/>Quests"] --> G["0.6<br/>Combate · Inventário"] --> H["0.7<br/>Persistência"] --> I["0.9<br/>Beta público"] --> J["1.0<br/>Estável"]
```

Os marcos são liberados por **evidência**, não por data. Veja o [roadmap completo](ROADMAP.md).

## 📚 Documentação

| Documento | Para quê |
|---|---|
| [Roadmap](ROADMAP.md) | Marcos, dependências e critérios de liberação |
| [Arquitetura](docs/ARCHITECTURE.md) | Topologia atual e evolução proposta |
| [Desenvolvimento](docs/DEVELOPMENT.md) | Compilação, depuração e fluxo de Git |
| [Padrões de engenharia](docs/ENGINEERING.md) | Convenções de C++, motor e rede |
| [Testes](docs/TESTING.md) | Matriz de regressão e metas de qualidade |
| [Protocolo](docs/NETWORK.md) | Contratos de replicação, posse e recuperação |
| [ADRs](docs/adr/) | Decisões de arquitetura (EngineBridge, negociação de protocolo, QER…) |
| [Relatório QER MQ104](docs-everbound/EVB-QER-MQ104.md) | Desenho do piloto, auditoria e plano de teste em jogo |
| [Compatibilidade](docs/COMPATIBILITY.md) | Níveis de suporte e política de mods |
| [Backlog](docs/BACKLOG.md) | Triagem e tarefas de implementação |
| [Governança](docs/GOVERNANCE.md) | Responsabilidades e decisões |

## 🤝 Como contribuir

Comece por [CONTRIBUTING.md](CONTRIBUTING.md), siga as convenções de código herdadas e mantenha as mudanças pequenas e testáveis de forma independente. Problemas de segurança devem ser reportados em privado, como descrito em [SECURITY.md](SECURITY.md). O README original do upstream está preservado em [README.upstream.md](README.upstream.md).

## ⚖️ Créditos e licença

O Everbound é uma continuação independente do [TiltedEvolution](https://github.com/tiltedphoques/TiltedEvolution), da equipe Skyrim Together / Tilted Phoques e colaboradores. Os avisos de copyright, o histórico e a licença **GPL-3.0-or-later** do upstream são preservados; o código derivado deve cumpri-la. Veja [atribuição e licenciamento](docs/ATTRIBUTION.md). *The Elder Scrolls V: Skyrim* e marcas relacionadas pertencem a seus donos; não há afiliação nem endosso da Bethesda ou da equipe upstream. Este repositório não distribui nenhum asset do jogo.

<div align="center"><sub>Feito para que uma aventura compartilhada dure até os créditos finais. 🐉</sub></div>
