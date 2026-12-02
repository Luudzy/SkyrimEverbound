# Skyrim Everbound

**Cooperativo para Skyrim Special Edition com foco em estabilidade.**

Everbound é um fork independente de Skyrim Together Reborn. O projeto busca tornar campanhas cooperativas longas mais confiáveis, melhorando a sincronização de missões, NPCs e inventários.

[English](README.md) · [Roadmap](ROADMAP.md) · [Compatibilidade](docs/COMPATIBILITY.md) · [Guia de desenvolvimento](docs/DEVELOPMENT.md)

> **Pré-alpha.** O projeto tem testes automatizados e verificações pontuais em jogo. A validação da campanha completa está pendente. [Versão pública pendente](https://github.com/Luudzy/SkyrimEverbound/releases) · [Progresso dos testes em jogo](docs-everbound/GATE-ENGINE-0.2-REVISAO.md)

## Foco do projeto

- **Modo Protagonista.** Opção experimental do servidor em que o líder do grupo avança as missões compartilhadas, enquanto os convidados podem explorar, lutar e negociar.
- **Sincronização de missões e NPCs.** Um piloto na missão *Dragon Rising* dá aos NPCs criados pela missão uma identidade compartilhada para evitar duplicações entre os clientes. [Detalhes do piloto](docs-everbound/EVB-QER-MQ104.md)
- **Inventário compartilhado.** A reconciliação de estado e os testes de regressão cobrem perdas, duplicações e divergências de equipamento entre jogadores. [Guia de testes](docs/TESTING.md)

## Como começar

O alvo atual de testes é **Skyrim Special Edition 1.7.104.0 (Steam)**, com cliente **Windows x64** e servidor dedicado em **Windows ou Linux x64**. O foco inicial são sessões com dois jogadores.

Para compilar o projeto ou rodar os testes, consulte o [guia de desenvolvimento](docs/DEVELOPMENT.md). [Como contribuir](CONTRIBUTING.md) · [Política de segurança](SECURITY.md)

## Créditos e licença

Everbound é baseado em [TiltedEvolution](https://github.com/tiltedphoques/TiltedEvolution), da equipe Tilted Phoques e dos colaboradores de Skyrim Together. [GPL-3.0-or-later](LICENSE) · [Atribuição](docs/ATTRIBUTION.md)
