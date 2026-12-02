# EVB-OPS · Guia de Operação, Instalação Segura, Rollback e Relato de Bugs (`N56` / `N59`)

**Estado atual:** pré-beta técnico em desenvolvimento (`everbound-dev`). **Não é uma release pública**; qualquer abertura de beta público requer fechamento do gate v0.2 e aprovação explícita do mantenedor.

---

## 1. Escopo suportado e limitações conhecidas (congelamento pré-beta)

- **Runtime alvo primário:** Skyrim Special Edition **1.7.104.0** (Steam, Windows x64) + Address Library `versionlib-1-7-104-0.bin`.
- **Opção legada retida:** build `1.6.1170` (`TP_SKYRIM_1_6_1170`) preservado para compatibilidade de código, **sem certificação v0.2**.
- **Jogadores alvo:** **2–8 jogadores** cooperativos (4–8 ainda pendente de certificação real em jogo; 16 jogadores é pesquisa experimental fora da promessa de release).
- **Início suportado da campanha:** após o prólogo de Helgen (`MQ101`). O prólogo com carruagem (`MQ101`, 17 `ALCO NPC_`) permanece experimento separado de alto risco (`EVB-QER-CATALOGO-CAMPANHA.md`).
- **Recursos experimentais desligados por padrão:**
  - `CorpseDormancy` (somente opt-in no servidor).
  - `TP_PROTAGONIST_DIALOGUE_BLOCK=1` (somente opt-in por variável de ambiente no cliente até validação em jogo `P04-1`–`P04-3`).
- **Fora de escopo:** chat de voz integrado, suporte a centenas de mods arbitrários, arquitetura MMORPG, adoção de CommonLibSSE (ADR-0011).

---

## 2. Instalação isolada segura e proteção de saves pessoais

1. **Backup obrigatório antes do primeiro teste:** copie `%USERPROFILE%\Documents\My Games\Skyrim Special Edition\Saves` para uma pasta externa e valide a contagem/hashes (em QA interno, usamos `testlab/scripts/saves_guard.py`).
2. **Use perfil isolado (ex.: MO2 portátil com `LocalSaves=true` e `LocalSettings=true`):** nunca rode candidatos de teste diretamente sobre seus saves pessoais de campanha.
3. **Verificação de identidade de build:** cliente (`SkyrimTogether.exe`) e servidor (`SkyrimTogetherServer.exe` + `STServer.dll`) devem vir do **mesmo candidato** (`python testlab/scripts/verify_build_identity.py ...` retornando `CONSISTENT`). Nunca contorne o handshake para misturar binários.
4. **Hospedagem do servidor dedicado:**
   - Windows x64 (`SkyrimTogetherServer.exe` + `STServer.dll`) ou Linux amd64/arm64.
   - Use `bAutoPartyJoin=true` e Modo Protagonista habilitado para sessões cooperativas guiadas pelo anfitrião.
   - Encerre sempre com `/quit` no console para acionar o aviso de shutdown limpo e drenagem sem transferências espúrias.

---

## 3. Troubleshooting rápido e Rollback limpo

| Sintoma | Causa provável | Ação segura |
|---|---|---|
| MO2 abre mas o jogo não inicia (`Launch Steam`) | Cliente Steam não está aberto/autenticado | Abra o Steam normalmente antes de iniciar o launcher pelo perfil isolado. |
| Handshake rejeitado na conexão | Versão/build divergente entre cliente e servidor | Conferir `verify_build_identity.py` e atualizar ambos para o mesmo pacote candidato. |
| Crash durante pré-voo/attach de hooks (`-EquipmentPilot`) | Versão de `SkyrimSE.exe` diferente de `1.7.104.0` ou plugin externo conflitante | Remover `-EquipmentPilot` (volta ao caminho legado V1) e coletar log sem enviar saves pessoais. |
| Desconexão durante tela preta de respawn | Interrupção de rede no meio da morte | Reconectar ou reiniciar o cliente; a partir do endurecimento de `PlayerService`, desconexão restaura godmode, fade e estado de cobrança automaticamente. |

### Procedimento de rollback (ambiente descartável)

1. Encerre servidor (`/quit`) e feche `SkyrimTogether.exe` / `TPProcess.exe` (confirme 0 processos órfãos).
2. Remova a pasta do candidato atual (`bin-<sha>`) e restaure a pasta do candidato anterior verificado (ou upstream `v1.8.4` limpo).
3. Valide que nenhum arquivo da pasta `Data` do jogo base nem dos saves pessoais foi alterado (`saves_guard.py`).

---

## 4. Política de privacidade e formato padrão de Bug Report (`N59`)

**Nunca anexe nem publique:** saves pessoais sem revisão, credenciais, tokens, executáveis/ESMs proprietários da Bethesda ou dumps completos contendo caminhos pessoais sem consentimento explícito.

### Modelo mínimo de relato de bug

```markdown
- **Build Identity (cliente e servidor):** `<tag + SHA-256 ou nome do pacote>`
- **Runtime:** Skyrim SE `1.7.104.0` (mods extras: nenhum / lista)
- **Papel na sessão:** Anfitrião (líder da party) | Convidado | Solo
- **Jogadores conectados:** `N` (local LAN / internet, RTT aproximado)
- **Local / Quest / Estágio:** `<célula ou worldspace>`, `<EDID/estágio se aplicável>`
- **Passos para reproduzir:**
  1. ...
  2. ...
- **Resultado esperado vs observado:** ...
- **Consentimento de logs/dump:** [ ] Logs sanitizados anexados  [ ] Minidump anexado com ciência de revisão privada
```

Todo bug reproduzível de gravidade P0/P1 reportado em beta **reabre automaticamente** o gate de evidência afetado.
