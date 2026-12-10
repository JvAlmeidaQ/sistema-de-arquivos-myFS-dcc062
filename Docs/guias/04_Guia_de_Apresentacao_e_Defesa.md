# Guia 4: Apresentação, Ciclo de Vida Completo e Defesa Técnica

Este guia consolida a visão ponta a ponta do `myFS` entregue em [myfs.c](../../myfs.c) para estudo do grupo e apresentação ao professor.

---

## 1. Ciclo de Vida Completo de um Arquivo (Diagrama de Sequência)

> Diagrama dedicado: [09_ciclo_de_vida_completo.mmd](../diagramas/09_ciclo_de_vida_completo.mmd)

```mermaid
sequenceDiagram
    actor User as Simulador (main.c / VFS)
    participant Infra as Infraestrutura<br/>(Format, Mount, IsIdle, Bitmap)
    participant Open as Gerência de Arquivos<br/>(Open, Close, RootDir Interno)
    participant IO as Operações de I/O<br/>(Read, Write, Extensões)
    participant Disk as Disco + i-nodes<br/>(disk.c / inode.c)

    Note over User,Disk: 1. Registro e Preparação do Disco
    User->>Infra: installMyFS() → registra 8 funções (dir/link = NULL)
    User->>Infra: myFSFormat(d, blockSize)
    Infra->>Disk: Grava Superbloco (setor 0), inicializa i-nodes 2..N,<br/>zera Bitmap (bit 0 = 1) e cria Raiz (i-node 1 + bloco 0)
    User->>Infra: myFSxMount(d, 1)
    Infra->>Disk: Lê Superbloco (sb) e carrega Bitmap para RAM

    Note over User,Disk: 2. Criação e Escrita (> 8 blocos / extensões)
    User->>Open: myFSOpen(d, "/a.txt")
    Open->>Disk: findInRootDir() no i-node 1 (via dirReadEntry) → não existe
    Open->>Infra: findFreeInode() + allocBlock() (1º bloco obrigatório)
    Open->>Disk: inodeCreate(refCount=1) + inodeAddBlock(firstBlock)
    Open->>Disk: addToRootDir() via dirWriteEntry() (260B contínuos)
    Open-->>User: Reserva slot em fds[] e devolve fd (índice + 1, cursor = 0)

    User->>IO: myFSWrite(fd, buf, 10240)
    IO->>Disk: loadFDInode() recarrega i-node atualizado do disco
    loop Para cada bloco até completar nbytes
        IO->>Infra: getBlockAddrSafe() → se 0, checa extensionAvailable() + allocBlock()
        IO->>Disk: inodeAddBlock() (encadeia extensão após 8º bloco) + writeBlock()
    end
    IO->>Disk: Atualiza fileSize + inodeSave()

    Note over User,Disk: 3. Fechamento, Desmontagem e Remontagem
    User->>Open: myFSClose(fd) → free(inode) e zera slot em fds[]
    User->>Infra: myFSxMount(d, 0) → valida myFSIsIdle() == 1,<br/>persiste Bitmap no disco e libera RAM

    User->>Infra: myFSxMount(d, 1) (após reconexão)
    User->>Open: myFSOpen(d, "/a.txt")
    Open->>Disk: findInRootDir() encontra i-node → carrega e devolve fd
    User->>IO: myFSRead(fd, buf, 10240)
    IO->>Disk: getBlockAddrSafe() + readBlock() → devolve dados íntegros
    User->>Open: myFSClose(fd)
    User->>Infra: myFSxMount(d, 0)
```

---

## 2. Decisões Arquiteturais e Contornos ao Simulador

Estes são os pontos técnicos mais importantes para destacar na apresentação, pois demonstram domínio do código-base sem violar a regra de editar apenas [myfs.c](../../myfs.c) *(detalhes completos em [04_Erros_Encontrados_e_Limitacoes.md](../04_Erros_Encontrados_e_Limitacoes.md))*:

- **Escopo estrito ao enunciado:** apenas as **8 funções obrigatórias** (`installMyFS`, `myFSIsIdle`, `myFSFormat`, `myFSxMount`, `myFSOpen`, `myFSRead`, `myFSWrite`, `myFSClose`) foram registradas no VFS; os 5 ponteiros de diretório/link riscados no enunciado permanecem `NULL` em `installMyFS()`.
- **Diretório raiz contínuo de 260 bytes (`i-node 1`):** `findInRootDir()` e `addToRootDir()` usam `dirReadEntry()` e `dirWriteEntry()` em fluxo contínuo de `260` bytes (cruzando fronteira de bloco de `1024B` sem desperdiçar espaço no fim do bloco), com `addToRootDir()` evitando nomes duplicados e suportando crescimento automático com extensões.
- **Contorno ao bug de `inodeFindFreeInode()` (extensões `> 8` blocos e limite da área):** em [inode.c](../../inode.c), `inodeFindFreeInode()` retorna o campo `number` lido do disco e não para em `sb.numInodes` (podendo invadir bitmap/dados se a área de i-nodes encher). Contornamos inicializando todos os i-nodes `2..s.numInodes` via `inodeCreate()` em `myFSFormat()`, usando `findFreeInode()` em `myFSOpen()`, e checando `extensionAvailable()` em `myFSWrite()` e `dirWriteEntry()` antes de alocar blocos que exijam nova extensão.
- **Contorno ao bug de `inodeGetBlockAddr()` em blocos `>= 8`:** como `inodeGetBlockAddr()` não valida `i->next == 0` (podendo causar *underflow* em `inodeLoad(0, d)` e *segfault*, além de vazamento de memória), `getBlockAddrSafe()` percorre a cadeia de extensões com segurança antes de consultar o bloco.
- **Alocação imediata do 1.º bloco na criação:** como `inode.c` considera livre qualquer i-node com `bloco 0 == 0`, tanto o diretório raiz (em `myFSFormat()`) quanto arquivos novos (em `myFSOpen()`) recebem logo 1 bloco inicial, impedindo que sejam sobrescritos como extensão de outro arquivo.
- **Sincronização entre múltiplos descritores (`loadFDInode`):** recarrega o i-node do disco a cada leitura/escrita para que dois `fd`s abertos sobre o mesmo arquivo enxerguem alterações mútuas de tamanho e blocos.
- **Preservação em escrita parcial (*read-modify-write*):** tanto `myFSWrite()` quanto `dirWriteEntry()` leem o bloco existente (ou zeram bloco recém-alocado) antes de copiar o trecho parcial quando `blockOffset != 0` ou `chunk < sb.blockSize`.

---

## 3. Simulado Rápido (Perguntas Chave)

*(Para o banco completo com 14 perguntas, linhas exatas e checklist ao vivo no simulador, consulte o [Guia 5: Defesa Oral e Sabatina Presencial](05_Guia_Defesa_Oral_myFS.md).)*

1. **Como o simulador chama o código do grupo?** via `FSInfo` registrada no VFS por `installMyFS()`, com os 5 ponteiros de diretório/link explicitamente `NULL`.
2. **Como o diretório raiz funciona internamente?** é mantido no `i-node 1` por `myFSOpen()`, usando `findInRootDir()` e `addToRootDir()` sobre entradas contínuas de `260` bytes (`dirReadEntry()`/`dirWriteEntry()`).
3. **Por que inicializar i-nodes no `myFSFormat()` e checar `extensionAvailable()`?** para contornar os dois bugs de `inodeFindFreeInode()` em `inode.c` (ler `number == 0` e não parar em `sb.numInodes`) sem editar o arquivo proibido.
4. **Como o `myFSIsIdle()` impede desmontar com arquivo aberto?** varrendo `fds[MAX_FDS]` e retornando `0` se qualquer slot tiver `inUse && disk == d`; `myFSClose()` libera o i-node e zera o slot.
