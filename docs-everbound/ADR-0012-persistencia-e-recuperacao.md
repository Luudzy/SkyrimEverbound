# ADR-0012 · Arquitetura de Persistência e Recuperação do Servidor (`N43`)

- **Status:** PROPOSTO (Implementação de formato durável **GATED BY APPROVAL** — somente após fechamento do gate v0.2 e aprovação explícita do mantenedor para o marco correspondente).
- **Data:** 2026-12-02
- **Contexto:** Pacotes `N43`–`N45` do programa de engenharia Everbound.

---

## 1. Inventário de estado: o que realmente precisa sobreviver?

Nem todo estado de uma sessão cooperativa deve ser persistido pelo servidor. A separação canônica protege os saves pessoais do jogador e evita corrupção por sincronização indiscriminada:

| Categoria de estado | Dono canônico | Sobrevive a desconexão/reconexão? | Sobrevive a reinício do servidor? | Observação |
|---|---|---|---|---|
| **Personagem do jogador** (save `.ess`, perks, inventário pessoal, quests locais) | Save local do cliente (nunca editado diretamente pelo servidor/ferramentas) | Sim (via engine local) | Sim (via engine local) | Nunca sincronizar `.ess` brutos entre jogadores. |
| **Estado de mundo aceito pelo servidor** (progresso de quests da party/anfitrião, portas/trancas/containers/ativadores modificados, mortes confirmadas de NPCs persistentes, `QER` gerações/aliases ativos) | Servidor dedicado (`World` / serviços) | Sim (enquanto servidor ativo) | **Candidato a checkpoint durável (pós-v0.2)** | Somente identidades canônicas (`GameId` = `ModId` + `BaseId`), nunca ponteiros brutos nem `FormID` temporário `0xFFxxxxxx` sem proveniência. |
| **Estado transitório de simulação** (interpolação de movimento, variáveis de animação, projéteis em voo, `DeferredTaskQueue`, buffers UDP, épocas efêmeras de socket) | Efêmero em RAM | Não (reconstruído ao reentrar na célula) | **Não persistir** | Persistir estado transitório gera stale-state e corrupção de replay. |
| **Cadáveres dormentes (`CorpseDormancy`)** | Piloto experimental (OFF por padrão) | Somente se habilitado e dentro do TTL | **Fora do escopo até aprovação explícita** (`N25`) | Exige distinção entre registro expirado e respawn nativo real. |

---

## 2. Fronteira de commit durável e invariantes obrigatórios (quando aprovado para `N44`)

Qualquer implementação futura (`N44`) deve obedecer a **todos** os requisitos abaixo antes de ser mesclada:

1. **Formato versionado e autodescritivo:** cabeçalho com magic (`EVBCHK01`), `schema_version`, `server_protocol_version`, `mod_load_order_hash` (SHA-256 da lista de plugins ativos), timestamp UTC e checksum **CRC32C/SHA-256** cobrindo o payload integral.
2. **Substituição atômica + retenção de backup:** gravar sempre em arquivo temporário (`world.chk.tmp`) + `fsync`/flush, validar checksum, rotacionar backup anterior (`world.chk.bak.1..N`, padrão `N=3`) e promover via rename atômico. Nunca truncar o checkpoint vigente in-place.
3. **Sem identificadores frágeis:** proibido gravar ponteiros nativos, `entt::entity`, IDs de socket ou `FormID` runtime `0xFFxxxxxx` desacoplados de `GameId` + proveniência/geração.
4. **Idempotência e replay limitado:** transações no journal incremental (se adotado) carregam `(session_epoch, tx_seq)` monotônico; duplicatas são descartadas idempotentemente.
5. **Falha segura e legível ao usuário:** checkpoint corrompido, truncado ou de `schema_version`/`mod_load_order_hash` incompatível **recusa carregar com mensagem legível** e preserva o arquivo intacto (nunca apaga nem restaura silenciosamente sem autorização explícita do operador).
6. **Privacidade e exclusão proprietária:** nenhum caminho pessoal de usuário, credencial, dump de memória ou ativo proprietário da Bethesda entra no checkpoint ou artefatos de diagnóstico.

---

## 3. Plano de migração, testes e drills obrigatórios (`N45`)

Antes de promover qualquer persistência para beta/estável, os seguintes testes automatizados e drills em fixture isolada serão obrigatórios:
- Reinício limpo do servidor e reconexão de 2 clientes verificando convergência de quests da party, portas/trancas/containers e NPCs mortos persistentes.
- Interrupção forçada (`TerminateProcess`/`SIGKILL`) durante escrita de checkpoint comprovando que o último checkpoint válido sobrevive intacto.
- Rejeição limpa de arquivo truncado, checksum inválido, versão futura desconhecida e `mod_load_order_hash` divergente.
- Drill documentado de backup/restauração explícito em ambiente descartável (sem sobrescrever saves pessoais).

---

## 4. Decisão atual

- **`N43` (Inventário e ADR):** **CONCLUÍDO** por este documento.
- **`N44` (Implementação de checkpoint/journal) e `N45` (Testes de falha/restauração):** mantidos em **`GATED-BY-APPROVAL`** até fechamento do gate Engine Integration v0.2 e autorização explícita do mantenedor para iniciar persistência durável.
