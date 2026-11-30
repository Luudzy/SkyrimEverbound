# ADR-0012: Negociação de protocolo e validação de mensagens

Status: Proposto. **Fase (a) implementada offline em 2026-11-29, não verificada em jogo.** Fases (b) e (c) não implementadas. Relacionado: ADR-0002, EVB-NET-01.

## Contexto

O servidor aceita um cliente somente se `Version == BUILD_COMMIT` (igualdade de string). Qualquer mudança de opcode ou campo exige que cliente e servidor sejam atualizados juntos, sem rollback conjunto definido. Além disso, leituras truncadas não são rejeitadas (EVB-NET-01, N2).

## Opções

1. Manter a igualdade exata. Simples, mas impede mudança de protocolo versionada e rollback.
2. Número de protocolo inteiro, mais bitmask de capacidades no `AuthenticationRequest`/`AuthenticationResponse`, com a regra: o servidor aceita `[minProtocol, protocol]` e responde o conjunto negociado. Mantém o `BUILD_COMMIT` apenas como diagnóstico.
3. Negociação por mensagem (tabela de versões por opcode). Mais flexível e mais cara.

## Proposta

Opção 2, por fases: (a) enviar `ProtocolVersion` e `Capabilities` junto com `Version`, sem mudar a regra de aceitação; (b) passar a aceitar faixa depois de testes de compatibilidade entre duas versões; (c) só então introduzir mensagens novas atrás de capacidades. Rollback: o servidor volta a exigir igualdade ao desligar a flag.

Validação: toda `DeserializeRaw` deve sinalizar leitura incompleta e o dispatch deve descartar e registrar a mensagem. Como `Buffer::Reader` pertence ao pacote externo TiltedCore, a mudança deve ser um adaptador local, não uma alteração do pacote.

## Validação necessária antes de aceitar

Fuzzing de truncamento sobre o `ClientMessageFactory`; teste de compatibilidade entre dois binários com protocolos diferentes; teste em jogo de que um cliente antigo recebe recusa clara. Nenhum foi executado.

## Implementação da fase (a)

`Code/encoding/Protocol.h` define `kProtocolVersion = 1` e `kProtocolCapabilities = 0`. `AuthenticationRequest` e `AuthenticationResponse` ganham `ProtocolVersion` e `Capabilities` como dois VarInts **no fim** da mensagem. A decodificação só os lê se ainda houver bits no pacote; sem eles o valor é 0 (cliente/servidor legado). O servidor registra `protocol N capabilities 0x0` ao autenticar. **A regra de aceitação não mudou** (`Version == BUILD_COMMIT`): um cliente legado continua recusado, então a tolerância serve a fase (b), não a conexão cruzada de hoje.

Testes (offline): round-trip dos campos e decodificação de pacote legado como protocolo 0 (`[protocol.version]` em TPTests, 13 asserções), e `testlab/tests/test_protocol_version.py` contra um servidor real em loopback. Pendente em jogo: P03-2.

## Fase (a2): aviso de encerramento (2026-11-29, offline, não verificada em jogo)

- Novo opcode `kNotifyServerShutdown` **no fim** do enum de servidor (opcodes existentes mantêm seus valores). Mensagem `NotifyServerShutdown` com `GraceMs`.
- Capacidade bit 0, `kCapServerShutdownNotice` (`Protocol.h`). O cliente a anuncia em `kProtocolCapabilities`.
- Capacidades efetivas da sessão = interseção (`request & kProtocolCapabilities`), guardadas no `Player` e devolvidas em `AuthenticationResponse.Capabilities`.
- O servidor só envia a mensagem a pares com o bit. Em `Kill()`, notifica esses pares e espera o período de graça de 500 ms antes de `Close()`, para o pacote ser entregue; sem pares capazes fecha de imediato.
- Cliente: registra o aviso e mostra "The server is shutting down." no chat como mensagem de sistema.
- Testes offline: round-trip e capacidade em TPTests (`[protocol.shutdown]`); teste de TestLab com o cliente headless. Pendente em jogo: P03-6 e P03-7.

## Proposta v4 para recuperação de inventário e equipamento

Em v3, InventoryService atualiza InventoryComponent antes de encaminhar os deltas. CharacterService usa esse componente para construir o snapshot da transferência. A época diferencia transferências de posse, mas dois estados sucessivos da mesma época são indistinguíveis. A fila de equipamento pode perder alterações ao saturar, mesmo quando o servidor ainda tem o estado correspondente.

### Contrato proposto

- Usar a identidade de entidade do servidor com geração explícita para a instância de replicação. A geração muda quando a instância é recriada, mesmo se o slot ECS for reutilizado. A época muda somente quando a autoridade de simulação é transferida. A revisão de estado é independente dos dois campos.
- O servidor atribui uma revisão de 64 bits ao confirmar uma mutação de inventário ou equipamento para uma instância. Uma revisão não deve ser consumida por pedido rejeitado ou operação duplicada. O snapshot identifica a última revisão incorporada. A transferência captura o estado e a revisão antes de habilitar a próxima época.
- O cursor de um cliente só pode exigir revisões consecutivas quando receber todas as mutações dessa projeção. Hoje o servidor exclui o emissor do relay e pode suprimir deltas de inventário com UpdateClients=false. Para os observadores v4, uma mutação suprimida que muda o snapshot precisa produzir uma confirmação de revisão ou invalidar a projeção. O emissor precisa de confirmação própria, sem reaplicar o seu delta.
- Ao detectar lacuna ou overflow, marcar a projeção como pendente de recuperação e solicitar um snapshot com identidade, geração, época e última revisão aplicada. O servidor autoriza apenas entidades atualmente visíveis para aquele cliente e limita a frequência por conexão, com teto de trabalho e tamanho de resposta. O cliente mantém um pedido em curso por instância, com limite global e tentativas limitadas. Remoção, perda de visibilidade e troca de sessão cancelam a recuperação pendente.
- Aceitar resposta somente para a instância e época atuais. Um snapshot atrasado não substitui um estado de revisão mais recente. Após aplicar a resposta, descartar deltas já representados e aplicar apenas o sufixo consecutivo válido. Se faltar parte desse sufixo, manter a projeção pendente. Sem 3D, atualizar o snapshot pendente e reservar a aplicação nativa para a inicialização.
- Replicar somente estado persistente nesse mecanismo. Um snapshot de recuperação não repete drop no mundo, animação ou outro efeito transitório. Separar reconciliação de inventário e de apresentação para verificar conservação sem depender de efeitos de equip do motor.
- Usar capacidade negociada para o novo contrato e atualizar o par cliente/servidor. O v3 mantém sua política atual até o v4 ser implementado e testado. O número de protocolo continua em 3 enquanto esta proposta estiver em revisão.

Critérios offline: fase de transferência sem perder a última revisão, resposta atrasada, lacuna provocada por supressão de delta, remoção e reutilização de entidade, envio duplicado, overflow e tentativas limitadas. Critérios em jogo: validar equipamento em duas mãos, inventário em carregamento, saída e reentrada na área e conservação de itens entre dois clientes.

O servidor já mantém um contador interno em InventoryComponent. Inicialização, substituição canônica, deltas aceitos com contagem diferente de zero e atualizações aceitas de equipamento avançam a revisão. Ela aparece no log trace do snapshot de transferência e ainda não é transmitida. O replay v3 continua sendo o melhor esforço disponível após overflow até existir uma resposta autoritativa.
