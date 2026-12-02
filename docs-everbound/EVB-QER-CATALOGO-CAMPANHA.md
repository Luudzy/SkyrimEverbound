# EVB-QER · Catálogo Estrutural da Campanha Principal (`Skyrim.esm`)

**Escopo e método:** varredura estática somente leitura dos registros `QUST` de `Skyrim.esm` (instalação local Skyrim SE 1.7.104.0), contabilizando exclusivamente metadados estruturais (`FormID`, `EDID`, contagem de estágios `INDX`, aliases de referência `ALST`, aliases de localização `ALLS`, referências criadas dinamicamente `ALCO` classificadas por tipo de registro alvo, referências forçadas `ALFR` e atores únicos `ALUA`). Nenhum texto proprietário, diálogo ou script compilado foi extraído ou redistribuído.

**Regra arquitetural (v0.2):** não expandir QER globalmente nem incluir quests sem evidência específica de duplicação dinâmica de atores (`ALCO -> NPC_`). O piloto ativo permanece estritamente limitado a `MQ104` até validação em jogo da matriz 1.7.104.0.

## 1. Descoberta principal: apenas 4 quests da campanha criam `NPC_` via `ALCO`

Entre os 32 registros `MQ1xx`–`MQ3xx` + `MS13` (Bleak Falls Barrow) inspecionados em `Skyrim.esm`, apenas **4** criam atores dinâmicos (`ALCO -> NPC_`):

| EDID | FormID | Total `ALCO` | Composição `ALCO` por tipo de registro | Status QER / recomendação |
|---|---|---:|---|---|
| `MQ101` | `0x0003372B` | 17 | `17 NPC_` | Prólogo de Helgen (carruagem + execução). Mantido fora do piloto cooperativo; fronteira esperada é conectar após `MQ101`. |
| `MQ104` | `0x0002610C` | 9 | `8 NPC_`, `1 LVLI` | **Piloto QER ativo e validado offline** (escopo narrativo por party/solo, `alias generation`, proveniência de cadáver). Aguardando certificação em jogo 1.7.104.0. |
| `MQ201` | `0x00035D5F` | 10 | `2 NPC_`, `2 ARMO`, `3 BOOK`, `2 KEYM`, `1 ALCH` | **Candidato prioritário nº 2 para expansão futura de QER** (somente após fechamento do gate v0.2 e reprodução específica na Embaixada Thalmor). Também envolve carruagem (`EVB-ENG-06`/`08`) e troca temporária de inventário. |
| `MQ201Malborn` | `0x0004CECE` | 1 | `1 NPC_` | Sub-quest auxiliar de `MQ201`; avaliar junto com `MQ201`. |

As outras 6 quests com `ALCO > 0` criam **apenas itens** (livros, chaves, armas ou misc — zero `NPC_`):

| EDID | FormID | Total `ALCO` | Composição `ALCO` | Risco real em multiplayer |
|---|---|---:|---|---|
| `MQ103` | `0x000D0800` | 1 | `1 MISC` | Convergência de inventário / diálogo do anfitrião (`EVB-ENG-07`). |
| `MQ105` | `0x000242BA` | 1 | `1 MISC` | Cena dos Barbas Cinzentas + `HeldStages` em `QuestService` (não requer QER de ator). |
| `MQ202` | `0x00036191` | 2 | `2 BOOK` | Diálogo/cena em Riften (Esbern) e convergência de porta/chave. |
| `MQ203` | `0x00036192` | 1 | `1 BOOK` | Escolta de Esbern (`ALFR`/`ALUA` persistentes) e transição de células. |
| `MQ303` | `0x00046EF0` | 2 | `1 WEAP`, `1 MISC` | Transporte via dragão (Skuldafn) — risco é `flyState`/transição de mundo, não `ALCO NPC_`. |
| `MS13` | `0x00039645` | 2 | `1 BOOK`, `1 MISC` | Garra Dourada + alavanca (`0x3AC44` já excluída em `kNonSyncableQuestIds`). |

## 2. Catálogo completo da campanha principal (`MQ101`–`MQ306` + `MS13`)

| EDID | FormID | Estágios | `ALST` | `ALLS` | `ALCO` | `ALFR` | `ALUA` | Principais riscos de runtime (além de QER) |
|---|---|---:|---:|---:|---:|---:|---:|---|
| `MQ101` | `0x0003372B` | 124 | 135 | 1 | 17 | 73 | 11 | Carruagem inicial, cenas bloqueantes, 17 `ALCO NPC_` (prólogo solo). |
| `MQ101DragonAttack` | `0x000D0593` | 42 | 46 | 1 | 0 | 11 | 17 | Dragão Alduin (voo/pouso), cena de ataque em Helgen. |
| `MQ102` | `0x0004E50D` | 27 | 11 | 0 | 0 | 0 | 9 | Diálogo do anfitrião (`EVB-ENG-07`), Riverwood → Whiterun. |
| `MQ102A` / `MQ102B` | `0x0002BF9C` / `0x0002610A` | 22 / 23 | 8 / 9 | 0 / 1 | 0 / 0 | 5 / 4 | 3 / 5 | Escolta Hadvar/Ralof, cenas de conversa. |
| `MQ103` | `0x000D0800` | 18 | 13 | 2 | 1 | 0 | 8 | Pedra do Dragão (`MISC`), diálogo com Farengar/Balgruuf. |
| `MS13` | `0x00039645` | 19 | 16 | 1 | 2 | 10 | 3 | Bleak Falls Barrow: portas/puzzles (`ObjectService`), chefe draugr. |
| `MQ104` | `0x0002610C` | 34 | 31 | 1 | 9 | 12 | 10 | **Piloto QER**: Mirmulnir (`flyState`, pouso, morte/absorção de alma) + guardas dinâmicos. |
| `MQ105` | `0x000242BA` | 53 | 21 | 0 | 1 | 15 | 5 | High Hrothgar: cenas de Grito/teste de sprint (`HeldStages`). |
| `MQ105Ustengrav` | `0x000713DC` | 7 | 8 | 0 | 0 | 0 | 0 | Portões temporizados de Ustengrav (`ObjectService`). |
| `MQ106` | `0x00032926` | 34 | 20 | 1 | 0 | 3 | 9 | Sahloknir + Alduin: voo/pouso de dragão (`EVB-ENG-06`), diálogo com Delphine. |
| `MQ201` | `0x00035D5F` | 43 | 50 | 1 | 10 | 18 | 11 | Embaixada Thalmor: **2 `ALCO NPC_`**, carruagem, inventário filtrado (Malborn). |
| `MQ201Malborn` | `0x0004CECE` | 12 | 5 | 0 | 1 | 1 | 2 | **1 `ALCO NPC_`**, entrega/recuperação de equipamento. |
| `MQ201Party` (+ subcenas) | `0x00063B57` | 17 | 22 | 0 | 0 | 1 | 8 | Cenas paralelas de convidados + mobília/assentos (`EVB-ENG-08`). |
| `MQ202` | `0x00036191` | 22 | 19 | 0 | 2 | 9 | 7 | Ratway/Esbern: porta de diálogo bloqueada por cena. |
| `MQ203` | `0x00036192` | 31 | 21 | 0 | 1 | 16 | 4 | Alduin's Wall: escolta, puzzle de pilares, cena no Templo Sky Haven. |
| `MQ204` | `0x0002D515` | 39 | 12 | 0 | 0 | 5 | 6 | Garganta do Mundo: Paarthurnax (dragão empoleirado), clima (`Clear Skies`). |
| `MQ205` | `0x0002D516` | 11 | 13 | 0 | 0 | 8 | 5 | Elder Knowledge: transição para Blackreach e item-chave Elder Scroll. |
| `MQ206` | `0x00036193` | 34 | 18 | 1 | 0 | 12 | 6 | Alduin's Bane: flashback (`Time Wound` — controle de câmera/cena) + combate aéreo com Alduin. |
| `MQ301` | `0x00044C56` | 22 | 15 | 0 | 0 | 5 | 3 | The Fallen: armadilha de Odahviing em Dragonsreach (dragão + mobília/trava + diálogo). |
| `MQ302` | `0x00045923` | 63 | 30 | 14 | 0 | 12 | 16 | Season Unending: **conselho com 16 `ALUA` sentados** — risco máximo de mobília (`EVB-ENG-08`) e diálogo protagonista (`EVB-ENG-07`). |
| `MQ303` | `0x00046EF0` | 20 | 16 | 1 | 2 | 5 | 1 | The World-Eater's Eyrie: voo montado em Odahviing + mundo isolado Skuldafn. |
| `MQ304` | `0x00046EF1` | 27 | 14 | 1 | 0 | 5 | 5 | Sovngarde: transição de worldspace, ponte de Tsun, Hall of Valor. |
| `MQ305` | `0x00046EF2` | 20 | 15 | 1 | 0 | 3 | 4 | Dragonslayer: batalha final contra Alduin + `Clear Skies` + 3 heróis. |
| `MQ306` | `0x00046EF3` | 10 | 17 | 0 | 0 | 9 | 8 | Epílogo na Garganta do Mundo (dragões pousando/decolando). |

## 3. Implicações diretas para o roadmap pós-v0.2

1. **Não há necessidade de QER massivo para toda a campanha:** fora `MQ101` (prólogo) e `MQ104` (já implementado), apenas `MQ201` + `MQ201Malborn` apresentam `ALCO -> NPC_`.
2. **Os verdadeiros gargalos cooperativos da campanha principal são transversais e já estão no foco de engenharia:**
   - **Dragões (`EVB-ENG-06`):** `MQ104`, `MQ106`, `MQ204`, `MQ206`, `MQ301`, `MQ303`, `MQ305`, `MQ306`.
   - **Mobília/assentos e carruagem (`EVB-ENG-08`):** `MQ201` (carruagem + festa) e `MQ302` (conselho de paz).
   - **Autoridade de diálogo protagonista (`EVB-ENG-07`):** `MQ102`, `MQ103`, `MQ201`, `MQ202`, `MQ301`, `MQ302`.
   - **Objetos, portas e puzzles (`ObjectService`):** `MS13`, `MQ105Ustengrav`, `MQ202`, `MQ203`.
