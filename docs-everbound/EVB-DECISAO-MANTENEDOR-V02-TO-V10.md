# EVB-DECISION · Pacote Final de Evidências e Checklist de Decisão do Mantenedor (`N60`–`N64`)

**Branch:** `everbound-dev`  
**Programa:** `NEON-MASTER-PROGRAM.md` (`N01`–`N64`)  
**Estado de Release / Milestone:** **v0.2 Engine Integration Gate ABERTO** — nenhum milestone avançado, nenhuma release declarada e nenhum merge para `main` realizado sem aprovação explícita do mantenedor.

---

## 1. Resumo executivo do que foi concluído e verificado (escopo offline + smoke 1.7.104.0)

1. **Segurança nativa, ciclo de vida e `EngineBridge` (`N15`–`N23`):**
   - Atlas nativo consolidado da 1.7.104.0 (`EVB-ATLAS-NATIVO-1.7.104.md`), mantendo hook `37175` proibido e CommonLibSSE recusado (ADR-0011).
   - `ActorBindingTracker` protegendo morte/respawn, montaria, teleporte, equipamento reentrante, projéteis, casts/interrupções de magia e atualização de actor values (`std::isfinite` + faixa + re-resolução).
   - `PlayerService` corrigido contra `SetGodMode(true)`/fade presos em desconexão durante respawn, cobrança duplicada de ouro em `NotifyPlayerRespawn` e desreferências nulas.
   - `ActorLifecycleModel.h` + `TPTests "[actor.lifecycle]"` formalizando proveniência, separação `InterestStreamOut` vs `CanonicalDelete`, épocas monotônicas `A→B→C→A`, adiamento sem dono elegível e distinção Draugr em emboscada (`sitSleepState != 0`) vs morte confirmada.
2. **Simulação de atores, Modo Protagonista e Quests (`N27`–`N37`):**
   - Contratos 1.7.104.0 de dragão/mobília/carruagem/ragdoll (`EVB-ENG-06` e `EVB-ENG-08`), incluindo `MiddleProcess::occupiedFurniture (+0x208)` e `TESFurnitureEvent (+0x00/+0x08/+0x10)` com `static_assert` e recuperação de assento obsoleto em `1500 ms`.
   - Contrato 1.7.104.0 de commit de diálogo (`EVB-ENG-07`) + `DialogueGuard` + piloto opt-in `TP_PROTAGONIST_DIALOGUE_BLOCK=1` (desligado por padrão).
   - Catálogo estrutural completo da campanha principal (`EVB-QER-CATALOGO-CAMPANHA.md`, 32 quests) provando que apenas `MQ101`, `MQ104` (piloto QER ativo), `MQ201` e `MQ201Malborn` criam `NPC_` via `ALCO`.
   - `QuestService` migrado para `RunnerService::CaptureSession()` + `QueueForSession(cSession, ...)` com log de rejeição.
3. **Confiabilidade, memória, rede e escalabilidade (integração Codex Lotes 1 e 2 + Principal):**
   - `DeferredTaskQueue` com orçamento e contabilidade por tempo de vida de captura; `EquipmentDispatchState` RAII; `InventorySnapshotRevision` por binding; freeze de transferências no shutdown do `GameServer`; broadcast serialize-once (**8,77×**); batching 255-objetos; `LatestActionCache` compactação `>= 4 KiB`; correção de leak em `BehaviorVar`; telemetria `/replicationstats` e `/allocatorstats` (mimalloc); proxy UDP com falhas seeded e perfis `2..8` clientes × `32..128` atores.
4. **Governança, persistência, portabilidade e operações (`N43`, `N50`–`N59`):**
   - `ADR-0012-persistencia-e-recuperacao.md` publicado (`N44`/`N45` aguardando aprovação).
   - `EVB-QA-MATRIZ-ACEITACAO.md` (`QA-001`..`QA-014` + `N01`–`N64`), `EVB-GUIA-BETA-OPERACAO-E-ROLLBACK.md` e `EVB-CANDIDATE-MANIFEST.md` com SHA-256 exatos.
   - Portabilidade Linux verificada (`Code/server/**` e `Code/encoding/**` sem APIs Win32 descobertas).
   - Exclusões explícitas preservadas: `ESLoader_Tests` e `TiltedReverse_Tests` em `KNOWN-FAIL` (`docs/TESTING.md`); `test_origin_inventory_correction_survives_two_clamped_operations_in_one_budget_window` em `xfail` documentado; `agent/glm-tooling` (`4b96c3aa`) mantido isolado sem merge.

---

## 2. O que permanece GENUINAMENTE BLOQUEADO por execução humana / runtime real (`N12`–`N14`, `N38`, `N49`, `N61`–`N62`)

Nenhuma etapa abaixo pode ser simulada por testes headless ou declarada concluída sem execução real:

1. **Fechamento do Gate v0.2 Engine Integration (`N12`–`N14`):**
   - [ ] Abrir cliente Steam e repetir smoke de 2 clientes (`-EquipmentPilot`) no candidato final alinhado em `EverboundQATest` (`backup=2074 live=2074`).
   - [ ] Criar save descartável `.ess` dentro de `EverboundQATest/saves` (`coc qasmoke`) e executar sessão interativa de 2 clientes: entrada no mundo, party, movimento bidirecional, equipamento bidirecional, saque simultâneo, troca de célula, transferência de dono, reconexão e `/quit` com jogadores ativos.
   - [ ] Executar matriz comparativa **V0 (upstream `54b3a858`) / V1 (legado) / V2 (`-EquipmentPilot`)** de 10 min com métricas reais de frame time, CPU, RSS/private bytes, preflight positivo/negativo e evidência de `ActorBindings`.
2. **Certificação de campanha e escopo beta (`N38`, `N52`, `N56`, `N59`):**
   - [ ] Executar matriz `QA-001`..`QA-014` com 2 jogadores reais (incluindo `MQ104` dragão + `P04-1`..`P04-3` diálogo protagonista + carruagem/mobília + combate/respawn) e gameplay representativo de 4–8 jogadores.
   - [ ] Executar build e verificação do servidor Linux (amd64/arm64) em CI ou host Linux alvo (`N54`/`N61`).
3. **Requisitos mínimos de liberação v1.0 (`N62`–`N63`):**
   - [ ] **12 horas ininterruptas** de gameplay real com 2 jogadores sem crash confirmado do mod nem crescimento descontrolado de memória/filas.
   - [ ] **24 horas contínuas** de soak do servidor dedicado com churn representativo e sem vazamento/exaustão de recursos.
   - [ ] Zero duplicação/perda confirmada em transferências de inventário em jogo e zero corrupção de saves testados.

---

## 3. Licenciamento, atribuição e higiene de artefatos (`N57` / `N63`)

- Código derivado de Skyrim Together Reborn (`GPL-3.0`, créditos upstream preservados no histórico Git e arquivos de licença).
- Nenhum ativo proprietário da Bethesda (`Skyrim.esm`, scripts `.pex`, executáveis do jogo), save pessoal (`2074/2074` preservados fora dos pacotes), credencial ou minidump incluído nos commits ou manifestos.

---

## 4. Blocos de Decisão do Mantenedor (`N64`)

| Decisão | Pré-requisito | Estado | Assinatura / Data |
|---|---|---|---|
| **Aprovar Gate Engine Integration v0.2 → iniciar v0.3** | Conclusão dos itens da Seção 2.1 (`N12`–`N14`) | **PENDENTE** | `________________` |
| **Aprovar ADR-0012 para implementar persistência (`N44`–`N45`)** | Gate v0.2 fechado + revisão de `ADR-0012` | **PENDENTE** | `________________` |
| **Aprovar congelamento de Beta Público (`N56`–`N59`)** | Zero P0/P1 abertos no escopo anunciado + matriz `QA-001`..`QA-014` | **PENDENTE** | `________________` |
| **Aprovar Release v1.0 Stable (`N60`–`N64`)** | 12 h 2-player + 24 h server soak + CI Linux + revisão final | **PENDENTE** | `________________` |
