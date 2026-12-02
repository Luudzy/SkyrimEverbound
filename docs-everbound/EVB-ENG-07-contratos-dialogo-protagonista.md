# EVB-ENG-07 — Contratos Nativos de Commit de Diálogo (Skyrim SE 1.7.104.0) e Modo Protagonista

**Alvo verificado:** `SkyrimSE.exe` **1.7.104.0** (SHA-256 `846efccf0c1374d71f892907f46549560f2fcb0a75cb87a3eed438baa0f1402f`)  
**Ferramenta:** Ghidra 12.1.4 somente-leitura (`D:\tmp\everbound-qa\ghidra-proj` / `SkyrimSE104`) + `Tools/Scripts/addrlib.py -v 1.7.104`  
**Status:** Evidência estática **OFFLINE-VALIDATED** em 1.7.104.0; piloto de bloqueio no cliente mantido **opt-in** (`TP_PROTAGONIST_DIALOGUE_BLOCK=1`, desligado por padrão) até verificação em jogo (`P04-1`–`P04-3`).

---

## 1. Cadeia verificada de seleção e commit de diálogo (1.7.104.0)

| Função / Papel | Address Library ID (1.7.104) | VA (1.7.104) | Contrato verificado no decompilador |
| --- | --- | --- | --- |
| `DialogueMenu` UI click handler | `51509` | `0x14092AB70` | Adquire `CriticalSection` em `MenuTopicManager + 0x40`, chama `ID 35269(mgr, index)` **ignorando o valor de retorno**, e chama `ID 35283(mgr, 0, 0)` imediatamente em seguida. |
| `MenuTopicManager::SelectTopic` (`HookPlayDialogueOption`) | `35269` | `0x1405EE6D0` | Percorre a lista `*(mgr + 0x20)` (pulando o nó cabeça se `*(mgr + 0xB7) != 0`), grava o nó escolhido em **`*(mgr + 0x18)`**, atualiza `TESTopicInfo` para falantes não-`Actor` (`formType != 0x3E`) via `ID 25541`. |
| `MenuTopicManager::CommitSelectedTopic` | `35283` | `0x1405EFB90` | Lê `node = *(mgr + 0x18)`. Se `node == nullptr` ou `*node == nullptr`, salta direto para `LAB_1405EFD6C` (libera referência do falante e retorna sem executar script nem fechar o menu). Caso contrário lê `pTopicInfo = *(option + 0x30)`, chama `ID 25616` e prossegue para `ID 35285`. |
| `TESTopicInfo::RunResultScript` | `25616` | `0x1403F2BB0` | Agenda/executa o fragmento Papyrus Begin/End (`TopicResultCallBack`), marca `saidOnce` (`+0x3A = 1`, `MarkChanged(0x80000000)`) e inicia cooldown. |
| `MenuTopicManager::AdvanceDialogue` | `35285` | `0x1405EFE90` | Constrói o próximo `DialogueOption` (`0x58` bytes) via `0x1405ED830(mem, *(opt + 0x28), *(opt + 0x50), *(opt + 0x30), speaker, 0)`. |
| `TESTopic::GetTopicInfo` | `25544` / `25541` | `0x1403EF3C0` / `0x1403EF230` | Lê `TESTopic::ownerQuest` em `+0x40`, `topicFlags` em `+0x30`, `subtype` em `+0x32`, `topicInfos` em `+0x48` e `numTopicInfos` em `+0x50`. |
| `MenuTopicManager` singleton | `401099` | `0x1431DF408` | Singleton global usado por `ID 51509` e `ID 25616`. |

---

## 2. Layouts verificados em 1.7.104.0

### `MenuTopicManager`
- `+0x18`: `GameList<DialogueOption>* pSelectedOption` — lido por `ID 35283` imediatamente após `ID 35269`.
- `+0x20`: `GameList<DialogueOption>* pOptions`
- `+0x40`: `CRITICAL_SECTION` mantida por `ID 51509` durante `SelectTopic` + `CommitSelectedTopic`.
- `+0x68`: `BSPointerHandle<TESObjectREFR> speaker`
- `+0xB1`: `bool menuOpen`
- `+0xB7`: `uint8_t skipFirstOption`

### `MenuTopicManager::DialogueOption` (`0x58` bytes, inicializado em `0x1405ED830`)
- `+0x00`: `const char* text`
- `+0x28`: `TESForm* pOwnerQuest` (`TESQuest*`, `param_1[5] = param_2`, passado a `FUN_140399c40` para aliases de texto e propagado por `ID 35285`)
- `+0x30`: `TESForm* pTopicInfo` (`TESTopicInfo*`, `param_1[6] = param_4`)
- `+0x38`: `TESForm* pTopic` (`TESTopic*`, `param_1[7] = param_3`)
- `+0x50`: `TESForm* pParentTopic` (`TESTopic*`, `param_1[10] = param_3`)

### `TESTopicInfo` e `TESTopic`
- `TESTopicInfo + 0x20`: `TESTopic* parentTopic` (`ID 35283`, linha 63)
- `TESTopicInfo + 0x3A`: `uint8_t saidOnce` (`ID 25616`, linha 190)
- `TESTopicInfo + 0x3C`: `uint16_t flags` (`ID 35283`, linha 68)
- `TESTopic + 0x30`: `uint8_t topicFlags` (`ID 25544`, linha 278)
- `TESTopic + 0x32`: `uint16_t subtype` (`ID 25544`, linha 223)
- `TESTopic + 0x40`: `TESQuest* ownerQuest` (`ID 25544`, linha 206; `ID 25541`, linha 30)

---

## 3. Fronteira segura de aborto (sem reexecutar seleção anterior)

Como `ID 51509` ignora o `bool` retornado por `ID 35269` e chama `ID 35283` em seguida, **retornar `false` isoladamente em `HookPlayDialogueOption` é inseguro**: `*(MenuTopicManager + 0x18)` continuaria apontando para a opção anterior e `ID 35283` a executaria novamente.

A fronteira limpa verificada em 1.7.104.0 exige:
1. Gravar `apThis->pSelectedOption = nullptr` (`MenuTopicManager + 0x18`) antes de retornar `false` em `HookPlayDialogueOption`.
2. Em `ID 35283`, `plVar7` torna-se `nullptr` e o fluxo desvia para `LAB_1405EFD6C`, liberando a referência do falante sem executar `ID 25616` (`RunResultScript`), sem marcar `saidOnce` e mantendo o menu de diálogo aberto para opções legítimas (comércio/serviços).

---

## 4. Política de preservação do convidado (`Code/encoding/DialogueGuard.h`)

A política pura `DialogueGuard::EvaluateGuestDialogue(...)`:
- **Permite sempre** jogadores solo, líder do grupo ou servidor com `ProtagonistMode == false`.
- **Permite sempre** tópicos de comércio/serviços conhecidos (`0x0007F6BB` `OfferServicesTopic`, `0x00024847` `CWMerchantsVendorViewBranchTopic`, `0x0006BC28` `DialogueWinterholdCollegeEnthirVendorFGResponse2`), diálogos sem quest ou de quests `Type::None (0)` / `Type::Miscellaneous (6)` (mercadores, estalajadeiros, treinadores, rumores, saudações) e quests não sincronizáveis (`QuestService::IsNonSyncableQuest`).
- **Classifica como `BlockStoryQuest`** opções de convidado em grupo sob Modo Protagonista vinculadas a quests sincronizáveis de história/facção/guilda/Daedric/SideQuest/CivilWar/DLC (`Type` em `{1..5, 7..11}`).
- **Pendente em jogo (`P04-1`–`P04-3`):** validar em Skyrim 1.7.104.0 que o convidado abre loja (`ShowBarterMenu`) em mercadores comuns e de facção, enquanto opções de quest sob `TP_PROTAGONIST_DIALOGUE_BLOCK=1` abortam limpo sem fechar o menu nem reexecutar a opção anterior.
