# EVB-ENG-06 · Contratos Nativos 1.7.104.0: Dragão, Mobília, Carruagem e Ragdoll

**Evidência estática, Skyrim SE 1.7.104.0.** Executável SHA-256 `846efccf0c1374d71f892907f46549560f2fcb0a75cb87a3eed438baa0f1402f`. Address Library V5 mapeado via `python Tools/Scripts/addrlib.py -v 1.7.104`. Ghidra 12.1.4 em modo somente leitura (`D:\tmp\everbound-qa\ghidra-proj\SkyrimSE104`). Pseudocódigo de decompilador estabelece leitura estática do binário; comportamento dinâmico, ordem de threads em runtime e reentrada ainda exigem validação em jogo.

## 1. Campos de bit verificados em `ActorState::flags1` (`Actor + 0xC8`)

`Actor::actorState` está em `Actor + 0xC0` (`static_assert` em `Code/client/Games/Skyrim/Actor.h:378`); `ActorState::flags1` está em `ActorState + 0x8` (`Actor + 0xC8`, decimal 200).

| Campo | Bits / Máscara | Evidência 1.7.104.0 | Uso para Everbound |
|---|---|---|---|
| `sitSleepState` | bits 14..17 (`(flags1 >> 14) & 0xF`, máscara `0x3C000`) | ID `54711` (`0x140A01200`, Papyrus `Actor::GetSitState`), ID `38697` (`0x1406D2A40`), ID `39895` (`0x1407237C0`), ID `37905` (`0x1406ABE40`), ID `37313` (`0x140677370`) | Detecta ator sentado/dormindo/em carruagem sem hooks especulativos. Valores `1..2` (`<= 0x8000`) → `GetSitState=2`, `3` (`0xC000`) → `3`, `4` (`0x10000`) → `4`. |
| `flyState` | bits 18..20 (`(flags1 >> 18) & 0x7`, máscara `0x1C0000`) | ID `54925` (`0x140A0D510`, Papyrus `Actor::GetFlyingState`): `*(uint*)(actor + 0xC8) >> 0x12 & 7` | Leitura direta do estado de voo de dragão (`0` no solo, `1..6` decolagem/cruzeiro/pairando/pouso/empoleirado). |
| `lifeState` | bits 21..24 (`0x1E00000`) | Já verificado em `ActorState::IsBleedingOut()` | Mantido intacto. |
| `knockState` | bits 25..27 (`(flags1 >> 25) & 0x7`, máscara `0x0E000000`) | ID `39895` (`0x1407237C0`, `AIProcess::KnockExplosion` linhas 117–118: limpa `0x0A000000`, grava `0x04000000`) | Leitura direta de estado de ragdoll/knockdown para prontidão física e proteção contra teleporte/animação durante ragdoll. |

## 2. Tabela de endereços e contratos verificados (1.7.104.0)

| Domínio | ID 1.7.104 | VA (`0x140000000`) | Símbolo / Função | Evidência estática no binário |
|---|---:|---|---|---|
| Ragdoll / Física | `39856` | `0x140722110` | `AIProcess::GetCharController` | `middleHigh ? *(middleHigh + 0x250) : nullptr` (`AIProcess + 0x8` -> `+0x250`). Leitura pura sem locks; apta como sonda de prontidão `ActorBindings::kPhysics`. |
| Ragdoll / Física | `39895` | `0x1407237C0` | `AIProcess::KnockExplosion` | Checa `ID 39033` (`0x1406E49E0`, off-thread/BSTaskPool guard); fora da main thread enfileira em `BSTaskPool` (`ID 403759`, `0x143242650`). Na main thread ejeta mobília (`ID 38697`) se `sitSleepState != 0`, grava `knockState` (`0x04000000`), e ativa ragdoll Havok (`0x14104CB90` / `0x1404048E0`). |
| Ragdoll / Física | `56213` | `0x140A47FA0` | Papyrus `ObjectReference::PushActorAway` | Exige `actor->currentProcess != nullptr` (`+0xF8`) e `ID 37965` (`0x1406AF250`, high-process == 0) antes de chamar `AIProcess::KnockExplosion` (`ID 39895`). |
| Ragdoll / Física | `39033` / `403759` | `0x1406E49E0` / `0x143242650` | Guarda de main-thread / `BSTaskPool` singleton | Usados por `KnockExplosion` e `Actor::ForceState` (`ID 37313`) para decidir entre mutação direta vs enfileiramento em `BSTaskPool`. |
| Dragão | `54925` | `0x140A0D510` | Papyrus `Actor::GetFlyingState` | Lê `(Actor + 0xC8) >> 18 & 7` sem locks ou alocações. |
| Dragão | `54753` / `12034` | `0x140A025D0` / `0x140172180` | Papyrus `Actor::SetForcedLandingMarker` / `ExtraDataList::SetForcedLandingMarker` | Grava `ObjectRefHandle` em `ExtraDataList` (`Actor + 0x70`) via `ID 12034` e marca change flag `0x80000000` (`vtable + 0x50`). Não requer hook em animação para forçar marcador de pouso; porém ainda precisa de verificação de sincronia de marcador/extra-data em jogo. |
| Mobília | `54711` | `0x140A01200` | Papyrus `Actor::GetSitState` | Decodifica `ActorState::flags1 & 0x3C000`. |
| Mobília | `38697` / `38698` | `0x1406D2A40` / `0x1406D2F90` | `Actor::ExitFurniture` / guarda de bloqueio de mobília | Marca `Actor + 0x204 |= 0x100`, checa `ExtraInteraction` (`0xA9` sob lock `Actor + 0x88`), lê handle ocupado via `ID 39916` (`0x140725300`), atualiza estado via `ID 39912` (`0x1407246A0`) e dispara `TESActionData` pelo caminho de `ActorMediator`. |
| Mobília | `39916` / `39912` | `0x140725300` / `0x1407246A0` | `AIProcess::GetOccupiedFurniture` / `AIProcess::SetOccupiedFurniture` | Acessores reais do handle de mobília ocupada dentro de `AIProcess` (usados por `ExitFurniture`). |
| Carruagem / Montaria | `37905` | `0x1406ABE40` | `Actor::InitiateMountPackage` | Exige `AIProcess::movementType < 2` (senão enfileira tarefa `0x38` bytes no `GameHeap` para `0x14078CF30`) e `sitSleepState == 0` (`& 0x3C000`). Consulta `GetCharController` (`ID 39856`) da montaria para camada de colisão e seta `Actor + 0x204 |= 0x8`. |
| Carruagem / Montaria | `54949` / `17965` | `0x140A0D710` / `0x140285A30` | Papyrus `Actor::IsOnMount` / core | Wrapper direto para `ID 17965`. |
| Carruagem / Teleporte | `55457` / `40442` | `0x140A240A0` / `0x140743E50` | Papyrus `Game::FastTravel` / `PlayerCharacter::FastTravel` | Carruagens vanilla combinam assento em mobília (`sitSleepState != 0`) com `Game::FastTravel` (`ID 55457` -> `ID 40442`), disparando transição de célula e `TESFastTravelEndEvent` (`EventDispatcherManager + 4664`). |
| Teleporte / Mobília | `37313` | `0x140677370` | `Actor::ForceState` | Adquire critical section em `Actor + 0x284`; se `sitSleepState != 0` e `ID 38698 == 0`, **chama `ExitFurniture` (`ID 38697`) automaticamente**. Por isso, forçar posição/teleporte em ator remoto sentado/em carruagem o ejeta da mobília se não houver coordenação explícita. |

## 3. Consequências de engenharia e pendências em jogo

1. **Já incorporado sem risco de ABI:** `ActorState::GetSitSleepState()`, `GetFlyState()`, `GetKnockState()` (e predicados inline) em `Code/client/Games/Skyrim/Misc/ActorState.h`, com `static_assert` nos offsets `0x8` e `0xC`. Zero hooks especulativos adicionados.
2. **Prontidão de física (`ActorBindings::kPhysics`):** `AIProcess::GetCharController()` (`ID 39856`) está comprovado como leitura direta sem lock (`middleHigh + 0x250`), viável para expandir o piloto `ActorBindingTracker` após validação em jogo do piloto atual de estado de morte.
3. **Interação mobília × teleporte × ragdoll:** `ForceState` (`ID 37313`) e `KnockExplosion` (`ID 39895`) ambos ejetam mobília via `ID 38697`, enquanto `InitiateMountPackage` (`ID 37905`) bloqueia montagem quando `sitSleepState != 0`. Futura sincronização de mobília/carruagem deve observar `TESFurnitureEvent` (`EventDispatcherManager + 1320`, layout do struct ainda a verificar no emissor de eventos) e evitar `ForceState` cego durante assento válido.
4. **Ainda NÃO verificado em runtime 1.7.104.0:** layout exato de `TESFurnitureEvent` no ponto de envio, reentrada de `SetForcedLandingMarker` em combate com dragão multiplayer (MQ104), e sincronização visual de ragdoll/carruagem entre 2 clientes reais.
