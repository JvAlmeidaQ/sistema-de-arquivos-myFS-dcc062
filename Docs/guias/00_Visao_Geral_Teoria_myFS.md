# Trabalho de SO - myFS

## 1. A Teoria Simplificada: O que é um Sistema de Arquivos?

Pense no disco virtual (`disk`) como um **caderno em branco**, dividido em páginas numeradas de tamanho fixo (os **setores** de `512` bytes). O hardware só sabe ler ou gravar setores de `512` bytes — ele não faz ideia do que é um arquivo ou um nome.

O **Sistema de Arquivos** (`myFS`, inspirado no modelo clássico UNIX do Tanenbaum) organiza esse disco em 4 regiões, na ordem exata em que nascem no `myFSFormat()`:

- **Superbloco (Setor `0`):** guarda o "mapa do disco" (`MYFS_MAGIC`, tamanho do bloco, setores por bloco, total de i-nodes, início do bitmap, início dos dados e total de blocos de dados).
- **Área de I-nodes (Setores `2..N`):** em vez de guardar o nome e o conteúdo juntos, cada arquivo recebe uma **ficha numerada** (*i-node*) com tipo, tamanho (`fileSize`), contador de referências e a lista de endereços de seus blocos de dados (com encadeamento de i-nodes de extensão quando passa de `8` blocos). O **i-node `1`** é reservado para o **diretório raiz**.
- **Bitmap (Logo após os i-nodes):** um vetor de bits (`0` = livre, `1` = ocupado), com `1` bit por bloco de dados lógico, mantido em RAM durante a montagem e persistido a cada alocação/liberação e na desmontagem.
- **Área de Dados:** onde ficam os blocos lógicos dos arquivos regulares e as entradas de diretório armazenadas dentro do i-node `1`.

## 2. Grafo de Dependências: Arquitetura Entregue

Leia o diagrama **de baixo para cima**. A seta `A --> B` significa **"A depende de B para funcionar"**:

> Diagrama correspondente: [01_arquitetura_dependencias_modulos.mmd](../diagramas/01_arquitetura_dependencias_modulos.mmd)

```mermaid
flowchart BT
    DISK["disk.c / disk.h<br/>(Disco virtual: lê e escreve setores de 512B)"]
    UTIL["util.c / util.h<br/>(Serialização: uint ↔ 4 bytes)"]
    INODE["inode.c / inode.h<br/>(API de fichas: create, load, save, clear, extensões)"]
    INODE --> DISK
    INODE --> UTIL

    INFRA["Infraestrutura (myfs.c)<br/>installMyFS, myFSFormat, myFSxMount, myFSIsIdle<br/>Superbloco, Bitmap, allocBlock/freeBlock, readBlock/writeBlock"]
    INFRA --> DISK
    INFRA --> UTIL
    INFRA --> INODE

    ROOT["Diretório Raiz Interno (i-node 1 em myfs.c)<br/>dirReadEntry, dirWriteEntry (entradas contínuas de 260B)<br/>extractRootFilename, findInRootDir, addToRootDir"]
    OPEN["Gerência de Arquivos (myfs.c)<br/>myFSOpen, myFSClose, findFreeInode, fds[]"]
    IO["Operações de I/O (myfs.c)<br/>myFSRead, myFSWrite, validateFileFD<br/>loadFDInode, getBlockAddrSafe, extensionAvailable"]

    ROOT --> INFRA
    ROOT --> IO
    ROOT --> INODE
    ROOT --> UTIL
    OPEN --> INFRA
    OPEN --> INODE
    OPEN -->|"busca nome / registra arquivo novo"| ROOT
    IO --> INFRA
    IO --> INODE
    IO -.->|"opera sobre fd aberto por"| OPEN

    VFS["vfs.c / vfs.h<br/>(FSInfo: 8 funções + opendir/readdir/link/unlink/closedir = NULL)"]
    MAIN["main.c<br/>(Menu interativo D / F / I)"]
    VFS --> INFRA
    VFS --> OPEN
    VFS --> IO
    MAIN --> VFS
    MAIN --> DISK
```

**O que esse grafo mostra:**

- **Base do simulador:** `disk.c` e `util.c` não dependem de ninguém; logo acima fica `inode.c`.
- **Núcleo do `myfs.c`:** a **Infraestrutura** formata o disco, gerencia o Superbloco/Bitmap e oferece leitura/escrita de blocos lógicos (`readBlock`/`writeBlock`) e verificação de ociosidade (`myFSIsIdle`).
- **Diretório raiz interno (`i-node 1`):** como o enunciado exige apenas operações sobre arquivos regulares (`myFSOpen`, `myFSRead`, `myFSWrite`, `myFSClose`), os 5 ponteiros de diretório/link em `FSInfo` ficam `NULL` no `installMyFS()`, e o diretório raiz é gerenciado internamente por `myFSOpen()` via `findInRootDir()` e `addToRootDir()`.
- **Camada genérica (`vfs.c` / `main.c`):** o simulador chama apenas o VFS, que redireciona para os 8 ponteiros registrados em `installMyFS()`.

## 3. As 3 Ideias Centrais do `myFS`

### Ideia A — O Diretório Raiz é um arquivo contínuo de entradas de 260 bytes

No UNIX (e no `myFS`), o diretório raiz é o **arquivo do i-node `1`**, cujo conteúdo é uma sequência contígua de registros de `260` bytes:

> `[ Número do I-node (4 bytes) | Nome do Arquivo (256 bytes, '\0'-terminated) ]`

Quando `myFSOpen()` abre ou cria um arquivo (`"/nota.txt"`), `findInRootDir()` e `addToRootDir()` leem e escrevem essas entradas de `260` bytes usando `dirReadEntry()` e `dirWriteEntry()`, lidando com entradas que cruzam a fronteira entre blocos de `1024` bytes.

### Ideia B — Descritor de arquivo (`fds[]`) é o estado em RAM

O disco não guarda "onde você parou de ler/escrever". Quem guarda isso é a tabela global `fds[MAX_FDS]` na memória RAM:

- **`myFSOpen()`** reserva um slot livre na tabela, anota disco, i-node, `cursor = 0` e `type = FILETYPE_REGULAR`, e devolve `fd = índice + 1`.
- **`myFSRead()` / `myFSWrite()`** usam e avançam `entry->cursor`.
- **`myFSClose()`** libera `entry->inode` e zera o slot (`inUse = 0`), permitindo que `myFSIsIdle()` libere a desmontagem em `myFSxMount(d, 0)`.

### Ideia C — Crescimento transparente além de 8 blocos (Extensões)

Cada i-node armazena `8` endereços de blocos diretos. Quando um arquivo regular (em `myFSWrite()`) ou o diretório raiz (em `dirWriteEntry()`) passa de `8` blocos, `inodeAddBlock()` encadeia i-nodes de extensão (`14` blocos por extensão). Para evitar bugs de `inode.c`, o `myfs.c` usa `getBlockAddrSafe()` na leitura de endereços e `extensionAvailable()` antes de alocar blocos que exijam nova extensão.

## Próximos Passos (Guias na Ordem de Leitura)

1. [**Guia 1: Mapa do Código Existente (Teoria → `myfs.c`)**](01_Mapa_do_Codigo_Existente.md)
2. [**Guia 2: Fluxogramas Lógicos do `myFS`**](02_Fluxogramas_Logicos_myFS.md)
3. [**Guia 3: Guia de Consistência e Roteiro de Testes**](03_Guia_de_Consistencia_e_Testes.md)
4. [**Guia 4: Apresentação, Ciclo de Vida e Defesa Técnica**](04_Guia_de_Apresentacao_e_Defesa.md)
5. [**Guia 5: Defesa Oral e Sabatina Presencial (`myfs.c`)**](05_Guia_Defesa_Oral_myFS.md)
6. [**Guia 6: Roteiro de Testes ao Vivo no Simulador**](06_Roteiro_Testes_Ao_Vivo_Simulador.md)
