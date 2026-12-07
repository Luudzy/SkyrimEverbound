# Checklist de Release Offline — Skyrim Everbound 1.0 (Rascunho)

> **Status atual: release candidate pendente.** A matriz de finalização acompanha CI, testes e certificação por SHA.
>
> Referencia: [docs-everbound/PLANO-OFFLINE-ATE-1.0.md](PLANO-OFFLINE-ATE-1.0.md) (Item 7) e [docs/TESTING.md](../docs/TESTING.md).
> Os registros de empacotamento abaixo incluem a linha de base histórica pré-beta.

---

## 1. Geracao e verificacao de manifesto / hashes

Script: [testlab/scripts/package_manifest.py](../testlab/scripts/package_manifest.py)
Teste unitario: [testlab/tests/test_package_manifest.py](../testlab/tests/test_package_manifest.py) (**PASS**: 2/2 testes em `0.08s` via `testlab\.venv\Scripts\python.exe -m pytest tests/test_package_manifest.py -v`).

Comandos de uso:

```powershell
# Gerar manifesto JSON e SHA256SUMS.txt de um diretorio de build/pacote
.\testlab\.venv\Scripts\python.exe testlab/scripts/package_manifest.py `
  --dir build/windows/x64/releasedbg `
  --include *.dll *.exe `
  --out dist-manifest.json `
  --sha256sums SHA256SUMS.txt

# Verificar integridade contra o manifesto (modo estrito detecta arquivos extras)
.\testlab\.venv\Scripts\python.exe testlab/scripts/package_manifest.py `
  --dir build/windows/x64/releasedbg `
  --verify dist-manifest.json `
  --strict
```

### Resultado real executado sobre `build/windows/x64/releasedbg/*.dll` e `*.exe`

- Comando executado: `.\testlab\.venv\Scripts\python.exe testlab/scripts/package_manifest.py --dir build/windows/x64/releasedbg --include *.dll *.exe`
- Timestamp UTC: `2026-11-29T14:28:32Z`
- Arquivos encontrados: **21** (`323924184` bytes no total)
- Nota: este diretorio contem binarios pre-existentes no workspace (nao recompilados nesta tarefa), incluindo executaveis de teste (`*Tests.exe`) e `everbound_headless.exe` alem dos binarios de runtime. Em um pacote de distribuicao final, excluir `*Tests.exe` e `.pdb` (ver `windows.yml`).

| Arquivo | Tamanho (bytes) | SHA-256 |
| --- | ---: | --- |
| `Console_Tests.exe` | 1132032 | `358c100e3c2f1e5c84a86fb8c7d2c9fb3eb8993f243bc112c66591d26f0aa3cc` |
| `ESLoader_Tests.exe` | 1170432 | `96c1d4a6d1c117c423cb6fb718ba59ea53d9aacfa77ac9d9df2ed8c923e7cf43` |
| `EarlyLoad.dll` | 103424 | `3ff4b5f2b88debce1766674d2b694028d77a52d3a32f36ec4af371ff8ccdf035` |
| `Resources_Tests.exe` | 888832 | `7c87adb91c65d2baf744b2f29b55d95d4acbb0d471c8fca5f8f1a4cbf5ccbc9f` |
| `STServer.dll` | 7365632 | `bbe66bf932e3070beae84b7390656c0ad432c442f5472578b191d840c1a9513a` |
| `SkyrimTogether.exe` | 6679040 | `ef9a87e86df8a166d23c1d5cd08bb478145ff47660a2779438899126a18ffb2a` |
| `SkyrimTogetherServer.exe` | 873472 | `09475d9849e26099d2a35622c2104f9c24c5aa680889133695dace24fd94182c` |
| `TPProcess.exe` | 950272 | `639c0fdad2e062bbb10d6717a3fd558a4d0331aaa478df3209b9f645aa53180d` |
| `TPTests.exe` | 1247232 | `dc38066bc78a269302cef16dd2f0f9708cea1d388ead0950222c672540317b60` |
| `TiltedReverse_Tests.exe` | 830976 | `01ad2bae52b0d9df0f1da2ab58f333bef0b650a940f388548cc448e6c7b4cfb0` |
| `chrome_elf.dll` | 1799168 | `9c4d5aa01141e984854c3ecc837cf80fe3987230c3ffaa5474dfdf77ba6d95fd` |
| `d3dcompiler_47.dll` | 4741480 | `c8e25abd3d45dfb55966a74613258c39b4a83ea2ac77f2f80903499f4d5c03f0` |
| `discord_game_sdk.dll` | 3488768 | `a6b6d7df00a58dc50248d91048578d0fe52182286b487ef89a961fd10467dbd1` |
| `dxcompiler.dll` | 25945600 | `ef7b3e6d6c77badb6a59ef1c092cea19a9565582c0edebc4574ae431656904ad` |
| `dxil.dll` | 1503600 | `436f128f22050ae27323da61321a469de0678def7a4e6d86f9ccad4858724f0a` |
| `everbound_headless.exe` | 2572800 | `cc378cc2c36f28964ada896594ba676906766a231a7e93592066d573ff1d9f8f` |
| `libEGL.dll` | 503296 | `c86c108ededfb623baa8b9f415263dd138ed7c1d03a6dc7d292ee94292e1a5b5` |
| `libGLESv2.dll` | 7999488 | `b52f96401cf71c4e78e266ae0695ab3e76a68828aec88c8bf99a21674a51bc94` |
| `libcef.dll` | 247801856 | `c1aa5b698de3f82c5cd130f58cc4b6d6309a3a14225d3b2c40e40ae89bfbc683` |
| `vk_swiftshader.dll` | 5403648 | `a388930ec518b3a1518630155f12f6a8bb1e748914dcea1c1680e3494a22b2bde` |
| `vulkan-1.dll` | 923136 | `9b2d9689bd90b47353aa34a2ce7f1b271bfba1dcb007061acf2fe4a90c76be74` |

---

## 2. Procedimento de Rollback

1. **Saves e INIs do usuario:** antes de testar qualquer pacote candidato, gerar backup fora do repositorio com `testlab/scripts/saves_guard.py backup --to <dir-externo>` e validar apos a sessao com `saves_guard.py verify --backup <dir>`. Em caso de regressao, restaurar a pasta de backup manualmente.
2. **Binarios do cliente/servidor:** manter o pacote baseline `v1.8.4` (`54b3a858`) arquivado separadamente (com seu proprio `manifest.json` / `SHA256SUMS.txt`). Para reverter, substituir integralmente o diretorio de instalacao pelo pacote `v1.8.4` e conferir com `package_manifest.py --verify`.
3. **Flags experimentais:** caso a regressao ocorra em recurso protegido por flag (ex.: `-EquipmentPilot`), remover a flag na linha de comando do launcher para retornar ao caminho legado sem reinstalar o pacote.
4. **Codigo/release:** em caso de tag ou release defeituosa, nao reescrever tags ja publicadas; publicar patch ou reverter no branch de integracao somente com autorizacao do dono.

---

## 3. Rascunho de Notas de Versao (1.0 — NAO PUBLICAR)

- **Escopo alvo:** Skyrim Special Edition `1.7.104.0` no Windows x64. A configuração de build `1.6.1170` continua disponível e carece de certificação da 1.0.
- **Resumo de mudancas:** *[preencher apenas com itens verificados e mesclados no branch de release no momento do corte]*.
- **Limitacoes conhecidas:** *[listar todos os itens `BLOCKED` / `NOT_RUN` ou restricoes de questlines/mods nao testados conforme `docs/TESTING.md`]*.
- **Conformidade de fonte/licenca:** conferir `LICENSE` e licencas de submodulos/terceiros antes do empacotamento publico.
- **Integridade:** anexar `manifest.json` e `SHA256SUMS.txt` gerados exclusivamente a partir do pacote final (sem `*Tests.exe` nem `.pdb` no zip de usuario; `.pdb` em pacote de simbolos separado).

---

## 4. Gates de `docs/TESTING.md` — Estado Atual Honesto

| Gate (`docs/TESTING.md` § Release gates) | Estado | Evidencia / Motivo |
| --- | --- | --- |
| Zero P0/P1 abertos reproduziveis no escopo suportado; sem corrupcao de save ou vulnerabilidade critica exploravel | **NOT_RUN** | Requer triagem final pos-implementacao e testes de regressao completos antes do corte 1.0. |
| Build limpo cliente Windows e servidor Windows/Linux, instalacao de pacote testada e handshake de protocolo compativel | **NOT_RUN** | Builds Windows e Linux passaram nos commits de integração. Instalação isolada e handshake do SHA congelado permanecem pendentes. |
| Matriz core completa (`QA-001`..`QA-014`) e campanha principal com 2 jogadores, mais cenarios de 4 e 8 jogadores | **BLOCKED** | Exige jogo instalado em desktop interativo, 2 a 8 clientes reais e sessoes supervisionadas em runtime. |
| Sessao ininterrupta de 12 h com 2 jogadores e soak de 24 h do servidor com churn representativo (`QA-013`) | **BLOCKED** | Sessao de 12 h exige runtime real; soak atual em `testlab` nao fecha `QA-013` completo nem foi executado por 24 h. |
| Zero duplicacao/perda em transacoes de inventario confirmadas (`QA-004`/`QA-005`), sem corrupcao de save, drills de backup/restore | **NOT_RUN** | Verificacao completa em jogo pendente. |
| Sem regressao material de desempenho vs baseline `v1.8.4` (`54b3a858`) | **BLOCKED** | Exige execucao pareada em jogo contra o baseline `v1.8.4`. |
| Revisao independente para mudancas de alto risco, notas de versao, limitacoes conhecidas, rollback, licenca/fonte e hashes de artefato | **NOT_RUN** | Rascunho de checklist, rollback e script de manifesto criados offline (`package_manifest.py` + `test_package_manifest.py`: **PASS** 2/2); revisao final do corte 1.0 pendente. |

## 5. Changelog de trabalho e corte do candidato

- A replicação de HP, estado de arma, facções e declínio de posse preserva o estado local enquanto o transporte recusa a publicação. A validação de pacotes na pré-autenticação e os vetores fixos de protocolo fazem parte do lote integrado em a68c07f9.
- O servidor mantém a recuperação de inventário elegível após recusas locais em 7c1fdf28. O protocolo v6 em 232bce57 confirma a mesma revisão que o servidor admitiu para a operação. Pares com o contrato v5 conservam o recibo anterior, e o servidor exige identidade de build pareada.
- O cliente correlaciona recusas às tentativas da UI e cancela a resolução pendente no ciclo de conexão ajustado em a6e0e02f.
- O ciclo de vida de atores temporários usa a identidade de alocação para distinguir FormIDs reciclados em bfdcc994. O Antigravity verificou BUG-05 com injeção de 0, 1 e 6 tentativas de spawn interrompidas em v1.8.4-223-gffd22c17, incluindo reuso do FormID no cenário de seis interrupções. A regressão será repetida no SHA congelado.
- A configuração obrigatória de Modo Protagonista e o oráculo de conservação reaproveitado do Antigravity estão integrados em cfbcff4f. A certificação do comércio legítimo, diálogo e progressão do anfitrião requer rodadas em jogo.

- O ajuste STAB-026 usa a posição de repouso já recebida do dono. O Antigravity verificou cadáveres humanoides e quadrúpedes, saque e reentrada de célula. Os lotes de morte adiada e atribuição de crédito mantêm seus resultados de revisão e testes registrados separadamente.
- A publicação de facções usa lotes com limite por pacote e preserva snapshots recusados para a próxima tentativa. A recuperação de inventário distingue recusa estrutural de serialização e falta de memória. O INV-I3 permanece aberto para a recuperação da mutação nativa nas duas pontas da transferência.

O corte final precisa fixar o SHA e repetir os gates G1–G10. A matriz identifica a recuperação da fila de inventário, a posição de saque/cadáver e a certificação nativa como pendências do programa. Os artefatos de desenvolvimento já verificados servem de referência para instalação isolada. Use o guia de operação para instalar, atualizar, voltar ao build anterior e enviar diagnósticos. [Matriz de finalização](EVERBOUND-V1-FINALIZATION-MATRIX.md) · [Guia de operação](EVB-GUIA-BETA-OPERACAO-E-ROLLBACK.md)
