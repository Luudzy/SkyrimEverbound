# EVB-ENG-08 · Contratos Nativos 1.7.104.0: `TESFurnitureEvent`, `MiddleProcess::occupiedFurniture` e Recuperação de Assento Obsoleto

**Evidência estática, Skyrim SE 1.7.104.0.** Executável SHA-256 `846efccf0c1374d71f892907f46549560f2fcb0a75cb87a3eed438baa0f1402f`. Address Library V5 mapeado via `python Tools/Scripts/addrlib.py -v 1.7.104`. Decompilação somente leitura em Ghidra 12.1.4 (`D:\tmp\everbound-qa\ghidra-proj\SkyrimSE104`). Continua e complementa [EVB-ENG-06-contratos-dragao-mobilia-carruagem-ragdoll.md](EVB-ENG-06-contratos-dragao-mobilia-carruagem-ragdoll.md).

## 1. Layout verificado de `MiddleProcess::occupiedFurniture` (`ID 39916`)

`AIProcess::GetOccupiedFurniture` (`ID 39916`, VA `0x140725300`) executa leitura direta sem locks:

```c
undefined4* AIProcess::GetOccupiedFurniture(AIProcess* this, uint32_t* outHandle) {
    if (this->middleProcess != nullptr) {                 // AIProcess + 0x8
        *outHandle = *(uint32_t*)(this->middleProcess + 0x208);
        return outHandle;
    }
    *outHandle = g_invalidRefHandle;                      // DAT_14219e55c
    return outHandle;
}
```

- **Offset verificado:** `MiddleProcess + 0x208` (`BSPointerHandle<TESObjectREFR> occupiedFurniture`, imediatamente antes de `commandingActor` em `+0x218`).
- **Implicação prática:** permite inspecionar qual referência de mobília um ator ocupa sem adquirir `Actor + 0x88` (`ExtraDataList` lock) e sem hooks nativos. Fixado via `static_assert` em `Code/client/Games/Skyrim/Misc/MiddleProcess.h`.

## 2. Emissor e layout verificados de `TESFurnitureEvent` (`ID 39912` / `EventDispatcherManager + 0x528`)

A varredura completa de todos os 8 chamadores de `EventDispatcherManager::Get` (`ID 14298`, VA `0x1401da8f0`) que referenciam o deslocamento `+0x528` (`1320`, `furnitureEvent`) confirmou que **`AIProcess::SetOccupiedFurniture` (`ID 39912`, VA `0x1407246a0`)** é o emissor canônico de `TESFurnitureEvent` (via `ID 40155`, VA `0x140736480`):

| Transição de `sitSleepState` (`param_3`) | Construção na pilha (`ID 39912`) | Campo | Offset |
|---|---|---|---|
| Saída (`param_3 == 0` com `local_128 != nullptr`) | `local_88 = actor` (`NiPointer`, `+0x28` refcount++), `local_80 = oldFurniture` (`NiPointer`, `+0x28` refcount++), `local_78 = 1` | `actor` (`TESObjectREFR*`) | `+0x00` |
| Entrada (`param_3 == 3` sentado ou `7` dormindo, com `local_130 != nullptr`) | `local_a0 = actor` (`NiPointer`, `+0x28` refcount++), `local_98 = newFurniture` (`NiPointer`, `+0x28` refcount++), `local_90 = 0` | `targetFurniture` (`TESObjectREFR*`) | `+0x08` |
| — | `0 = kEnter`, `1 = kExit` | `type` (`uint32_t`) | `+0x10` |

### Consumidores nativos observados em `+0x528`

| ID 1.7.104 | VA | Consumidor | Papel |
|---:|---|---|---|
| `40155` | `0x140736480` | `BSTEventSource<TESFurnitureEvent>::SendEvent` | Despacho síncrono do evento |
| `42336` / `42337` | `0x1407ad450` / `0x1407ad6e0` | `PlayerControls` ctor / dtor | Registra/desregistra sink em `EventDispatcherManager + 0x528` |
| `51241` / `51267` | `0x14091abb0` / `0x14091c1f0` | `CraftingSubMenu` ctor / dtor | Registra/desregistra sink em `EventDispatcherManager + 0x528` |

### Nuances de montaria, carruagem e Havok em `ID 39912`

1. **Montarias não emitem `TESFurnitureEvent`:** quando `targetFurniture` tem `FormType == 0x3E` (`ActorCharacter`) e flag de montaria em `Actor + 0x204` (`bit 1`, `>> 1 & 1`), `ID 39912` define `cVar7 = 1` e **pula** a emissão em `+0x528`. Montarias/cavalos continuam dependendo de `Actor::InitiateMountPackage` (`ID 37905`) e do estado `sitSleepState`/`occupiedFurniture`.
2. **Interação com `bhkCharacterController` (`middleProcess + 0x250`):** ao sair de mobília (`param_3 == 0` com `uVar16 != 0`), `ID 39912` restaura a camada de colisão Havok via `BSTaskPool` (`DAT_143242650`, `0x140668580`/`0x1406685c0`), reforçando a necessidade de não forçar `ForceState`/`MoveTo` cegos em transições de mobília válidas.
3. **Carruagens vanilla:** combinam `sitSleepState != 0` em assento de mobília com `Game::FastTravel` (`ID 55457` → `ID 40442`, `EVB-ENG-06`).

## 3. Política de recuperação limitada de assento obsoleto (`N29`)

Embora `ShouldSuppressFurnitureDriftPosition` impeça que ruído de interpolação (`<= 128u`) ejete um ator remoto corretamente sentado em mobília/carruagem, uma réplica cujo pacote de saída de mobília foi perdido pode ficar com `sitSleepState != 0` obsoleto enquanto o dono já levantou e se deslocou moderadamente (`24u..128u`).

Para evitar congelamento indefinido sem quebrar assentos legítimos:
- Desvio `< 24u` (`kFurnitureStaleDriftMinSq`): considerado tolerância normal de marcador de mobília; suprime `ForcePosition` e zera o acumulador.
- Desvio sustentado entre `24u` e `128u` com `sitSleepState != 0`: acumula tempo efetivo de frame (limitado a `250 ms` por tick contra picos de pausa/loading); após `1500 ms` contínuos (`kFurnitureStaleSeatRecoveryMs`), libera `ForcePosition` para recuperar a posição da réplica.
- Teleportes ou deslocamentos `> 128u` continuam aplicando imediatamente e zeram o acumulador.

## 4. Pendências de validação em jogo (1.7.104.0)

- Confirmar em sessão interativa de 2 clientes que bancos/bancadas de crafting e carruagens (ex.: Whiterun/Riverwood) mantêm pose estável sem ejeção prematura e recuperam corretamente caso uma réplica retenha `sitSleepState` obsoleto após levantar.
