# Artefato 2: Fluxogramas Lógicos do `myFS`

Os diagramas abaixo representam a lógica interna das operações entregues em [myfs.c](../../myfs.c): entrada de `260` bytes no diretório raiz (`i-node 1`), abertura/fechamento (`myFSOpen`/`myFSClose`), leitura/escrita (`myFSRead`/`myFSWrite`) e formatação/montagem (`myFSFormat`/`myFSxMount`).

## 0. A Peça-Chave do Diretório Raiz: Como 260 bytes cabem em blocos de 1024 bytes?

O diretório raiz (`i-node 1`) é uma fila contínua de entradas de **260 bytes** (`4` bytes de `inumber` + `256` bytes de `filename`), mas o disco lê e grava em **blocos inteiros** (ex.: `1024` bytes). Como `1024` não é divisível por `260`, a 4.ª entrada cruza a fronteira entre blocos:

- Entrada 0: bytes `0` a `259` (Bloco 0)
- Entrada 1: bytes `260` a `519` (Bloco 0)
- Entrada 2: bytes `520` a `779` (Bloco 0)
- **Entrada 3: bytes `780` a `1039` → 244 bytes no Bloco 0 + 16 bytes no Bloco 1!**

Por isso `dirReadEntry()` e `dirWriteEntry()` processam os `260` bytes em laço por `offset` ([diagrama 04_auxiliar_entrada_260B_offset.mmd](../diagramas/04_auxiliar_entrada_260B_offset.mmd)):

```mermaid
flowchart TD
    A(["Início: Ler ou Escrever 260 bytes a partir de 'offset'"]) --> B["faltam = 260 bytes<br/>pos = offset"]
    B --> C{"faltam > 0?"}
    C -- "Não" --> FIM(["Fim: os 260 bytes foram processados"])
    C -- "Sim" --> D["Descobrir bloco lógico = pos / blockSize<br/>Descobrir deslocamento interno = pos % blockSize"]
    D --> E["Calcular pedaço que cabe neste bloco:<br/>min(faltam, blockSize - deslocamento)"]
    E --> F{"Bloco já existe<br/>no i-node 1?"}
    F -- "Sim" --> G["Ler bloco inteiro do disco para um buffer"]
    F -- "Não (só na escrita)" --> H0{"extensionAvailable(i-node 1, blockIdx)<br/>há i-node livre para extensão?"}
    H0 -- "Não" --> ERR(["Retorna -1 (área de i-nodes cheia)"])
    H0 -- "Sim" --> H["Pedir bloco novo (allocBlock),<br/>anexar ao i-node 1 e zerar buffer"]
    G --> I["Se leitura: copiar pedaço do buffer para os 260B<br/>Se escrita: copiar pedaço dos 260B para o buffer e gravar bloco"]
    H --> I
    I --> J["pos += pedaço<br/>faltam -= pedaço"]
    J --> C
```

## 1. `myFSOpen` e `myFSClose` (Busca/Criação na Raiz + Tabela `fds[]`)

```mermaid
flowchart TD
    subgraph OPEN["myFSOpen(d, path)"]
        O1(["Início"]) --> O2{"d == mountedDisk E<br/>extractRootFilename(path) ok?"}
        O2 -- "Não" --> OERR(["Retorna -1"])
        O2 -- "Sim" --> O3{"Slot livre em fds[]?"}
        O3 -- "Não" --> OERR
        O3 -- "Sim" --> O4["Carrega i-node 1 e chama findInRootDir(name)"]
        O4 --> O5{"Encontrou inumber?"}
        O5 -- "Sim" --> O6["Carrega i-node e valida FILETYPE_REGULAR"]
        O5 -- "Não" --> O7["findFreeInode() + allocBlock(1º bloco)<br/>inodeCreate(refCount=1) + inodeAddBlock()<br/>addToRootDir() no i-node 1"]
        O6 --> O8["Preenche fds[freeIdx]: inUse=1, cursor=0, FILETYPE_REGULAR"]
        O7 --> O8
        O8 --> OOK(["Retorna fd = freeIdx + 1"])
    end

    subgraph CLOSE["myFSClose(fd)"]
        C1(["Início"]) --> C2{"validateFileFD(fd) >= 0?"}
        C2 -- "Não" --> CERR(["Retorna -1"])
        C2 -- "Sim" --> C3["free(fds[idx].inode) se != NULL<br/>Zera slot (inUse = 0)"]
        C3 --> COK(["Retorna 0"])
    end
```

## 2. `myFSRead` e `myFSWrite` (Multi-bloco, Read-Modify-Write e Extensões)

```mermaid
flowchart TD
    subgraph READ["myFSRead(fd, buf, nbytes)"]
        R1(["Início"]) --> R2{"validateFileFD(fd) >= 0 E buf != NULL?"}
        R2 -- "Não" --> RERR(["Retorna -1"])
        R2 -- "Sim" --> R3["loadFDInode() recarrega i-node do disco"]
        R3 --> R4{"nbytes == 0 ou cursor >= fileSize?"}
        R4 -- "Sim" --> R0(["Retorna 0 (EOF)"])
        R4 -- "Não" --> R5["Em laço até toRead:<br/>getBlockAddrSafe() + readBlock()<br/>copia chunk para buf, cursor += chunk"]
        R5 --> ROK(["Retorna totalRead"])
    end

    subgraph WRITE["myFSWrite(fd, buf, nbytes)"]
        W1(["Início"]) --> W2{"validateFileFD(fd) >= 0 E buf != NULL?"}
        W2 -- "Não" --> WERR(["Retorna -1"])
        W2 -- "Sim" --> W3["loadFDInode() recarrega i-node do disco"]
        W3 --> W4["Em laço até nbytes:<br/>busca bloco com getBlockAddrSafe()"]
        W4 --> W5{"Bloco existe?"}
        W5 -- "Não" --> W6{"extensionAvailable() ok E allocBlock() ok?"}
        W6 -- "Não" --> WSTOP["Encerra laço (disco/i-nodes cheios)"]
        W6 -- "Sim" --> W7["inodeAddBlock() + zera buffer se parcial"]
        W5 -- "Sim" --> W8["readBlock() antes se escrita parcial"]
        W7 --> W9["Copia chunk para buffer, writeBlock(), cursor += chunk"]
        W8 --> W9
        W9 --> W4
        WSTOP --> W10["Se cursor > fileSize: atualiza e inodeSave()"]
        W10 --> WOK(["Retorna totalWritten (ou -1 se erro)"])
    end
```

## 3. `myFSFormat` e `myFSxMount` (Layout do Disco e Estado em RAM)

```mermaid
flowchart TD
    subgraph FMT["myFSFormat(d, blockSize)"]
        F1(["Início"]) --> F2{"d != NULL, d != mountedDisk,<br/>blockSize múltiplo de 512?"}
        F2 -- "Não" --> FERR(["Retorna -1"])
        F2 -- "Sim" --> F3["Calcula numInodes (1:4 blocos), bitmapSectors e numDataBlocks"]
        F3 --> F4["Zera setor 1 e área de i-nodes<br/>Inicializa i-nodes 2..numInodes com inodeCreate()"]
        F4 --> F5["Grava bitmap inicial (bit 0 = 1), zera bloco 0<br/>Cria i-node 1 (FILETYPE_DIR, bloco 0) e salva Superbloco (setor 0)"]
        F5 --> FOK(["Retorna numDataBlocks"])
    end

    subgraph MNT["myFSxMount(d, x)"]
        M1(["Início"]) --> M2{"x == 1 (Montar)?"}
        M2 -- "Sim" --> M3{"mountedDisk == NULL E<br/>superblockLoad() com MYFS_MAGIC?"}
        M3 -- "Não" --> MERR(["Retorna 0"])
        M3 -- "Sim" --> M4["Aloca e lê bitmap[] para RAM<br/>Define sb e mountedDisk = d"] --> MOK(["Retorna 1"])
        M2 -- "Não (x == 0)" --> M5{"d == mountedDisk E<br/>myFSIsIdle(d) == 1?"}
        M5 -- "Não" --> MERR
        M5 -- "Sim" --> M6["Persiste bitmap[] no disco, free(bitmap)<br/>bitmap = NULL, mountedDisk = NULL"] --> MOK
    end
```
