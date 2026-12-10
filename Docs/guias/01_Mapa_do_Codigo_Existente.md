# Artefato 1: Mapa do Código Existente (Teoria → myfs.c)

Este guia sobe de baixo para cima na arquitetura do projeto — das camadas fornecidas pelo professor (`util.c`, `inode.c`) até os módulos implementados em [myfs.c](../../myfs.c).

## Camada 1: `util.c` — Traduzindo Números em Bytes

**A Teoria (serialização):**
Na RAM, um inteiro (`unsigned int`) é manipulado como valor único; no disco, só existem sequências de bytes (`unsigned char`).

**No código (`util.h` / `util.c`):**
- **`ul2char(valor, destino)`** — converte um `unsigned int` em 4 bytes.
- **`char2ul(origem, &valor)`** — remonta o `unsigned int` a partir de 4 bytes.

**Onde é usado no `myfs.c`:** na gravação/leitura do Superbloco (`superblockSave` / `superblockLoad`) e nos 4 primeiros bytes (`inumber`) de cada entrada de `260` bytes do diretório raiz (`dirReadEntry` / `dirWriteEntry`).

## Camada 2: `inode.c` — A Ficha de Cadastro do Arquivo

**A Teoria (Tanenbaum, Seções 4.3.2 e 4.5.2):**
Cada arquivo é representado por uma ficha (**i-node**) com tipo, tamanho, contador de referências e até **8 endereços de blocos diretos**. Quando o arquivo passa de 8 blocos, `inodeAddBlock()` encadeia **i-nodes de extensão** (`14` blocos por extensão, via campo `next`).

**No código (`inode.h` / `inode.c`):**

| Conceito Teórico | Função em `inode.h` | O que faz na prática |
| --- | --- | --- |
| Criar ficha vazia no disco | `inodeCreate(num, d)` | Aloca em RAM, zera campos, grava `number = num` e salva no disco |
| Trazer ficha do disco para a RAM | `inodeLoad(num, d)` | Lê a ficha `num` do disco e aloca cópia em RAM |
| Salvar alterações da ficha no disco | `inodeSave(inode)` | Grava a cópia da RAM de volta no setor correto do disco |
| Apagar ficha (limpeza em erro) | `inodeClear(inode)` | Zera a ficha (e suas extensões) no disco |
| Tamanho atual do arquivo/raiz | `inodeGetFileSize` / `inodeSetFileSize` | Lê ou altera quantos bytes úteis aquele arquivo tem |
| Anexar um novo bloco à ficha | `inodeAddBlock(inode, addr)` | Adiciona o endereço do bloco (criando extensão se passar de 8) e **já salva no disco** |
| Consultar bloco na posição `k` | `inodeGetBlockAddr(inode, k)` | Devolve o endereço do `k`-ésimo bloco *(usar via `getBlockAddrSafe()` para `k >= 8`)* |

**Regras críticas e armadilhas de `inode.c` contornadas no `myfs.c`:**
1. **Memória e persistência:** `inodeLoad()` e `inodeCreate()` usam `malloc()`, exigindo `free(inode)`. Alterações via `inodeSetFileSize()` ficam só em RAM até `inodeSave()`.
2. **Armadilha em `inodeGetBlockAddr()` para `k >= 8`:** se `next == 0`, tenta carregar o i-node `0` (*underflow* / *segfault*) e vaza memória quando existe extensão. Por isso `myfs.c` usa `getBlockAddrSafe()`.
3. **Armadilha em `inodeFindFreeInode()`:** retorna o campo `number` lido do disco e não para no fim da área de i-nodes. Por isso `myFSFormat()` inicializa `2..s.numInodes` com `inodeCreate()`, `myFSOpen()` usa `findFreeInode()`, e `myFSWrite()`/`dirWriteEntry()` checam `extensionAvailable()`.

## Camada 3: Infraestrutura no `myfs.c`

Veja como a Infraestrutura conecta o **Disco Virtual** com a **Memória RAM** após Formatar e Montar ([diagrama 02_arquitetura_disco_vs_ram.mmd](../diagramas/02_arquitetura_disco_vs_ram.mmd)):

```mermaid
flowchart LR
    subgraph DISCO["DISCO VIRTUAL (Persistente)"]
        S0["Setor 0: Superbloco"]
        S1["Setor 1: Reservado"]
        S2["Setores 2..N: Área de I-nodes<br/>(i-node 1 = Diretório Raiz)"]
        SB["Setores Bitmap<br/>(1 bit por bloco)"]
        SD["Setores de Dados<br/>(Blocos lógicos)"]
    end

    subgraph RAM["MEMÓRIA RAM (myfs.c - Variáveis Globais)"]
        GSB["sb (SuperBlock)<br/>blockSize, numInodes, etc."]
        GDISK["mountedDisk<br/>(qual disco está ativo)"]
        GBM["bitmap[]<br/>(cópia do mapa de bits)"]
        GFDS["fds[MAX_FDS]<br/>(descritores abertos)"]
    end

    S0 -->|"carregado no Mount"| GSB
    SB <-->|"lido no Mount / salvo a cada alloc ou free"| GBM
    SD <-->|"readBlock / writeBlock"| RAM
```

- **Formatação e Nascimento do Diretório Raiz (`myFSFormat`):** grava o layout no disco, inicializa os i-nodes `2..s.numInodes` via `inodeCreate()`, marca o bloco `0` no bitmap, cria o **i-node 1 (`MYFS_ROOT_INODE`)** como `FILETYPE_DIR` com `fileSize = 0` e bloco `0` já alocado, e salva o Superbloco no setor `0`.
- **Montagem e Ociosidade (`myFSxMount` e `myFSIsIdle`):** `x == 1` valida `MYFS_MAGIC`, carrega `sb`, aloca e lê `bitmap[]`, e define `mountedDisk`. `x == 0` exige `myFSIsIdle(d) == 1` (nenhum slot com `inUse == 1` em `fds[]`), persiste `bitmap[]` no disco, dá `free(bitmap)` e limpa os ponteiros.
- **Mapa de Bits (`allocBlock` e `freeBlock`):** `allocBlock()` encontra o primeiro bit `0`, marca `1`, persiste imediatamente o setor do bitmap (`bitmapSaveSectorOf()`) e devolve o LBA do bloco (ou `0` se cheio). `freeBlock()` zera o bit e persiste o setor (usado em rollbacks de erro).
- **Blocos Lógicos (`readBlock` e `writeBlock`):** leem e gravam `sb.sectorsPerBlock` setores de uma só vez.
- **Tabela de Descritores (`fds[MAX_FDS]`):** guarda `inUse`, `disk`, `inumber`, `inode`, `cursor` e `type`. O `fd` externo começa em `1`, mapeando para `fds[fd - 1]`.

## Camada 4: Operações de I/O no `myfs.c` (`myFSRead` e `myFSWrite`)

1. **Validação e sincronização (`validateFileFD` e `loadFDInode`):** `validateFileFD()` confere disco montado, intervalo `1..MAX_FDS`, `inUse`, `disk == mountedDisk` e `FILETYPE_REGULAR`. `loadFDInode()` recarrega o i-node do disco a cada leitura/escrita para manter múltiplos `fd`s abertos sobre o mesmo arquivo sincronizados.
2. **Proteção de extensões (`getBlockAddrSafe` e `extensionAvailable`):** `getBlockAddrSafe()` evita consultar blocos `>= 8` sem extensão alocada; `extensionAvailable()` garante que existe i-node livre dentro de `sb.numInodes` antes que `inodeAddBlock()` crie uma extensão.
3. **Aritmética de `cursor → bloco + deslocamento`:** calcula `blockIdx = cursor / sb.blockSize` e `blockOffset = cursor % sb.blockSize`, fazendo *read-modify-write* em escritas parciais para não corromper bytes vizinhos e salvando `fileSize` ao fim se o arquivo cresceu.

## Camada 5: Gerência de Arquivos e Diretório Raiz Interno (`myFSOpen` e `myFSClose`)

1. **Validação e normalização do `path` (`extractRootFilename`):** aceita `"/arquivo"` ou `"arquivo"`, removendo `/` inicial e rejeitando `NULL`, `""`, `"/"`, nomes `> 255` e caminhos com subdiretórios (`'/'` no meio).
2. **Busca ou criação no diretório raiz (`findInRootDir` e `addToRootDir`):**
   - Carrega o i-node `1` e busca o nome via `findInRootDir()` (usando `dirReadEntry()` sobre o fluxo contínuo de `260` bytes).
   - Se **existir**, carrega o i-node correspondente e valida `FILETYPE_REGULAR`.
   - Se **não existir**, encontra i-node livre (`findFreeInode()`), **aloca 1 bloco inicial obrigatório** (`allocBlock()`, para evitar que `inodeFindFreeInode()` o trate como livre), cria o i-node (`refCount = 1`, `FILETYPE_REGULAR`), anexa o bloco e grava a entrada `(name, inumber)` via `addToRootDir()` / `dirWriteEntry()` (que lida com cruzamento de fronteira de bloco e `extensionAvailable()`).
3. **Descritor e fechamento (`myFSOpen` e `myFSClose`):** `myFSOpen()` reserva slot livre em `fds[]` com `cursor = 0` e devolve `índice + 1`; `myFSClose()` libera `fds[idx].inode` e limpa o slot (`inUse = 0`), liberando `myFSIsIdle()`.
