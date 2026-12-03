# EVB-ATLAS · Atlas de Contratos Nativos — Skyrim SE 1.7.104.0 (`N15`)

**Runtime alvo certificado (escopo primário):** `SkyrimSE.exe` versão **1.7.104.0**  
**SHA-256 do executável inspecionado:** `846efccf0c1374d71f892907f46549560f2fcb0a75cb87a3eed438baa0f1402f`  
**Address Library:** `versionlib-1-7-104-0.bin` (V5), mapeado via `python Tools/Scripts/addrlib.py -v 1.7.104`  
**Ferramenta de análise:** Ghidra 12.1.4 em modo somente-leitura (`D:\tmp\everbound-qa\ghidra-proj\SkyrimSE104`).  
**Regra ADR-0011:** CommonLibSSE é referência somente-leitura; nenhum offset ou assinatura é importado de outro runtime sem verificação direta no binário 1.7.104.0.

---

## 1. Índice consolidado de endereços e contratos verificados (1.7.104.0)

| Domínio | ID V5 | VA (`0x140000000`) | Símbolo / Contrato | Evidência 1.7.104.0 & Afinidade / Reentrada | Confiança / Prova |
|---|---:|---|---|---|---|
| **EquipmentPilot (7 hooks)** | — | Verificado em runtime | `EngineBridge` preflight + attach transacional (7 assinaturas / 7 hooks) | Validado em 2 clientes simultâneos (`bin-13661572`, `EverboundQATest`, 7/7 assinaturas + 7/7 hooks). Sem desanexação sem quiescência. | **INGAME-SMOKE-VALIDATED** (`bin-13661572`) |
| **ActorState bitfields** | `54711`, `54925`, `39895` | `0x140A01200`, `0x140A0D510`, `0x1407237C0` | `Actor + 0xC8` (`ActorState::flags1`): `sitSleepState` (bits 14..17), `flyState` (bits 18..20), `lifeState` (bits 21..24), `knockState` (bits 25..27) | Leitura pura sem locks em `ActorState.h` (`static_assert` em `+0x8`, `+0xC`). Não prova concorrência de escrita fora da main thread. | **ESTÁTICO + `TPTests` (`[actor.native]`)** (`EVB-ENG-06`) |
| **Física / Prontidão** | `39856` | `0x140722110` | `AIProcess::GetCharController()` → `*(middleProcess + 0x250)` | Leitura pura sem locks; usada como sonda de prontidão `ActorBindings::kPhysics`. | **ESTÁTICO + compilado** (`EVB-ENG-06`) |
| **Física / Ragdoll** | `39895`, `56213` | `0x1407237C0`, `0x140A47FA0` | `AIProcess::KnockExplosion` / `PushActorAway` | Checa `ID 39033` (main-thread guard); fora da main thread enfileira em `BSTaskPool` (`ID 403759`, `0x143242650`). Na main thread ejeta mobília (`ID 38697`), grava `knockState` (`0x04000000`) e ativa Havok. | **ESTÁTICO** (`EVB-ENG-06`) |
| **Mobília / Handle ocupado** | `39916` | `0x140725300` | `AIProcess::GetOccupiedFurniture()` → `*(middleProcess + 0x208)` | Leitura pura sem locks; `MiddleProcess::occupiedFurniture` fixado por `static_assert` em `+0x208` (`MiddleProcess.h`). | **ESTÁTICO + `static_assert`** (`EVB-ENG-08`) |
| **Mobília / Emissor `TESFurnitureEvent`** | `39912`, `40155`, `14298` | `0x1407246A0`, `0x140736480`, `0x1401DA8F0` | `AIProcess::SetOccupiedFurniture` → `EventDispatcherManager + 0x528` (`1320`) | Emite `TESFurnitureEvent` (`+0x00 actor`, `+0x08 targetFurniture`, `+0x10 type 0=Enter/1=Exit`, refcount `+0x28`), fixado por `static_assert` em `EventDispatcher.h`. Pulado para montarias (`FormType 0x3E`, `Actor + 0x204 bit 1`). Restaura colisão Havok via `BSTaskPool`. | **ESTÁTICO + `static_assert` + `TPTests`** (`EVB-ENG-08`) |
| **Mobília / Ejeção** | `38697`, `38698`, `37313` | `0x1406D2A40`, `0x1406D2F90`, `0x140677370` | `Actor::ExitFurniture` / lock guard / `Actor::ForceState` | `ForceState` adquire CS em `Actor + 0x284` e **chama `ExitFurniture` automaticamente se `sitSleepState != 0`**. Guarda `ShouldSkipRemoteMoveToForFurniture` + recuperação de assento obsoleto (`1500 ms` em `ActorNativeGuard.h`). | **ESTÁTICO + `TPTests` (`[actor.native]`)** (`EVB-ENG-06`/`08`) |
| **Montaria / Carruagem** | `37905`, `54949`, `17965`, `55457`, `40442` | `0x1406ABE40`, `0x140A0D710`, `0x140285A30`, `0x140A240A0`, `0x140743E50` | `Actor::InitiateMountPackage`, `IsOnMount`, `FastTravel` | `InitiateMountPackage` exige `sitSleepState == 0` e `GetCharController` válido da montaria; carruagens combinam assento em mobília com `Game::FastTravel` (`TESFastTravelEndEvent`). | **ESTÁTICO + `TPTests`** (`EVB-ENG-06`) |
| **Dragão / Voo e pouso** | `54925`, `54753`, `12034` | `0x140A0D510`, `0x140A025D0`, `0x140172180` | `Actor::GetFlyingState`, `SetForcedLandingMarker`, `ExtraDataList::SetForcedLandingMarker` | `flyState` em `Actor + 0xC8 >> 18 & 7`; `UseExtendedDragonGrid` + cutoff `4096 u` em voo. `SetForcedLandingMarker` grava `ObjectRefHandle` em `ExtraDataList` (`+0x70`) — não invocado sem evidência dinâmica MQ104. | **ESTÁTICO + `TPTests`** (`EVB-ENG-06`) |
| **Diálogo / Modo Protagonista** | `51509`, `35269`, `35283`, `35285`, `25616`, `25544`, `25541` | `0x14092AB70`, `0x1405EE6D0`, `0x1405EFB90`, `0x1405EFE90`, `0x1403F2BB0`, `0x1403ED000`, `0x1403EC6F0` | Cadeia UI → `MenuTopicManager::SelectTopic` → commit `TESTopicInfo` | `ID 51509` ignora retorno de `ID 35269` e chama `ID 35283` incondicionalmente; aborto limpo exige `MenuTopicManager::pSelectedOption (+0x18) = nullptr`. `DialogueOption` (`0x58` bytes): `pOwnerQuest (+0x28)`, `pTopicInfo (+0x30)`, `pTopic (+0x38)`. Piloto opt-in `TP_PROTAGONIST_DIALOGUE_BLOCK=1` desligado por padrão. | **ESTÁTICO + `TPTests` (`[dialogue.guard]`)** (`EVB-ENG-07`) |
| **Alocação / `ActorExtension`** | — | `Code/client/Games/Memory.cpp` | `GameHeap::Allocate`, `ExActor` / `ExPlayerCharacter`, `EngineFixes.dll` shim | `static_assert(std::is_trivially_destructible_v<ActorExtension>)`, `alignof <= 16`, log quente movido para `trace`, guarda explícita para ausência de `EngineFixes.dll`. | **ESTÁTICO + `TPTests` (`[actor.extension]`)** |
| **Célula / `MoveTo` (`#69`)** | `19151`, `56626` | `0x1402C9740`, `0x140A5D370` | `TESObjectCELL::IncQueuedRefCount`, `InternalMoveTo`, `IOManager::QueueTaskForRef` (`0x140195C90`), `SetParentCell` (`0x1402F3E70`) | `ID 19151` faz `LOCK INC *(cell->loadedCellData + 0x170)` (`+0x130` sem null-check); `0x140195C90` chama `ID 19151` apenas checando `parentCell != nullptr`. `PlayerCharacter` em `ID 56626` vai para `FastTravel` (`0x140743E50`), mas não-jogadores chamam `ExitFurniture` + `ForceState` diretamente. Protegido por `ActorNativeGuard::CanMoveActorToCell` (`loadedCellData != nullptr`). | **ESTÁTICO + `TPTests` (`[actor.native]`)** |
| **Morte / Essenciais (`#645`)** | vtable `0x10E`, `0xB8` slot 6, `0x820` | `0x1406A9E50`, `0x1406C51F0`, `0x1406C5220`, `0x1406CC3D0`, `0x1406779C0` | `Actor::KillImpl`, `ActorValueOwner::ForceCurrent` -> `Actor::RestoreActorValue` -> `Actor::HandleHealthDamage` -> `KillQueued` | Verificado por desmontagem direta em `SkyrimSE.exe` 1.7.104.0 (`846efccf...`): `RestoreActorValue` (`0x1406C53D5`) compara `esi == 0x18` (`kHealth`) e com delta negativo chama `vtable[+0x820]` (`0x1406CC3D0`, que dispara `0x1406CEF50` / `0x1406779C0` `KillQueued`). `KillImpl` coloca essenciais em `kBleedout`, mas `HookActorProcess` retorna `0` em remotos. `ClampRemoteHealthBeforeForce` + `ShouldKillRemoteOnZeroHealth` agora impedem `ForceActorValue` e `Kill()` de zerar essenciais/jogadores remotos. | **ESTÁTICO 1.7.104.0 + `TPTests` (`[actor.native]`)** |
| **Locks nativos (`BSReadWriteLock`, `#937`)** | `68233`, `68239`, `68234`, `68240` | `0x140CE3250`, `0x140CE3510`, `0x140CE32D0`, `0x140CE3520` | `BSReadWriteLock::LockForRead`, `UnlockRead`, `LockForWrite`, `UnlockWrite` | Desmontagem direta 1.7.104.0 confirmou `uiWriterThread` (`+0x0`) e `uiLock` (`+0x4`, bit de escrita `0x80000001`, `lock dec` em `UnlockRead`, `mfence`+`xchg` em `UnlockWrite`). `ExtraDataList::lock` é `BSReadWriteLock`, não `BSRecursiveLock`. | **ESTÁTICO 1.7.104.0** |

---

## 2. Hooks e práticas explicitamente PROIBIDOS (sem aprovação + nova evidência)

1. **Hook especulativo de destrutor `ID 37175`:** **PROIBIDO** (`EVB-ENG-01`..`05` / `N15`). A integridade de tempo de vida usa `ActorExtension` trivialmente destrutível + `ActorBindingTracker` (geração/época/re-resolução pós-chamada).
2. **Adoção de CommonLibSSE como dependência de build:** **RECUSADA** (ADR-0011). Somente consulta de referência.
3. **Desanexação de hooks MinHook sem prova de quiescência de threads:** **PROIBIDA** (`N13`).
4. **Habilitação por padrão de `CorpseDormancy` ou `TP_PROTAGONIST_DIALOGUE_BLOCK=1` antes de validação em jogo 1.7.104.0:** **PROIBIDA** (`N25` / `N34`).

---

## 3. Pendências dinâmicas que exigem runtime real 1.7.104.0

- Ordem real de threads e reentrada em combate com dragão (MQ104 `Mirmulnir`), carruagens (Whiterun/Riverwood) e mobília/bancadas entre 2 clientes.
- Validação em jogo do piloto opt-in de bloqueio de diálogo protagonista (`P04-1`..`P04-3`) garantindo comércio/serviços livres para convidados.
- Validação de encadeamento de alocação com `EngineFixes.dll` presente e ausente em runtime real.
- Validação de reuso de `FormID` em `LatestActionCache` com comportamentos modificados.
