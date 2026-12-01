---
tipo: adr
projeto: Skyrim-EverBound
status: aprovado-experimental
data: 2026-12-01
---
# ADR-0015 — Ciclo de vida de cadáveres e entidades dormentes (PROPOSTO, não aprovado)
Contexto: na rodada 0.2 o dragão morto (servidor 200028) foi transferido entre jogadores e destruído com "no eligible owner remains"; a mesma referência reapareceu com ServerIDs 10009F e 200096. Esqueleto e loot sumiram (causa exata não provada). Ver [[EVB-RODADA2-ANALISE-LOGS]], STAB-036.

## Restrições
- Nunca recriar itens legitimamente saqueados; nunca ressuscitar mortos para consertar estado visual.
- Preservar aliases de quest, cenas e referências Papyrus; não apagar gerações antigas às cegas (STAB-037).
- Sem hooks nativos especulativos.

## Opções
1. **Manter como está:** entidade destruída quando nenhum dono elegível resta. Simples; perde corpo/estado de loot do ponto de vista do servidor.
2. **Dormência limitada (recomendada para avaliar):** ator morto sem dono elegível vira entidade dormente (sem dono, sem difusão), com teto de tempo/quantidade; guarda identidade da referência, flag de morte e inventário atual. Ao um jogador entrar no alcance, a entidade é adotada como cadáver (nunca viva) com o inventário guardado. Expira por teto.
3. **Persistência indefinida:** guarda todo cadáver; cresce sem limite e arrisca divergência com o save local.

## Pontos a validar antes de decidir
- Qual passo realmente apaga o esqueleto (transferência de dono, `MoveTo` do cadáver, destruição no servidor ou absorção da alma): precisa de log debug da próxima rodada (`Destroying dead actor`, `actor is dead`).
- Dormência interage com adoção de ator dinâmico (STAB-033) e com a política de épocas (ADR-0012).
- Teto: proposta inicial 256 entidades dormentes, 30 min; valores a medir, não decididos.

## Decisão (2026-12-01, aprovada pelo dono)
Aprovada a dormência de cadáveres **experimental e limitada**, **desativada por padrão**, para pesquisa, implementação e validação controlada. **Não é certificação de produção.** Condições de ativação: testes de identidade, estado de morte, conservação de inventário e limites de recurso passando (offline), seguidos de evidência em jogo. Proibido ressuscitar atores ou recriar itens saqueados; respeitar aliases de quest e limpeza legítima de cadáveres.
