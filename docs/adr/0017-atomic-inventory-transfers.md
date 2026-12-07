# ADR-0017 · Transferências de inventário com débito e crédito atômicos

Status proposto. A ativação depende do contrato com os hooks nativos e da verificação de recuperação.

## Evidência

Em V1-NETINV-02, dois jogadores tentaram retirar um rubi do baú compartilhado. Os clientes representaram cada operação do motor como dois deltas independentes. O servidor aplicou uma retirada, limitou a segunda a zero e aplicou os dois créditos. Os saldos replicados confirmaram dois itens de origem inicial um. INV-I3 também conserva a fila em ordem quando uma solicitação excede a capacidade, mas ainda carece de um desfecho verificável para ambas as pontas locais.

## Decisão proposta

Um movimento entre o jogador e um contêiner ou cadáver em alcance deve usar uma única intenção autenticada, com o ID de operação do fluxo causal, duas identidades de servidor e as suas épocas, a identidade da pilha com extras e a quantidade. O servidor confere a autorização para cada ponta antes de usar a operação e aplica o mesmo número de unidades no débito e no crédito. Calcula o número pela quantidade solicitada, a disponibilidade da pilha canônica e a capacidade do destino. Retirada negada produz crédito zero. A pilha canônica determina quais extras são transferidos. Itens protegidos, alterações de equipamento e entradas com identidade incompleta exigem regras de autorização explícitas e testes próprios.

O resultado identifica a intenção e o vínculo de ambas as pontas, a quantidade final e as duas revisões. A prerrogativa de deduplicação fica na sessão autenticada. A queda de conexão durante a resposta exige um mecanismo de reconciliação que observe o estado já persistido antes de permitir nova intenção. O cliente valida a geração das duas referências antes de aplicar uma concessão ou compensação. O cursor só avança quando o resultado da intenção anterior está demonstrado, incluindo quando a serialização local falha. Conjuntos de operações ou recibos pendentes precisam de limites e expiração com recuperação explícita.

A proposta reserva v7 e o bit 0x40 para o par completo. A representação de pedidos v6 permanece compatível e a autenticação continua exigindo build idêntico. A nova capacidade será anunciada após servidor, cliente nativo e headless validarem os mesmos campos e os casos de recuperação. Os deltas unitários conservam seu uso para eventos genuinamente independentes. O aviso aos observadores preserva ambos os efeitos relevantes após recusa de envio e aplica apenas a parte que lhes compete.

A primeira transação cobre inventário próprio do remetente e o alvo compartilhado autorizado. Chão e comércio entre terceiros conservam seus fluxos atuais enquanto os contratos existentes são validados. A opção experimental de drops replicados permanece desativada por padrão.

## Dependência nativa

Demonstrar quantidade efetivamente aplicada, extras e identidade nas duas pontas, incluindo rejeição parcial e mutação posterior no mesmo item. Comparar a aplicação após concessão autoritativa com o caminho de compensação sob cercas, tendo em vista o retorno e o processamento síncrono dos hooks. O evento de pickup de jogador emite antes dos overrides atuais e requer tratamento próprio caso participe da compensação. O snapshot legado com caminho de revisão em uma ponta não encerra uma intenção pareada sem admissão. O usuário deve observar uma conclusão ou recuperação pelo caminho normal do jogo.

## Aceite

Dois clientes retiram simultaneamente a última unidade de um baú. Uma retirada ganha e o total distribuído continua um. Exercer também dois últimos itens, extra distinto, capacidade do destino, alvo inválido fora de alcance, ownership trocado, cancelamento, duplicata e recibo atrasado. Provar que recusa de envio e desconexão não repetem um débito confirmado e não descartam alterações feitas depois da captura. Repetir o ensaio nativo no build pareado e usar o oráculo independente de conservação.
