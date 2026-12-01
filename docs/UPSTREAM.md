# Upstream references and audit boundaries

Reference date: 2026-11-27. Initial baseline proposed: TiltedEvolution v1.8.4, abbreviated commit `54b3a85`. Resolve and record the full SHA locally before development.

| Reference | Use |
| --- | --- |
| [Repository and README](https://github.com/tiltedphoques/TiltedEvolution) | Project topology, GPL statement, contribution rules |
| [Release history](https://github.com/tiltedphoques/TiltedEvolution/releases) | Baseline tag and historical fixes |
| [v1.8.4](https://github.com/tiltedphoques/TiltedEvolution/releases/tag/v1.8.4) | Initial reproducible reference |
| [Build guide](https://wiki.tiltedphoques.com/tilted-online/technical-documentation/build-guide) | Toolchain and development steps |
| [Code guidelines](https://github.com/tiltedphoques/TiltedEvolution/blob/dev/CODE_GUIDELINES.md) | C++20 and naming conventions |
| [FAQ](https://github.com/tiltedphoques/gitbook-wiki/blob/main/general-information/faq.md) | Upstream platform and compatibility scope |
| [Issues](https://github.com/tiltedphoques/TiltedEvolution/issues) / [PRs](https://github.com/tiltedphoques/TiltedEvolution/pulls) | Triage inputs |
| [Mod compatibility tracker](https://github.com/tiltedphoques/Mod-Compatibility) | Compatibility research leads |

Upstream 1.8.4 release notes already include party quest progression, movement and multiple crash fixes; 1.8.3 includes NPC duplication fixes. Retest regressions before implementing duplicate fixes. Documentation may refer to a different branch than the pinned baseline; confirm actual files and tool targets locally.

## Limits

No source checkout, complete issue export, build, in-game test, benchmark, release, branch protection or GitHub settings change was executed during preparation of this package. The previous issue investigation was partial, not a complete individual audit. Proposed modules, protocol, targets and support scope are not implemented features. No name/trademark clearance was performed. Use the backlog to close these gaps before public claims.
## Revisão de PRs upstream (2026-12-01; tiltedphoques/TiltedEvolution; leitura, nada importado)
Base local: HEAD everbound-dev. Verificado por ancestralidade: **#887** (posse por época, 79df6a6d), **#906** (duplicação por estado de atribuição velho, 8f08d405) e **#917** (crash Havok ao re-rolar criatura, 115b5019) já estão no histórico local. Os demais estão **abertos** no upstream (não mesclados) e não fazem parte do baseline.
| PR | Estado | O que faz | Relevância | Decisão provisória (não cherry-pick às cegas; manter licença GPL e atribuição se adaptado) |
|---|---|---|---|---|
| 861 Remote NPC weapons disappearing | aberto | ajuste em TESObjectREFR.cpp (+26/−16) | relacionado a [WeaponLog]/armas perdidas | revisar contra a reconciliação de equipamento atual; candidato |
| 898 Restaurar estado da arma se draw/sheathe forçado é recusado (#810) | aberto | Animation.cpp, Actor.cpp (+22/−1) | estado de arma vs flags (ver auditoria de `flags2`) | candidato após entender o contrato de flags |
| 929 Null-check em SetMagicEquipment | aberto | ignora feitiço/shout/efeito que não resolve (mod ausente); remove TP_ASSERT em Projectile launch e enchantment | **segurança nativa**: evita desreferência nula em combate; lembra o modo de falha do crash P2 (não provado relacionado) | **melhor candidato**: pequeno e testável; compatibilidade com mods de terceiros segue adiada, mas o null-check é segurança |
| 913 Overhaul item drops sync (rascunho, +1658) | aberto/rascunho | reescreve sincronização de drops/pickup | relevante ao relato de drops; grande e instável | só referência de pesquisa |
| 891 Stale replication bindings de portas/contêineres | aberto | novo opcode NotifyRemoveObjects | objetos, não atores; muda protocolo | adiado; exigiria versionamento (ADR-0012) |
| 879 Mod anim event sync + /wave | aberto | eventos de animação de mods | compat. de mods adiada | adiado |
| 846 Não sincronizar QuestStop de quests incompletas por não-líder | aberto (+3) | ignora Stop de não-líder se a quest está parada | interage com o Modo Protagonista | revisar; possível sobreposição com autoridade narrativa |
| 839 Evitar múltiplos starts de quest em grupo | aberto | suprime start/stop duplicado pelo estado local (Running/Stopped); `ScriptSetStage(force)` | relacionado a duplicação de quests | revisar: a supressão por estado local pode contradizer o servidor autoritativo |
