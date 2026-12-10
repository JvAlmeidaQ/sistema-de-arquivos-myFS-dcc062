# Guia 5: Defesa Oral e Sabatina Presencial (`myfs.c`)

Guia de consulta rápida para a apresentação presencial, baseado estritamente no código final em [myfs.c](../../myfs.c) (`1059` linhas, sem as 5 funções de diretório/link riscadas no enunciado) e em [04_Erros_Encontrados_e_Limitacoes.md](../04_Erros_Encontrados_e_Limitacoes.md).

---

## 1. Visão Geral e Fluxo de Vida (Nascimento → Uso → Morte)

### 1.1 Variáveis Globais Estáticas de `myfs.c`

| Variável (Linha) | Onde nasce / inicializa | Onde é usada | Onde é limpa / liberada |
| --- | --- | --- | --- |
| `sb` (`SuperBlock`, L58) | Preenchida na memória em `myFSxMount(d, 1)` via `superblockLoad` a partir do setor `0` (L389); no disco nasce em `myFSFormat()` (`superblockSave`, L348). | Em todo o arquivo (`blockSize`, `sectorsPerBlock`, `numInodes`, `bitmapBeginSector`, `dataBeginSector`, `numDataBlocks`). | Sobrescrita na próxima montagem (`myFSxMount(d, 1)`); com `mountedDisk == NULL` na desmontagem fica inativa. |
| `mountedDisk` (`Disk *`, L64) | Recebe `d` ao final de `myFSxMount(d, 1)` (L391). Começa `NULL`. | `allocBlock`, `freeBlock`, `readBlock`, `writeBlock`, `findFreeInode`, `extensionAvailable`, `myFSOpen`, `validateFileFD`, e `myFSFormat` (impede formatar disco montado). | Volta para `NULL` em `myFSxMount(d, 0)` após gravar o bitmap e validar `myFSIsIdle(d)` (L414). |
| `bitmap` (`unsigned char *`, L65) | Alocada via `malloc` e lida dos setores `bitmapBeginSector..dataBeginSector-1` em `myFSxMount(d, 1)` (L378–L390). Começa `NULL`. | `allocBlock()` (marca bit `1` e persiste setor com `bitmapSaveSectorOf`) e `freeBlock()` (marca bit `0` e persiste setor). | Gravada no disco, liberada com `free(bitmap)` e zerada para `NULL` em `myFSxMount(d, 0)` (L405–L413). |
| `fds[MAX_FDS]` (`FileDescriptor[]`, L83) | Zerada na inicialização global (`.bss`, `inUse = 0`). Cada slot ativo nasce em `myFSOpen()` (L604–L609). | `myFSIsIdle`, `validateFileFD`, `myFSRead`, `myFSWrite`, `myFSClose`. `fd` externo = `índice + 1` (`1..128`). | Liberada em `myFSClose()` (L904–L914): dá `free(inode)` se existir e zera todos os campos (`inUse = 0`). |
| `myfsInfo` (`FSInfo`, L1036) | Preenchida e registrada via `vfsRegisterFS(&myfsInfo)` em `installMyFS()` (L1038–L1059). | Mantém os 8 ponteiros de função ativos (e os 5 de diretório/link como `NULL`) usados pelo `vfs.c` / `main.c`. | Estática; vive até o encerramento do processo. |

### 1.2 Grafo de Dependências

```mermaid
flowchart BT
    DISK["disk.c / disk.h<br/>(Setores físicos de 512B)"]
    UTIL["util.c / util.h<br/>(ul2char / char2ul: uint ↔ 4 bytes)"]
    INODE["inode.c / inode.h<br/>(inodeCreate, Load, Save, Clear, AddBlock, GetBlockAddr)"]
    INODE --> DISK
    INODE --> UTIL

    INFRA["Infraestrutura (myfs.c)<br/>installMyFS, myFSFormat, myFSxMount, myFSIsIdle<br/>allocBlock, freeBlock, readBlock, writeBlock, findFreeInode"]
    INFRA --> DISK
    INFRA --> UTIL
    INFRA --> INODE

    ROOT["Diretório Raiz Interno (i-node 1 em myfs.c)<br/>dirReadEntry, dirWriteEntry (fluxo contínuo 260B)<br/>extractRootFilename, findInRootDir, addToRootDir"]
    OPEN["Gerência de Arquivos (myfs.c)<br/>myFSOpen, myFSClose, fds[]"]
    IO["Operações de I/O (myfs.c)<br/>myFSRead, myFSWrite, validateFileFD<br/>loadFDInode, getBlockAddrSafe, extensionAvailable"]

    ROOT --> INFRA
    ROOT --> IO
    ROOT --> INODE
    ROOT --> UTIL
    OPEN --> INFRA
    OPEN --> INODE
    OPEN -->|"busca nome / registra novo arquivo"| ROOT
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

---

## 2. Mapa das 8 Funções Entregues + Auxiliares Críticas

Ordem exata de aparição em [myfs.c](../../myfs.c):

### Auxiliares de Superbloco e Setor (L86–L123)
- **`superblockSave` (L86) / `superblockLoad` (L99):** serializam/desserializam os 7 campos de `SuperBlock` (`SB_NUM_FIELDS`) no setor `0` usando `ul2char`/`char2ul` e `diskWriteSector`/`diskReadSector`.
- **`zeroSector` (L118):** preenche um buffer de `512B` com `0` e grava no setor LBA `addr` via `diskWriteSector()`.

### 1. `myFSIsIdle` *(obrigatória — L128)*
- **Objetivo:** verifica se o disco `d` está ocioso para permitir desmontagem.
- **Dependências:** lê a tabela global `fds[MAX_FDS]`.
- **Disco/RAM:** somente leitura em RAM; não altera disco nem memória.
- **Retorno:** `0` se houver algum slot com `inUse && disk == d`; `1` se ocioso.

### Auxiliares de Blocos e I-nodes (L146–L240)
- **`blockIndexToAddr` (L146) / `blockAddrToIndex` (L151):** convertem entre índice no bitmap (`0..numDataBlocks-1`) e endereço LBA (`dataBeginSector + index * sectorsPerBlock`), validando alinhamento e faixa.
- **`bitmapSaveSectorOf` (L163):** grava no disco apenas o setor do bitmap que contém o bit `index`.
- **`allocBlock` (L170) / `freeBlock` (L190):** `allocBlock()` acha o 1.º bit `0` em `bitmap[]`, marca `1`, persiste o setor via `bitmapSaveSectorOf()` (desfazendo se falhar) e retorna o LBA (ou `0` se cheio); `freeBlock()` zera o bit e persiste o setor (usado em rollbacks de falha na criação/escrita), retornando `0` ou `-1`.
- **`readBlock` (L200) / `writeBlock` (L213):** leem/gravam `sb.sectorsPerBlock` setores consecutivos a partir de `addr` após validar `mountedDisk` e `blockAddrToIndex(addr)`. Retornam `0` ou `-1`.
- **`findFreeInode` (L225):** varre **apenas** `2..sb.numInodes` com `inodeLoad()`, checa `inodeGetBlockAddr(i, 0) == 0` e devolve o índice `n` (ou `0` se todos ocupados), contornando o laço sem limite de `inodeFindFreeInode()`.

### 2. `myFSFormat` *(obrigatória — L246)*
- **Objetivo:** formata o disco `d` com blocos de `blockSize` bytes (múltiplo de `512`).
- **Dependências:** `diskGetNumSectors`, `inodeNumInodesPerSector`, `inodeAreaBeginSector`, `zeroSector`, `inodeCreate`, `inodeSet*`, `inodeAddBlock`, `superblockSave`.
- **Disco/RAM:** calcula layout (`1` i-node por `4` blocos), zera setor `1` e área de i-nodes, **inicializa os i-nodes `2..s.numInodes` via `inodeCreate()`** (para que `inodeFindFreeInode()` leia `number != 0`), marca bit `0 = 1` no bitmap, zera bloco `0` de dados, cria o diretório raiz no i-node `1` (`FILETYPE_DIR`, `refCount = 1`, bloco `0` anexado) e grava o Superbloco no setor `0`. Não altera globais de montagem.
- **Retorno:** `s.numDataBlocks` (`> 0`) em sucesso; `-1` em erro (`d == NULL`, `d == mountedDisk`, `blockSize` inválido, disco pequeno ou falha de I/O).

### 3. `myFSxMount` *(obrigatória — L359)*
- **Objetivo:** monta (`x == 1`) ou desmonta (`x == 0`) o disco `d`.
- **Dependências:** `superblockLoad`, `diskReadSector`, `myFSIsIdle`, `diskWriteSector`.
- **Disco/RAM:** em `x == 1`, lê Superbloco, confere `MYFS_MAGIC`, aloca `bitmap` em RAM, lê os setores do bitmap e define `sb`, `bitmap`, `mountedDisk`. Em `x == 0`, checa `myFSIsIdle(d)`, grava `bitmap` de volta no disco, dá `free(bitmap)` e zera `bitmap = NULL`, `mountedDisk = NULL`.
- **Retorno:** `1` em sucesso; `0` em erro (disco já montado, magic inválido, `x` inválido ou sistema ocupado).

### Auxiliares de Path e Diretório Raiz Interno (L431–L507 e L922–L1025)
- **`extractRootFilename` (L431):** remove `/` inicial opcional; rejeita `NULL`, `""`, `"/"`, `'/'` no meio (subdiretórios) e tamanho `> 255`. Retorna `0` ou `-1`.
- **`findInRootDir` (L451):** varre o i-node `1` de `0` até `fileSize` em passos de `260` bytes via `dirReadEntry()`, retornando o `inumber` ativo cujo nome bate (`strcmp`), ou `0`.
- **`addToRootDir` (L470):** varre `0..fileSize` via `dirReadEntry()` em uma passada: rejeita duplicata, guarda o 1.º slot com `inumber == 0` se existir, grava `(inum, name)` via `dirWriteEntry()`, e incrementa `fileSize` (`+ 260`) + `inodeSave(root)` se anexou no fim.
- **`dirReadEntry` (L922) / `dirWriteEntry` (L959):** leem e gravam exatamente `260` bytes (`4B` do `inumber` via `char2ul`/`ul2char` + `256B` do nome) em laço a partir de `offset`, lidando com entradas que cruzam fronteiras de bloco (ex.: 4.ª entrada nos bytes `780..1039` em blocos de `1024B`). Ao precisar de bloco novo no i-node `1`, `dirWriteEntry()` verifica `extensionAvailable(root, blockIdx)` antes de chamar `allocBlock()` + `inodeAddBlock()`, e usa *read-modify-write* nos blocos existentes.

### 4. `myFSOpen` *(obrigatória — L513)*
- **Objetivo:** abre arquivo regular existente na raiz ou cria um novo se não existir.
- **Dependências:** `extractRootFilename`, `inodeLoad`, `findInRootDir`, `findFreeInode`, `allocBlock`, `inodeCreate`, `inodeAddBlock`, `addToRootDir`.
- **Disco/RAM:** se existir no i-node `1`, carrega o i-node e exige `FILETYPE_REGULAR`. Se não existir, busca i-node livre (`findFreeInode()`), **aloca 1.º bloco obrigatório** (`firstBlock`), cria i-node (`FILETYPE_REGULAR`, `refCount = 1`), anexa `firstBlock` e registra no diretório raiz via `addToRootDir()` (desfazendo bloco/i-node em caso de erro). Em ambos os casos reserva um slot livre em `fds[]` com `cursor = 0` e `inode = fileInode`.
- **Retorno:** `freeIdx + 1` (`1..MAX_FDS`) em sucesso; `-1` em erro.

### Auxiliares Críticas de FD e Extensões (L614–L714)
- **`validateFileFD` (L614):** confere `mountedDisk != NULL`, `sb.blockSize > 0`, `1 <= fd <= MAX_FDS`, `inUse`, `disk == mountedDisk` e `type == FILETYPE_REGULAR`; retorna `fd - 1` ou `-1`.
- **`loadFDInode` (L628):** se `entry->inode != NULL`, recarrega uma cópia fresca do disco (`inodeLoad`), substituindo a anterior em RAM (`*owned = 0`) para manter múltiplos `fd`s abertos sobre o mesmo arquivo sincronizados; senão carrega com `*owned = 1`.
- **`getBlockAddrSafe` (L646):** para `blockIdx < 8` chama `inodeGetBlockAddr()`; para `blockIdx >= 8` percorre a cadeia `inodeGetNextNumber()` e devolve `0` se `nextNum == 0` **antes** de chamar `inodeGetBlockAddr()`, evitando *underflow* em `inodeLoad(0, d)` e *segfault*.
- **`extensionAvailable` (L679):** antes de alocar novo bloco quando uma nova extensão será necessária (`numBlocks >= 8` e `(numBlocks - 8) % 14 == 0`), caminha até o último i-node `last` da cadeia e verifica se há ao menos 1 i-node livre (`bloco 0 == 0`) entre `last` e `sb.numInodes`, impedindo que `inodeFindFreeInode()` em `inode.c` saia da área de i-nodes.

### 5. `myFSRead` *(obrigatória — L722)*
- **Objetivo:** lê até `nbytes` a partir de `entry->cursor` para `buf`.
- **Dependências:** `validateFileFD`, `loadFDInode`, `getBlockAddrSafe`, `readBlock`.
- **Disco/RAM:** limita ao restante até `fileSize`; em laço calcula `blockIdx = cursor / blockSize` e `blockOffset = cursor % blockSize`, lê via `getBlockAddrSafe` + `readBlock`, copia para `buf` e avança `entry->cursor`. Não altera o disco.
- **Retorno:** bytes lidos (`0` se `nbytes == 0` ou `cursor >= fileSize`); `-1` se erro antes de ler qualquer byte.

### 6. `myFSWrite` *(obrigatória — L791)*
- **Objetivo:** grava até `nbytes` de `buf` no arquivo a partir de `entry->cursor`.
- **Dependências:** `validateFileFD`, `loadFDInode`, `getBlockAddrSafe`, `extensionAvailable`, `allocBlock`, `inodeAddBlock`, `readBlock`, `writeBlock`, `inodeSave`.
- **Disco/RAM:** quando `blockAddr == 0`, checa `extensionAvailable()`, aloca bloco (`allocBlock`) e anexa (`inodeAddBlock`). Em escritas parciais (`blockOffset != 0 || chunk < sb.blockSize`), zera bloco novo ou lê bloco existente (*read-modify-write*) antes de gravar (`writeBlock`). Avança `entry->cursor` e, se cresceu além de `fileSize`, atualiza e salva com `inodeSave()`.
- **Retorno:** bytes escritos (`0` se `nbytes == 0`); `-1` se falhar ao salvar `fileSize` ou não gravar nenhum byte.

### 7. `myFSClose` *(obrigatória — L898)*
- **Objetivo:** fecha um descritor de arquivo regular.
- **Dependências:** `validateFileFD`.
- **Disco/RAM:** apenas RAM; dá `free(fds[idx].inode)` se não nulo e limpa `inUse = 0`, `disk`, `inumber`, `cursor`, `type`.
- **Retorno:** `0` em sucesso; `-1` se `fd` inválido ou não for `FILETYPE_REGULAR`.

### 8. `installMyFS` *(obrigatória — L1038)*
- **Objetivo:** registra o `myFS` (`MYFS_ID = 1`, `MYFS_NAME = "myFS"`) no VFS.
- **Dependências:** `vfsRegisterFS`.
- **Disco/RAM:** preenche os 7 callbacks de FS/arquivo em `myfsInfo`, define explicitamente `opendirFn`, `readdirFn`, `linkFn`, `unlinkFn` e `closedirFn` como `NULL` (L1050–L1054) e chama `vfsRegisterFS(&myfsInfo)`.
- **Retorno:** `MYFS_ID` (`1`) em sucesso; `-1` se o registro falhar.

---

## 3. Bateria de Perguntas & Respostas (Sabatina do Professor)

1. **Como o simulador (`main.c`) encontra e chama as funções de vocês?**
   > Na inicialização, `main.c` chama `installMyFS()` (L1038), que preenche os ponteiros da `struct FSInfo myfsInfo` e registra no VFS com `vfsRegisterFS()`. Os 5 ponteiros de diretório/link riscados no enunciado ficam explicitamente `NULL` (L1050–L1054). A partir daí, o simulador chama apenas funções `vfs*`, que redirecionam para `myfs.c`.

2. **Como o disco fica particionado fisicamente após o `myFSFormat()`?**
   > Em `myFSFormat()` (L246–L352): setor `0` guarda o Superbloco (`7` campos com `MYFS_MAGIC = 0x6D794653`); setor `1` é reservado; a partir de `inodeAreaBeginSector()` (setor `2`) ficam os i-nodes (`1` i-node para cada `4` blocos, arredondado em setores inteiros); logo depois vem o bitmap (`1` bit por bloco de dados); e o restante é a área de dados.

3. **Por que `myFSFormat()` inicializa os i-nodes `2..s.numInodes` com `inodeCreate()` em vez de só zerar os setores?**
   > Porque `inodeFindFreeInode()` em `inode.c` retorna `inodeGetNumber(i)` (campo `number` lido do disco) em vez do índice do laço. Se os setores ficassem apenas zerados, `number` seria `0` e `inodeAddBlock()` falharia ao tentar criar extensões acima de `8` blocos. Inicializar `2..s.numInodes` no `myFSFormat()` (L307–L313) resolve sem editar `inode.c`.

4. **O que garante que `inodeFindFreeInode()` não invada o bitmap ou os dados se a área de i-nodes encher?**
   > Duas proteções: na criação de arquivos em `myFSOpen()`, usamos `findFreeInode()` (L225), que limita o laço a `sb.numInodes`; e antes de anexar bloco que exija nova extensão em `myFSWrite()` (L832) ou `dirWriteEntry()` (L988), chamamos `extensionAvailable()` (L679) para garantir que existe i-node livre entre o fim da cadeia e `sb.numInodes`.

5. **Por que vocês criaram `getBlockAddrSafe()` em vez de chamar `inodeGetBlockAddr()` direto?**
   > Porque `inodeGetBlockAddr()` em `inode.c` não valida `i->next == 0` quando `blockNum >= 8`, chamando `inodeLoad(0, d)` (que sofre *underflow* em `0 - 1` e pode causar *segfault*), além de vazar memória em extensões. `getBlockAddrSafe()` (L646) percorre a cadeia `inodeGetNextNumber()` antes e devolve `0` com segurança se a extensão não existir.

6. **O que fica na RAM quando `myFSxMount(d, 1)` monta, e o que acontece ao desmontar (`x == 0`)?**
   > Na montagem (`x == 1`, L365–L393), validamos `MYFS_MAGIC` e carregamos o Superbloco em `sb`, uma cópia do bitmap em `bitmap` e `mountedDisk = d`. Na desmontagem (`x == 0`, L396–L416), exigimos `myFSIsIdle(d) == 1`, gravamos `bitmap` de volta no disco, damos `free(bitmap)` e zeramos `bitmap` e `mountedDisk`.

7. **Se `bitmap` fica em RAM, toda alocação só é salva na desmontagem?**
   > Não: tanto `allocBlock()` (L179) quanto `freeBlock()` (L196) chamam `bitmapSaveSectorOf()` imediatamente após alterar o bit, persistindo o setor do bitmap no disco a cada alocação ou liberação.

8. **Por que `myFSOpen()` já aloca um bloco de dados (`firstBlock`) ao criar um arquivo vazio?**
   > Porque tanto `findFreeInode()` (L234) quanto `inodeFindFreeInode()` em `inode.c` consideram livre qualquer i-node com `bloco 0 == 0`. Sem o 1.º bloco alocado, um arquivo recém-criado e ainda não escrito poderia ser escolhido como i-node livre ou de extensão para outro arquivo e ser sobrescrito. O mesmo vale para o bloco `0` do diretório raiz no `myFSFormat()` (L340).

9. **Como `myFSOpen()` sabe se o arquivo já existe ou precisa ser criado?**
   > `extractRootFilename()` (L431) normaliza `"/nome"` ou `"nome"` e bloqueia subdiretórios (`'/'`). Em seguida, `findInRootDir()` (L451) varre o i-node `1`: se achar (`targetInum != 0`), carrega o i-node e confirma `FILETYPE_REGULAR`; se não achar, cria o i-node com `firstBlock` e grava a entrada no i-node `1` via `addToRootDir()` (L538–L600).

10. **Como funciona o diretório raiz interno no `i-node 1` e por que entradas cruzam fronteira de bloco?**
    > O diretório raiz é armazenado no i-node `1` como fluxo contínuo de entradas de `260` bytes (`4` bytes do `inumber` via `ul2char`/`char2ul` + `256` bytes do nome terminado em `\0`). Como `1024` não é múltiplo de `260`, a 4.ª entrada começa no byte `780` do bloco `0` e termina no bloco `1`; `dirReadEntry()` (L922) e `dirWriteEntry()` (L959) processam os `260` bytes em laço usando divisão e resto por `sb.blockSize`.

11. **Como `myFSWrite()` evita apagar dados vizinhos em escritas menores que 1 bloco?**
    > Quando `blockOffset != 0` ou `chunk < sb.blockSize` (L852–L863), `myFSWrite()` zera o buffer se o bloco acabou de ser alocado (`isNewBlock`), ou faz `readBlock()` para carregar o conteúdo atual do disco antes de sobrescrever apenas o intervalo `[blockOffset, blockOffset + chunk)`.

12. **O que acontece se um mesmo arquivo for aberto duas vezes simultaneamente (`fdA` e `fdB`)?**
    > Cada `myFSOpen()` cria um descritor independente em `fds[]` com seu próprio `cursor`. A cada `myFSRead()` ou `myFSWrite()`, `loadFDInode()` (L628) recarrega o i-node do disco via `inodeLoad()`, garantindo que `fdB` enxergue novos blocos e o `fileSize` atualizado gravados por `fdA`.

13. **O que acontece quando um arquivo cresce além de 8 blocos?**
    > Cada i-node guarda `8` blocos diretos. No 9.º bloco (`blockIdx == 8`), `myFSWrite()` (L832) valida `extensionAvailable()`, aloca o bloco no bitmap e chama `inodeAddBlock()` (de `inode.c`), que busca um i-node livre na área inicializada e encadeia a extensão no campo `next` (suportando `14` blocos adicionais por extensão).

14. **Como `myFSIsIdle()` impede a desmontagem enquanto há arquivos abertos?**
    > `myFSIsIdle()` (L128) percorre `fds[MAX_FDS]` e retorna `0` se existir qualquer entrada com `inUse && disk == d`. Só após `myFSClose()` (L898) liberar `fds[idx].inode` e zerar `inUse = 0` é que `myFSxMount(d, 0)` (L401) permite desmontar.

---

## 4. Roteiro de Testes ao Vivo

Para executar a demonstração passo a passo no simulador (ou rodar a suíte automatizada dos 7 cenários), siga o guia dedicado:

- [**Guia 6: Roteiro de Testes ao Vivo no Simulador (`main.c`)**](06_Roteiro_Testes_Ao_Vivo_Simulador.md)
