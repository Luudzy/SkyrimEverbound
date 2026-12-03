# EVB-QA · Matriz Viva de Aceitação (`QA-001`..`QA-014`) e Registro `N01`–`N64` (`N50`–`N52`)

**Escopo primário de certificação:** Skyrim Special Edition **1.7.104.0** (opção 1.6.1170 preservada sem reivindicação de certificação).  
**Baseline upstream:** Skyrim Together Reborn v1.8.4 (`54b3a858e228dc8807ed65bc3f9ac3c3f81b610d`).  
**Regra de evidência:** `OFFLINE-VALIDATED` e `INGAME-SMOKE-VALIDATED` **não equivalem** a `INGAME-VALIDATED`. Nenhum critério é relaxado para esverdear suítes.

---

## 1. Matriz de Aceitação Core (`QA-001`..`QA-014` — `N52`)

| ID | Cenário | Evidência Offline / Servidor | Evidência em Jogo (1.7.104.0) | Status Atual |
|---|---|---|---|---|
| **QA-001** | Arranque / join / party / disconnect repetido 20× | `test_server_soak.py` (2/4/8 clientes, 10–95 ciclos churn, `/quit` limpo, `allocatorstats` mimalloc), `test_server_smoke.py` — **PASS** | Smoke 2 clientes simultâneos (`bin-13661572`, 7/7 hooks, exit 0) **PASS**; ciclo 20× interativo com save descartável ainda **NOT RUN** | **OFFLINE-VALIDATED / INGAME-SMOKE-VALIDATED** |
| **QA-002** | Transições de célula, fast travel e reconexão | `test_movement_order.py` (interior/exterior, `8ff79af4`, `005704c5`), `test_replication_profile.py` (handoff + shutdown freeze `17c47796`) — **PASS** | Sessão 2 jogadores em jogo **NOT RUN** | **OFFLINE-VALIDATED** |
| **QA-003** | Dono sai durante combate com NPC (transferência de ownership) | `test_authority_fence.py`, `test_replication_profile.py` (A→B epoch 2 sob falhas UDP seeded), `ActorLifecycleModel` A→B→C→A (`TPTests`) — **PASS** | Sessão 2 jogadores em jogo **NOT RUN** | **OFFLINE-VALIDATED** |
| **QA-004** | Saque simultâneo de item único / pilhas divididas / cliente de origem | `test_inventory_fixtures.py` (deltas canônicos, estoque insuficiente, pilhas divididas, revisão por binding, `0x4` snapshot recovery) — **PASS** (+ 1 `xfail` documentado para 2 ops clampadas numa única janela de orçamento) | Saque simultâneo 2 clientes em jogo **NOT RUN** | **OFFLINE-VALIDATED** (1 `xfail` rastreado) |
| **QA-005** | Transação interrompida / desconexão no meio da operação | `test_inventory_fixtures.py`, `EquipmentDispatchState` RAII, `GameServer` shutdown freeze (`17c47796`), `PlayerService` reset de respawn/godmode/ouro no disconnect — **PASS** | Em jogo **NOT RUN** | **OFFLINE-VALIDATED** |
| **QA-006** | Gatilho de quest, diálogo, cena e item de quest (Modo Protagonista) | `test_protagonist_mode.py`, `test_quest_entity_registry.py` (MQ104 solo/party), `EVB-ENG-07` + `DialogueGuard` (`TPTests`), `EVB-QER-CATALOGO-CAMPANHA.md` — **PASS** | `P04-1`..`P04-3` em jogo (incluindo piloto opt-in `TP_PROTAGONIST_DIALOGUE_BLOCK=1`) **NOT RUN** | **OFFLINE-VALIDATED** |
| **QA-007** | Troca de líder / reconexão durante quest | `test_quest_entity_registry.py` (join/leave/leader/disband/corpse provenance), `QuestService` `CaptureSession()` + `HeldStages` — **PASS** | Em jogo **NOT RUN** | **OFFLINE-VALIDATED** |
| **QA-008** | Combate, magia, morte e respawn | `test_health_broadcast.py`, `CombatService`/`MagicService`/`ActorValueService`/`PlayerService` hardening, `Respawn()`-antes-de-`SetActorInventory` (`TPTests`) — **PASS** | Em jogo 2 jogadores **NOT RUN** | **OFFLINE-VALIDATED** |
| **QA-009** | Sono/espera, portas, containers, trancas, mobília, carruagem e seguidores | `test_object_service.py` (portas/containers/trancas/255-batch), `EVB-ENG-06`/`08` + recuperação de assento obsoleto `1500 ms` (`TPTests`) — **PASS** | Bancos/carruagens/seguidores em jogo **NOT RUN** | **OFFLINE-VALIDATED** |
| **QA-010** | Reinício do servidor e restauração de checkpoint/backup | Desenho formalizado em [ADR-0012-persistencia-e-recuperacao.md](ADR-0012-persistencia-e-recuperacao.md) (`N43`); implementação durável `N44`/`N45` aguardando aprovação | **GATED-BY-APPROVAL** | **GATED-BY-APPROVAL** (`N44`–`N45`) |
| **QA-011** | Versão incompatível / ordem de mods divergente | `test_protocol_version.py`, `test_build_identity.py`, `verify_build_identity.py` (`CONSISTENT`) — **PASS** | Handshake real com build divergente **NOT RUN** | **OFFLINE-VALIDATED** |
| **QA-012** | Pacotes malformados, truncados, fora de ordem, duplicados ou superdimensionados | `test_network_fault_injection.py`, `test_netsim.py`, `test_replication_profile.py` (UDP seeded: perda/duplicação/reordenação), validação `std::isfinite` e faixas em serviços cliente — **PASS** | Em jogo **NOT RUN** | **OFFLINE-VALIDATED** |
| **QA-013** | Churn prolongado (2/4/8 clientes → 15 min / 1 h / 4 h / 12 h–24 h) | Soaks curtos 2/4/8 clientes com RSS/private/threads/handles/`allocatorstats` (`test_server_soak.py`) — **PASS** | Soak de longa duração (15 min..24 h) e 12 h jogáveis 2 jogadores **NOT RUN / BLOCKED** (exige janela dedicada + operação humana) | **OFFLINE-VALIDATED (curto)** / **OPEN (longo)** |
| **QA-014** | Recurso experimental desligado por padrão e rollback limpo | `CorpseDormancy` default OFF (`test_corpse_dormancy_pilot.py`), `TP_PROTAGONIST_DIALOGUE_BLOCK` default OFF (`TPTests "[dialogue.guard]"`), guia de rollback em `EVB-GUIA-BETA-OPERACAO-E-ROLLBACK.md` — **PASS** | Verificação de desativação/rollback em perfil isolado **NOT RUN** | **OFFLINE-VALIDATED** |

---

## 2. Matriz de Condições de Rede (`N51`)

- **Cobertura automatizada atual (emulação UDP real em loopback via `testlab/lab/udp_faults.py`, resolução `QueryPerformanceCounter` 100 ns):**
  - Base `30 ms` por direção (`~60 ms` RTT), jitter `±15 ms`, perda `4%`, duplicação `3%`, atraso extra `+90 ms` em `10%` (reordenação real/overtaking comprovado) em perfis `2×32`, `4×32`, `8×32` e `8×128` atores (`a874fc8f` / `CODEX-RELIABILITY-HANDOFF.md`).
- **Faixas adicionais pendentes para matriz pairwise completa (`docs/TESTING.md`):** RTT `20 / 80 / 150 / 250 ms`, perda `0 / 1 / 3 / 5%`, jitter `0 / 20 / 50 ms` e rajadas de desconexão durante gameplay real 2 jogadores.

---

## 3. Registro Completo de Trabalho `N01`–`N64` (`N05`)

| Faixa | Dono | Status | Evidência Principal | Próximo Passo / Gate |
|---|---|---|---|---|
| **N01–N09** | Neon | **DONE** | Estado reconciliado, Codex lotes 1+2 integrados (`10eeeb40`, `8fd5f576`), GLM isolado, handoffs ativos | Manter sincronizado |
| **N10–N11** | Neon | **INGAME-SMOKE-VALIDATED** | MO2 `EverboundQATest` recuperado; `bin-13661572` 2 clientes `-EquipmentPilot` PASS (`7/7` hooks, `2074/2074` saves intactos); `smoke_mo2.ps1` diagnóstico `f5c6f7a8` | Abrir Steam e repetir smoke no candidato final |
| **N12–N14** | Neon + Mantenedor | **OPEN (human play)** | Requer Steam ativo + save descartável `.ess` (`coc qasmoke`), matriz V0/V1/V2 10 min, relatório gate v0.2 e aprovação | **Gate obrigatório antes de v0.3** |
| **N15** | Neon | **OFFLINE-VALIDATED** | [EVB-ATLAS-NATIVO-1.7.104.md](EVB-ATLAS-NATIVO-1.7.104.md) (todos os contratos `EVB-ENG-01`..`08` + proibição `37175`) | Atualizar conforme novas evidências dinâmicas |
| **N16** | Neon + Codex | **OFFLINE-VALIDATED** | `Memory.cpp` (`13661572`), `LatestActionCache` (`7e859fcf`), `BehaviorVar` (`565779f9`) | Validar encadeamento `EngineFixes.dll` em jogo |
| **N17–N20** | Neon + Codex | **OFFLINE-VALIDATED** | `ActorBindingTracker` (`8e8f4048`), `Combat`/`Magic`/`Quest` (`4d168e4d`), `DeferredTaskQueue`/`EquipmentDispatch` (`10eeeb40`), `LifecycleRecorder` (`K82`) | Validar reentrada e dumps reais em jogo |
| **N21–N24** | Neon + Codex | **OFFLINE-VALIDATED** | `ActorLifecycleModel.h` + `TPTests "[actor.lifecycle]"`, QER MQ104, `ObjectService` + cell relevancy | Validar streaming/handoff multi-célula em jogo |
| **N25–N26** | Neon + Codex | **OFFLINE-VALIDATED** | `test_corpse_dormancy_pilot.py` (default OFF), `test_object_service.py`, 255-batch (`b64b08c0`) | Validar reativação real de cadáver e containers em jogo |
| **N27–N33** | Neon | **OFFLINE-VALIDATED** | `EVB-ENG-06` + `EVB-ENG-08`, `ActorNativeGuard.h` (dragão `4096`, ragdoll/corpse, stale-seat `1500 ms`, Draugr ambush, `Respawn` antes de inventário) | Validar em jogo 1.7.104.0 (MQ104, carruagem, bancadas) |
| **N34–N37** | Neon | **OFFLINE-VALIDATED** | `EVB-ENG-07` + `DialogueGuard`, QER MQ104, [EVB-QER-CATALOGO-CAMPANHA.md](EVB-QER-CATALOGO-CAMPANHA.md), `QuestService` `CaptureSession()` | Validar `P04-1`..`P04-3` e MQ104 em jogo |
| **N38** | Neon + Mantenedor | **OPEN (human play)** | Campanha principal e facções exigem 2 jogadores reais com checkpoints descartáveis | Executar após gate v0.2 |
| **N39–N42** | Neon + Codex | **OFFLINE-VALIDATED** | `InventorySnapshotRevision`, `Combat`/`Magic`/`ActorValue`/`PlayerService` hardening (`4d168e4d` + presente lote) | Validar loot simultâneo e respawn em jogo |
| **N43** | Neon | **DONE** | [ADR-0012-persistencia-e-recuperacao.md](ADR-0012-persistencia-e-recuperacao.md) | Aguardando aprovação do mantenedor |
| **N44–N45** | Neon + Codex | **GATED-BY-APPROVAL** | Proibido implementar formato persistente antes de aprovação do ADR-0012 e marco correspondente | Aguardando aprovação |
| **N46–N48** | Codex + Neon | **OFFLINE-VALIDATED** | Broadcast 8,77× (`7f490c89`), `ReplicationStats`, `AllocatorStats` mimalloc, perfis UDP | Medir frame time / VRAM / RSS do cliente em jogo (V0/V1/V2) |
| **N49** | Codex + Neon | **OPEN (long soaks)** | Soaks curtos 2/4/8 clientes PASS; soaks 15 min..4 h e 4/8 jogadores reais pendentes | Agendar janela dedicada |
| **N50–N55** | Neon + Codex | **OFFLINE-VALIDATED** | Matriz `QA-001`..`QA-014`, disposição explícita `ESLoader`/`TiltedReverse` (`docs/TESTING.md`), portabilidade Linux verificada, sem métricas aspiracionais fabricadas | Executar matriz completa em jogo e CI Linux |
| **N56–N59** | Neon | **OFFLINE-VALIDATED (pré-beta)** | [EVB-GUIA-BETA-OPERACAO-E-ROLLBACK.md](EVB-GUIA-BETA-OPERACAO-E-ROLLBACK.md) + manifesto reproduzível com hashes + [UPSTREAM-ISSUE-INTELLIGENCE.md](UPSTREAM-ISSUE-INTELLIGENCE.md) (`N58`: 428/428 issues reconciliadas) | Congelamento de beta exige aprovação do mantenedor |
| **N60–N64** | Neon + Mantenedor | **OPEN / BLOCKED ON RUNTIME & SIGN-OFF** | [EVB-DECISAO-MANTENEDOR-V02-TO-V10.md](EVB-DECISAO-MANTENEDOR-V02-TO-V10.md) entregue com checklist final, plano de testes humanos 12 h/24 h e blocos de assinatura | **Não declarar release nem avançar milestone sem evidência real e aprovação** |
