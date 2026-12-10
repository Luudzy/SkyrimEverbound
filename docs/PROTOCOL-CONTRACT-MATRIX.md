# Matriz de contratos de mensagens de ator (auditoria de protocolo, 2026-12-01)
Base: commit b857ee00 + correção de saúde. Método: leitura dos campos em `Code/encoding/Messages/*.h` e dos handlers do servidor em `Code/server/Services/*.cpp` (script de varredura: campos e uso de época/dono/alcance/limites). **Leitura, não prova de comportamento em jogo.** Colunas "Geração" e "Revisão": o `ServerId` é o id EnTT do servidor (20 bits de índice, 12 bits de versão); a versão muda quando o índice é reaproveitado (observado: 0x200028, 0x10009F e 0x200096 para a mesma referência), então a versão distingue recriações até o wraparound. O `ServerId` completo não garante identidade sem limite de tempo ou entre sessões.

Legenda do servidor: **E** valida época de posse; **D** valida dono atual; **A** valida alcance (célula do remetente vs. entidade); **L** limites/tamanho. "—" = não valida.

## Enquadramento e entrega pelo transporte

O receptor verifica o limite descomprimido antes de reservar memória. O servidor admite até 512 KiB enviados pelo cliente e o cliente admite até 1 MiB enviado pelo servidor, contando o byte de enquadramento. A autenticação comprimida continua disponível dentro desse limite.

Um retorno positivo de `Send` indica admissão pelo GameNetworkingSockets. A entrega e a aplicação têm confirmações próprias quando o protocolo as exige. O servidor só publica a entrada de um jogador depois de admitir a resposta de autenticação, a lista de strings e a lista inicial de jogadores.

## Cliente → servidor
| Mensagem | Entidade | Época na mensagem | Validação no servidor | Canal | Observações / lacunas |
|---|---|---|---|---|---|
| ClientReferencesMoveRequest (movimento) | por id | obrigatória com `kCapMovementOwnershipEpoch` | E, D, A (relay) | não confiável | O servidor aceita somente ticks crescentes por entidade e época. Uma nova época pode iniciar com um tick menor. |
| RequestActionEvents | por id | opcional (`OwnershipEpochs`) | E, D, L, A | confiável | Época opcional por compatibilidade; ações de dono antigo são descartadas e logadas |
| DrawWeaponRequest | Id | opcional | E, D | confiável | — |
| RequestActorValueChanges / MaxValue | Id | sim | E, D, A | confiável | — |
| RequestDeathStateChange | Id | sim | E, D, A | confiável | Morte é aplicada ao servidor e relayed; descartes agora logam (STAB-019b) |
| RequestEquipmentChanges | ServerId | sim | E, D, L, A | confiável | — |
| RequestInventoryChanges | ServerId | sim (+ OperationId) | E, D, A | confiável | OperationId evita repetição |
| RequestInventorySnapshot | ServerId | sim (+ Cookie) | E, D, L, A | confiável | Recuperação solicitada, limitada e negociada |
| NotifyCausalInventoryCorrection / InventoryCorrectionApplied | ServerId | sim (+ OperationId) | E, D, L, A | confiável | Capability v5 para correção causal. O ACK v6 com bit 0x20 também identifica a revisão admitida correspondente. O cliente confirma após aplicar e verificar. |
| RequestInventoryTransfer / RequestInventoryTransferRecovery / NotifyInventoryTransferResult / NotifyInventoryTransferObservation / InventoryTransferApplied | SessionToken (64-bit SessionId + 128-bit secret) + OperationId + pontas | sim, nas duas pontas | IDs completos, época, classificação `IsContainer`, alcance, capacidade e revisão | confiável | ADR-0017, v7 / `0x40` (depende de `0x04\|0x10\|0x20`). Commit pareado atômico, observadores limitados por revisão, confirmação por recibo e recuperação somente-leitura entre sessões com token CSPRNG. |
| EnvironmentalHitRequest / NotifyEnvironmentalHit | Alvo (GameId), célula, ator atacante (ServerId do dono) | sim: atacante precisa ser do remetente (personagem ou `OwnerComponent`), mesma célula, orçamento por remetente e por alvo | GameIds, flags 0x0F, fonte e projétil com tipo validado no receptor | confiável | v7, capability `0x80` (`kCapEnvironmentalHit`, mascarada no 1.6.1170). Replica só o hit raiz de uma cadeia ambiental; o par só é enviado depois de o alvo avançar de estágio de destruição. O peer reproduz um `TESHitEvent` com o ator remoto como agressor apenas em alvo intacto. Não cobre late join, reconexão nem retorno à célula. Ver `docs-everbound/EVB-RQ-STAB030-ROOT-HIT.md`. |
| RequestOwnershipClaim / Transfer | ServerId | sim | E (D) | confiável | — |
| MountRequest | Rider/Mount | sim (ambos) | E, D, A | confiável | — |
| AssignCharacterRequest | ReferenceId | — (criação) | E/D no caminho de adoção, L | confiável | QER: decisão por `ClassifyRegistration` (b857ee00) |
| **RequestHealthChangeBroadcast** | Id | **não** | **antes: nenhuma** (qualquer jogador alterava a saúde de qualquer ator); **agora: A + delta limitado** | confiável | **Corrigido** (ver abaixo). O atacante normalmente não é o dono, então dono/época não se aplicam |
| DialogueRequest / SubtitleRequest | ServerId | não | D, A | confiável | Sem época: fala de dono antigo ainda passa se ele for o dono atual na hora |
| NewPackageRequest, RequestRespawn, RequestFactionsChanges | ActorId/— | não | D (A) | confiável | Sem época |
| SpellCast/Interrupt/AddTarget/RemoveSpell/ProjectileLaunch | por id | não | D, A | confiável | Sem época |
| RequestQuestUpdate | quest | — | modo protagonista | confiável | Convidado ignorado (logado) |
| ActivateRequest, LockChangeRequest, AssignObjects, ScriptAnimationRequest | objeto | — | **nenhuma validação de dono/alcance encontrada pela varredura** | confiável | Objetos, fora do escopo atores; **não auditado a fundo** |

## Servidor → cliente
| Mensagem | Entidade | Época | Lacunas |
|---|---|---|---|
| CharacterSpawnRequest | ServerId | sim | — |
| NotifyOwnershipTransfer | ServerId | sim | — |
| NotifyActorValueChanges/MaxValue, NotifyDeathStateChange, NotifyEquipmentChanges, NotifyInventoryChanges, NotifyInventorySnapshot | Id | sim | — |
| ServerReferencesMoveRequest | por id | obrigatória com `kCapMovementOwnershipEpoch` | O receptor valida a época antes de inserir o snapshot no PlaybackClock. Ainda pode reordenar por tick dentro da época recebida. |
| NotifyActionEvents | por id | **não** | O servidor filtra por dono atual antes do relay; o cliente não revalida época |
| NotifyDrawWeapon, NotifyHealthChangeBroadcast | Id | **não** | — |
| NotifyRemoveCharacter | ServerId | **não** | **Não distingue** destruição explícita, perda de interesse, descarga de célula, substituição de quest ou fim de sessão — o cliente trata tudo como "remover" (ver ADR-0015) |
| NotifyActorTeleport | FormId | **não** | Resultado do teleporte antes era logado como sucesso mesmo com falha (corrigido, STAB-039) |
| NotifyMount, NotifyRespawn, NotifyDialogue, NotifySubtitle, NotifyScriptAnimation, NotifyFactionsChanges | ids | **não** | — |

## Correção aplicada (evidência)
**RequestHealthChangeBroadcast** (`ActorValueService::OnHealthChangeBroadcast`): a única verificação era `isfinite`. Qualquer cliente autenticado podia reduzir/alterar o valor de saúde guardado de qualquer entidade (inclusive de outro grupo ou de outra worldspace) com magnitude arbitrária, e o servidor retransmitia o delta aos jogadores em alcance. Agora: |delta| ≤ 100000 e o remetente precisa estar no alcance da entidade (mesmo predicado do relay). Testes: `testlab/tests/test_health_broadcast.py` — remetente em outra worldspace ignorado, remetente próximo continua aplicado, delta absurdo ignorado (3 passam). Limite: a saúde no servidor segue sendo apenas espelho (TODO original).

## Lacunas registradas (não corrigidas, sem evidência de falha em jogo)
1. Movimento v4: uma época recebida deve ser não zero e igual à atual. Uma época ausente só é aceita de um peer sem a capability negociada. Com a capability, um snapshot do próximo dono que chega antes da transferência confiável é descartado; o próximo snapshot válido retoma o fluxo. Na entrada do servidor, snapshots atrasados ou repetidos não são retransmitidos. Para jogadores, o servidor atualiza a célula canônica pela entrada de célula confiável e descarta snapshots de outro interior ou worldspace antes de atualizar o tick. No mesmo worldspace exterior, snapshots ainda podem mover o ator entre células. Permanecem pendentes a proteção descendente contra snapshots já retransmitidos antes da transição, o caso A→B→A dentro da mesma época e a validação em jogo.
2. Mensagens de relay sem época; cliente não revalida.
3. `NotifyRemoveCharacter` sem motivo (bloqueia dormência de cadáveres, ADR-0015).
4. Objetos (Activate/LockChange/AssignObjects/ScriptAnimation) sem validação de dono/alcance aparente.
5. **Threads:** no P2, o handler "Actor removed" executou em 6 threads diferentes, "Applied 3D" em 7 e "Transferring ownership" em 6 na mesma sessão; `RunnerService` deveria drenar tudo em `OnUpdate`. Contrato de afinidade de thread dos handlers **não verificado** e o registro EnTT não tem trava aparente; hipótese de corrida **não confirmada**. Próximo passo: gravar o thread id no flight recorder (já registrado) e correlacionar com o dump.
