# Trabalho Prático II — Sistema de Arquivos `myFS` (DCC062)

Implementação de um sistema de arquivos estilo UNIX (inspirado no modelo clássico do Tanenbaum, Cap. 4) em C sobre um simulador de disco virtual por setores de `512` bytes, integrado via camada genérica VFS (`vfs.c` / `vfs.h`).

---

## 1. O que é o Trabalho

O simulador fornecido pela disciplina entrega o hardware virtual (`disk.c`), a serialização de inteiros (`util.c`), a API opaca de i-nodes (`inode.c`), a camada de abstração VFS (`vfs.c`) e o menu interativo (`main.c`). Conforme a regra do trabalho, **nenhum arquivo original do simulador foi alterado** — toda a implementação do grupo fica isolada em [myfs.c](myfs.c).

### Organização do Disco e Escopo Entregue
- **Layout físico criado no `myFSFormat()`:**
  - Setor `0`: **Superbloco** (`MYFS_MAGIC = 0x6D794653`, tamanho do bloco, setores por bloco, limites de i-nodes, bitmap e área de dados).
  - Setor `1`: reservado.
  - Setores `2..N`: **Área de I-nodes** (`1` i-node a cada `4` blocos; o **i-node `1`** é o diretório raiz).
  - Logo após os i-nodes: **Bitmap** de blocos livres (`1` bit por bloco lógico).
  - Restante do disco: **Área de Dados**.
- **As 8 funções implementadas e registradas em `installMyFS()`:**
  - Infraestrutura e ciclo de montagem: `installMyFS`, `myFSIsIdle`, `myFSFormat`, `myFSxMount`.
  - Operações sobre arquivos regulares: `myFSOpen`, `myFSRead`, `myFSWrite`, `myFSClose`.
  - Os 5 ponteiros riscados no enunciado (`opendirFn`, `readdirFn`, `linkFn`, `unlinkFn`, `closedirFn`) ficam explicitamente `NULL` em `installMyFS()`, e o diretório raiz (`i-node 1`) é mantido internamente por `myFSOpen()` em fluxo contínuo de entradas de `260` bytes (`4B` de `inumber` + `256B` de nome).

---

## 2. Estrutura do Workspace e Como Usar a Pasta `Docs/`

```text
.
├── README.md                  # Este arquivo (visão geral, uso de Docs/ e testes)
├── myfs.c                     # Único arquivo modificado pelo grupo (1059 linhas)
├── disk.c / inode.c / ...     # Arquivos originais do simulador (intocados)
└── Docs/                      # Documentação de estudo, testes e apresentação
    ├── 00_Comece_Aqui_Guia_de_Implementacao.md
    ├── 04_Erros_Encontrados_e_Limitacoes.md
    ├── diagramas/             # Diagramas Mermaid (.mmd)
    ├── guias/                 # Guias em ordem de leitura (00 a 06)
    ├── referencias/           # Enunciado PDF, plano e transcrição do vídeo
    └── testes/                # Suíte automatizada de 7 cenários via VFS
```

### Roteiro 1 — Para Entendimento da Teoria e do Código
Leia os guias em `Docs/guias/` nesta ordem:
1. [00_Comece_Aqui_Guia_de_Implementacao.md](Docs/00_Comece_Aqui_Guia_de_Implementacao.md) — Índice geral de todos os arquivos e diagramas.
2. [00_Visao_Geral_Teoria_myFS.md](Docs/guias/00_Visao_Geral_Teoria_myFS.md) — Ligação entre Tanenbaum (Cap. 4), grafo de dependências e as 3 ideias centrais do `myFS`.
3. [01_Mapa_do_Codigo_Existente.md](Docs/guias/01_Mapa_do_Codigo_Existente.md) — Mapeamento camada a camada (`util.c` → `inode.c` → Infraestrutura → I/O → `myFSOpen`/`myFSClose`).
4. [02_Fluxogramas_Logicos_myFS.md](Docs/guias/02_Fluxogramas_Logicos_myFS.md) — Fluxogramas das entradas de `260B` cruzando fronteira de bloco e das operações principais.

### Roteiro 2 — Para Treinar a Apresentação e Sabatina
1. [04_Guia_de_Apresentacao_e_Defesa.md](Docs/guias/04_Guia_de_Apresentacao_e_Defesa.md) — Diagrama de sequência ponta a ponta (`09_ciclo_de_vida_completo.mmd`) e resumo das decisões arquiteturais.
2. [05_Guia_Defesa_Oral_myFS.md](Docs/guias/05_Guia_Defesa_Oral_myFS.md) — **Guia principal para a defesa oral**:
   - Tabela com todas as globais (`sb`, `mountedDisk`, `bitmap`, `fds[]`, `myfsInfo`) e linhas exatas em `myfs.c`.
   - Resumo das 8 funções entregues + auxiliares críticas na ordem exata do arquivo.
   - **14 perguntas e respostas** estilo sabatina do professor (20–30s cada, apontando função e linha).
3. [06_Roteiro_Testes_Ao_Vivo_Simulador.md](Docs/guias/06_Roteiro_Testes_Ao_Vivo_Simulador.md) — Passo a passo visual nos menus `[D]`, `[F]` e `[I]` do simulador para a demonstração ao vivo.
4. [04_Erros_Encontrados_e_Limitacoes.md](Docs/04_Erros_Encontrados_e_Limitacoes.md) — Registro técnico dos bugs/warnings encontrados nos arquivos originais "proibidos" (`inode.c`, `vfs.h`, `vfs.c`, `util.c`, `main.c`) e como `myfs.c` os contornou sem modificá-los.

---

## 3. Como Compilar e Rodar os Testes

### A. Simulador Interativo (`main.c`)
Na raiz do repositório, usando o script auxiliar (compila, executa e apaga os `.o` automaticamente ao encerrar):

```bash
./run.sh
```

Ou manualmente:

```bash
gcc -Wall -Wextra -c *.c
gcc *.o -o simulador
./simulador
```

Para uma demonstração ao vivo passo a passo nos menus `[D]`, `[F]` e `[I]`, siga o [06_Roteiro_Testes_Ao_Vivo_Simulador.md](Docs/guias/06_Roteiro_Testes_Ao_Vivo_Simulador.md).

### B. Suíte Automatizada de 7 Cenários via API VFS
O arquivo [Docs/testes/test_7_scenarios.c](Docs/testes/test_7_scenarios.c) testa todo o `myfs.c` através da API VFS sem misturar código de teste na raiz do trabalho. A partir da raiz do repositório:

```bash
gcc -Wall -Wextra -I . Docs/testes/test_7_scenarios.c \
  disk.c util.c inode.c vfs.c myfs.c -o /tmp/test_7_scenarios && /tmp/test_7_scenarios
```

---

## 4. Os 7 Cenários Testados e Por Que Foram Escolhidos

Cada cenário ataca um ponto crítico ou armadilha clássica de sistemas de arquivos (ver também [03_Guia_de_Consistencia_e_Testes.md](Docs/guias/03_Guia_de_Consistencia_e_Testes.md)):

| # | Cenário | O que executa | Por que escolhemos este teste |
| :-: | --- | --- | --- |
| **1** | **Registro, Formatação e Montagem** | Registra `myFS` (`ID = 1`), tenta montar disco cru (`-1`), testa `blockSize` inválidos (`0`, `500`, `513`), formata (`512B`, `1024B`), monta, tenta formatar o disco já montado (`-1`) e tenta montar um 2.º disco simultâneo (`-1`). | Garante que o contrato com o VFS e todas as guardas de entrada de `myFSFormat()` e `myFSxMount()` barram estados inválidos antes de corromper disco ou RAM. |
| **2** | **Persistência Real** | Cria `/persist.txt`, escreve, fecha (`vfsClose`), desmonta (`vfsUnmountRoot`), desconecta (`diskDisconnect`), reconecta (`diskConnect`), remonta, reabre pelo nome e compara os bytes lidos. | Prova que Superbloco, i-nodes, diretório raiz e dados são realmente gravados no arquivo de disco (memória não volátil), e não perdidos quando a RAM é limpa na desmontagem. |
| **3** | **Fronteira de Blocos na Raiz (`260B × 1024B`)** | Formata com bloco de `1024B`, cria 5 arquivos via `vfsOpen()`, desmonta/remonta e reabre/lê o 4.º e o 5.º arquivos pelo nome. | Como `1024` não é múltiplo de `260`, a 4.ª entrada do diretório raiz começa no byte `780` (Bloco `0`) e termina no `1039` (Bloco `1`). Esse teste detecta imediatamente desalinhamento ou desperdício de fim de bloco entre `findInRootDir()`/`addToRootDir()` e `dirReadEntry()`/`dirWriteEntry()`. |
| **4** | **Extensões de I-node (`> 8` blocos) em Arquivo e Raiz** | Escreve `10240B` (`10` blocos) em `/grande.bin` e cria mais `30` arquivos (total `35` entradas = `9100B` = `9` blocos no i-node `1`), remonta e valida leitura completa de `/grande.bin` e do último arquivo. | Cada i-node só comporta `8` ponteiros diretos. Esse cenário valida ao mesmo tempo a inicialização `2..numInodes` no `myFSFormat()` (contorno ao bug de `inodeFindFreeInode()`), o encadeamento de extensões em `inodeAddBlock()` e a leitura segura via `getBlockAddrSafe()` sem *segfault*. |
| **5** | **Leitura/Escrita Parcial e 2 `fd`s Simultâneos** | Escreve `300B`, lê `100B` + `200B` + `EOF (0)`, escreve `1000B` cruzando bloco; depois abre `fdA` e `fdB` no mesmo arquivo, escreve `1200B` em `fdA` e lê os `1200B` em `fdB`. | Valida aritmética de `cursor`, preservação de bytes vizinhos por *read-modify-write* em blocos parciais e a recarga dinâmica de i-node via `loadFDInode()` entre múltiplos descritores abertos. |
| **6** | **Ociosidade (`myFSIsIdle`)** | Confirma `myFSIsIdle == 1`, abre arquivo (`myFSIsIdle == 0`), verifica que `vfsUnmountRoot()` falha (`-1`), fecha com `vfsClose()` (`myFSIsIdle == 1`) e desmonta com sucesso (`0`). | Garante que o sistema nunca desmonta o disco enquanto houver descritor ativo em `fds[]` e que `myFSClose()` libera o slot corretamente para não deixar o disco "preso". |
| **7** | **Erros de Borda, Disco Cheio e Área de I-nodes Cheia** | Testa `vfsOpen` com `NULL`, `""`, `"/"`, `"/sub/arq"`, nome `> 255` e `fd`s inválidos/fechados; depois enche um disco mínimo (`4` cilindros) em blocos de dados e em quantidade de i-nodes. | Valida comportamento defensivo sem *crash* ao atingir os limites físicos (`allocBlock() == 0`, `findFreeInode() == 0`), especialmente a proteção `extensionAvailable()` impedindo que `inodeFindFreeInode()` invada o bitmap ou dados. |
