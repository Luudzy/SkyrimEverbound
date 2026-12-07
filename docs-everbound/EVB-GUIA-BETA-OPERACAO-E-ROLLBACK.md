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
2. Arquive a pasta do candidato atual. Reative o conjunto anterior verificado de cliente e servidor e confira a configuração correspondente.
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

## 5. Instalação e atualização de candidato 1.0

Use o ZIP jogável Windows x64 do SHA de referência indicado pela equipe. Compare o nome do artefato e o manifesto com o SHA registrado na matriz de finalização. O ZIP deve conter cliente, servidor, UI e os arquivos de dados do mod. Os símbolos ficam no artefato separado para diagnóstico. O pacote Windows #44 de a68c07f9 é um registro histórico de empacotamento. A matriz indica o SHA que deve ser usado para a validação atual. O ambiente-alvo usa Skyrim SE 1.7.104.0 em Windows x64. USSEP, SSE Engine Fixes e SkyUI são opcionais.

1. Extraia o pacote em uma pasta exclusiva para esse SHA. Verifique os arquivos contra manifest.json e SHA256SUMS.txt. Mantenha o manifesto ao lado da pasta extraída. No checkout do projeto, execute `python testlab/scripts/package_manifest.py --dir 'C:\Everbound\candidate' --verify 'C:\Everbound\manifest.json' --strict`, ajustando os caminhos conforme a extração.
2. Instale os arquivos do mod no perfil isolado conforme o layout do pacote, com SkyrimTogether.exe e TPProcess.exe no mesmo diretório da UI e dos componentes CEF. Execute o launcher pelo perfil usado para os testes.
3. Preserve uma cópia da configuração do servidor. Com o servidor parado, mantenha o pacote antigo arquivado e instale o novo cliente e servidor juntos. Use as mesmas versões para todos os jogadores, inclusive quem reconectar depois de um upgrade.
4. Para voltar, encerre a sessão via /quit, confirme a saída do servidor e dos clientes e reative o pacote anterior completo, acompanhado de sua configuração. Mantenha saves e arquivos originais do Skyrim fora das trocas de pasta. Registre a volta no relatório de execução.

### Configuração do servidor

Use a configuração incluída em `config/STServer.ini`. Para consultar os valores padrão, abra PowerShell na pasta extraída `SkyrimTogetherReborn` e execute `.\SkyrimTogetherServer.exe --generate-config 'config/STServer.example.ini'`. Compare o exemplo com a configuração da instância. O servidor Everbound 1.0 mantém bProtagonistMode=true. Configurações antigas com valor falso são normalizadas na inicialização e o console bloqueia alterações dessa opção. Ajuste senha, nome e porta na seção [GameServer]. Para sessões privadas, mantenha bAnnounceServer=false na seção [LiveServices] e compartilhe a senha somente com os participantes. Na primeira sessão, confira o SHA, o Modo Protagonista e a conexão de cada jogador pelos logs. Para sessões de teste, use rede local ou loopback e perfis de personagem descartáveis.

Os fluxos de pickup e drop continuam disponíveis. O servidor inicia com `bEnableItemDrops=false`. Com a opção experimental ligada, o pickup de outro jogador pode deixar a representação temporária do item no chão de um cliente.

### Falhas de instalação e diagnóstico

| Sinal | Verificação |
| --- | --- |
| UI vazia | Confirme a pasta UI e as bibliotecas CEF no manifesto do mesmo pacote e verifique a saída de TPProcess. |
| Versão incompatível | Compare a identidade do launcher com o servidor e aplique a atualização pareada. |
| Servidor não recebe o cliente | Confira IP, porta UDP configurada, instância que está ouvindo e senha do ambiente. |
| Ator ou cadáver em posição incorreta | Registre anfitrião/convidado, célula, hora, SHA, ServerId/epoch se disponíveis e qual lado perdeu interação ou visão. |
| Crash ou congelamento | Preserve logs de ambos os clientes e servidor, passos, horário, código de saída e arquivo de dump quando disponível. Identifique o pacote de símbolos do mesmo SHA para análise privada. |

As notas finais de versão dependem do SHA congelado. Os itens nativos ainda abertos, a capacidade testada, os riscos de inventário e o status de performance devem ser copiados da matriz e dos resultados daquele candidato.
