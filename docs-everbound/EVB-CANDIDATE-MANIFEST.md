# EVB-MANIFEST · Manifesto Reproduzível de Candidato QA (`N53` / `N57`)

**Data:** 2026-12-02  
**Branch:** `everbound-dev`  
**Commit fonte dos binários compilados:** `4499ec16` (inclui Principal `N01`–`N64` + Codex Lotes 1, 2 e 3 integrados: `10eeeb40`, `8fd5f576`, `4499ec16`)  
**Baseline upstream:** Skyrim Together Reborn v1.8.4 (`54b3a858e228dc8807ed65bc3f9ac3c3f81b610d`)  
**Runtime alvo:** Skyrim Special Edition `1.7.104.0` (`SkyrimSE.exe` SHA-256 `846efccf0c1374d71f892907f46549560f2fcb0a75cb87a3eed438baa0f1402f`) + Address Library `versionlib-1-7-104-0.bin`  
**Toolchain:** MSVC 2026 (x64 `releasedbg`), xmake 3.1.2  
**Pasta QA isolada staged:** `testlab/reports/engine-qa-v02a/bin-4499ec16`

---

## 1. Identidade e hashes SHA-256 dos binários (`verify_build_identity.py`: `CONSISTENT`)

> Nota `N53`/`N96`: o cache de `git_tag` do xmake embutiu a string coerente `v1.8.4-162-g8fd5f576` nos 4 binários compilados a partir do fonte `4499ec16`; todos concordam integralmente no handshake.

| Artefato | Identidade Embutida | SHA-256 |
|---|---|---|
| `SkyrimTogether.exe` | `v1.8.4-162-g8fd5f576` | `31cc1aa9f7aa91f3535b37254d9eda182857b5bc45e79d88df25d688dcd89fad` |
| `STServer.dll` | `v1.8.4-162-g8fd5f576` | `7d263b891bd3608a7a864ee23412fec7e80e230c4f72754758c9ee16b75b8879` |
| `SkyrimTogetherServer.exe` | `v1.8.4-162-g8fd5f576` | `694ccac859e43f4833e8f7cd69ec3801f824a1b607ecfde0b3cd07eb196d74d3` |
| `everbound_headless.exe` | `v1.8.4-162-g8fd5f576` | `704568f3ab9e9814afc254c75842f755a67726459ee1f9d1174b4db5b4be806e` |
| `EarlyLoad.dll` | — | `aa8b473247b411dde1d9709b92a167fbe8f31d91243fc6af854077421a70f4f7` |
| `TPProcess.exe` | — | `21664e53710f01dc6c78ed818b4975c73de8aafcf7b2687f8e820dca9d795bc5` |
| `TPTests.exe` | — | `0c3ff3644ecfac52fbadf0fc9867d21ee73dcf1c8acec59aafccb41167330341` |

---

## 2. Estado dos submódulos

| Submódulo | Commit | Observação |
|---|---|---|
| `Libraries/TiltedConnect` | `e6f5759364a64462e717db1153781a7eae26a13e` | Limpo |
| `Libraries/TiltedHooks` | `d7c175b86975679eb05883c097d7eb1c2165226a` | Limpo |
| `Libraries/TiltedReverse` | `55ee3f29c62fea247148e57b94ec4941055139ed` | Limpo |
| `Libraries/TiltedUI` | `0bec46b174d730832cbe0a10e8162bf6b0d3d66b` | Modificação local preexistente preservada fora dos commits |

---

## 3. Evidência de verificação associada a `4499ec16`

- **Unitária (`Tools/Scripts/run-unit-tests.ps1`):** `RESULT: OK` — `TPTests` **130/130** (29.497 asserções), `Console_Tests` **6/6**, `Resources_Tests` **13/13** (`ESLoader_Tests` e `TiltedReverse_Tests` mantidos explicitamente em `KNOWN-FAIL` em `docs/TESTING.md`).
- **TestLab (Lote 3 sobre `4499ec16`):** `test_movement_order.py` + `test_replication_profile.py` + `test_server_soak.py` — **24/24 PASS** (`141,12 s`, cobrindo relays A→B→A, transferências consecutivas de ownership na mesma sessão, hold probes de shutdown limpo e soaks 2/4/8 clientes com `/allocatorstats`).
- **TestLab (varredura ampla de 15 módulos sobre `8fd5f576`, servidor inalterado até `4499ec16`):** **84/84 ativos PASS** + 1 `xfail` documentado (`test_origin_inventory_correction_survives_two_clamped_operations_in_one_budget_window`).
- **Runtime 1.7.104.0:** smoke ao vivo de 2 clientes simultâneos (`-EquipmentPilot` 7/7 hooks) validado em `bin-13661572`; `bin-4499ec16` pronto para smoke imediato assim que o Steam estiver aberto no desktop. Gate v0.2 permanece **ABERTO** aguardando rodada interativa humana V0/V1/V2 e aprovação do mantenedor.

---

## 4. Exclusões de privacidade e conformidade (`N57` / `N63`)

- **Licença:** GPL-3.0 (créditos upstream Skyrim Together Reborn preservados).
- **Excluídos do pacote/repositório:** saves pessoais (`2074/2074` verificados intactos fora do pacote), binários/ESMs proprietários da Bethesda, credenciais, minidumps e pastas temporárias locais.
