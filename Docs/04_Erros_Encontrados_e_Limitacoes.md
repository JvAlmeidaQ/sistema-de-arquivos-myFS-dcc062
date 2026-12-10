# Registro de Erros, Limitações e Validação (`myFS`)

Este documento registra:
1. **Problemas encontrados nos arquivos originais do simulador ("proibidos" de editar)**, úteis para apresentar ao professor e justificar as proteções adotadas em [myfs.c](../myfs.c).
2. **Ajustes de integração e adequação ao escopo** realizados em [myfs.c](../myfs.c) sem alterar nenhum arquivo proibido.
3. **Resultado da suíte final de 7 cenários via API VFS** (após a remoção das 5 funções de diretório/link riscadas no enunciado).

---

## 1. Erros e Warnings nos Arquivos "Proibidos" (Não Modificados)

> Conforme a regra do trabalho, **nenhum** destes arquivos foi alterado. Todos os contornos necessários foram feitos exclusivamente dentro de [myfs.c](../myfs.c).

### 1.1 [inode.c](../inode.c)
1. **`inodeGetBlockAddr` — acesso fora dos limites e *memory leak* em blocos `>= 8` (linhas 310–332):**
   - **Sem checagem de `i->next == 0`:** quando `blockNum >= 8` (`NUMBLOCKS_PERINODE`) e o i-node não possui extensão (`i->next == 0`), a função chama `inodeLoad(0, i->d)`. Em `inodeLoad(0, d)` (linha 154), `(number - 1)` sofre *underflow* em `unsigned int` (`0 - 1 = 4294967295`), tentando ler um setor inválido; se `ni` retornar `NULL`, `ni->next` / `ni->inodeItem[offset]` causa *segmentation fault*.
   - **Vazamento de memória (*memory leak*):** quando `blockNum >= 8` e a extensão existe, `Inode *ni = inodeLoad(...)` (linhas 321 e 326) nunca é liberado com `free(ni)` antes do `return ni->inodeItem[offset];` (linha 328).
   - **Warnings de compilação:** variável não utilizada `numblocks` (linha 311) e comparação entre `int` e `unsigned int` em `a < extNum` (linha 322).
   - **Contorno em `myfs.c`:** criação de `getBlockAddrSafe()` para percorrer a cadeia de `next` com segurança e retornar `0` antes de chamar `inodeGetBlockAddr()`.

2. **`inodeFindFreeInode` — dependência do campo `number` no disco e varredura sem limite (linhas 336–348):**
   - **Retorna `0` se a área de i-nodes foi apenas zerada:** a função verifica `inodeGetBlockAddr(i, 0) == 0`, mas retorna `inodeGetNumber(i)` (campo `number` lido do setor no disco) em vez do índice `a` do laço. Se o `myFSFormat()` apenas zerar os setores de i-nodes (`zeroSector`), todo i-node ainda não criado tem `number == 0` no disco — fazendo `inodeFindFreeInode()` retornar `0` e **impedindo que `inodeAddBlock()` aloque i-nodes de extensão (`> 8` blocos)**.
   - **Laço sem limite superior:** `for (unsigned int a = startFrom; number == 0; a++)` não recebe `numInodes`; se a área de i-nodes estiver cheia, continua lendo setores do bitmap e da área de dados interpretando-os como i-nodes até atingir o fim do disco.
   - **Contorno em `myfs.c`:** em `myFSFormat()`, todos os i-nodes (`2..s.numInodes`) são inicializados via `inodeCreate(n, d)` para gravar `number = n` no disco; `myFSOpen()` usa `findFreeInode()` (restrita a `2..sb.numInodes`); e `myFSWrite()` / `dirWriteEntry()` chamam `extensionAvailable()` antes de alocar novo bloco, garantindo que haja um i-node livre entre o último da cadeia e `sb.numInodes` antes que `inodeAddBlock()` chame `inodeFindFreeInode()`.

3. **`inodeCreate` — ponteiro nulo não verificado (linhas 78–87):**
   - Linha 80: `Inode *i = malloc(sizeof(Inode));` é seguido diretamente de `i->d = d;` sem testar `if (!i) return NULL;`.

### 1.2 [vfs.h](../vfs.h) e [vfs.c](../vfs.c)
1. **Comentário multilinha acidental (`vfs.h` linha 159 e `vfs.c` linha 134):**
   - Os comentários terminam com barra invertida (`//... Retorna 0\`), gerando warning `-Wcomment` no `gcc -Wall` e engolindo a linha seguinte do comentário.
2. **Desreferência de ponteiro nulo em `vfsUnregisterFS` (`vfs.c` linha 174):**
   - `if (fsId == rootFS->fsid) return -1;` não verifica `if (rootFS && fsId == rootFS->fsid)`. Chamar `vfsUnregisterFS()` sem nenhum sistema de arquivos montado (`rootFS == NULL`) causa *segmentation fault*.

### 1.3 [util.c](../util.c)
- Linhas 21 e 32 (`ul2char` e `char2ul`): comparação `int i < sizeof(unsigned int)` (`size_t`) gera warnings `-Wsign-compare`.

### 1.4 [main.c](../main.c)
- **Linha 395 (`doFileWrite`):** `for (int a=0; a<nbytes; a++)` gera warning `-Wsign-compare` (`int` vs `unsigned int`).
- **Leitura de `fd` via `scanf` e acesso a `fds[fd-1]` (`doFileReadPrint`, `doFileWrite`, `doFileClose`):** `fd` é declarado como `int`, mas lido com `scanf(" %u", &fd)`, e `fds[fd-1]` é acessado para impressão sem validar `1 <= fd <= MAX_FDS`.

---

## 2. Ajustes e Correções Realizados em `myfs.c`

| # | Ajuste realizado | Problema evitado | Solução aplicada em `myfs.c` |
| :-: | --- | --- | --- |
| **1** | **Fluxo contínuo de `260B` no diretório raiz (`i-node 1`)** | Versão anterior de `findInRootDir`/`addToRootDir` alinhava `3` entradas por bloco de `1024B` desperdiçando `244B` por bloco e dessincronizando `fileSize`. | `findInRootDir()` e `addToRootDir()` usam `dirReadEntry()` e `dirWriteEntry()`, gravando e lendo entradas contínuas de `260B` cruzando fronteiras de bloco. |
| **2** | **Inicialização dos i-nodes no `myFSFormat()`** | Sem gravar `number` nos i-nodes `2..s.numInodes`, `inodeFindFreeInode()` falhava ao alocar extensões acima de `8` blocos. | `myFSFormat()` inicializa `2..s.numInodes` via `inodeCreate(n, d)` + `free()`. |
| **3** | **Proteção de área de i-nodes cheia (`extensionAvailable`)** | `inodeFindFreeInode()` em `inode.c` não respeita `sb.numInodes` e poderia invadir bitmap/dados ao criar extensão. | `myFSWrite()` e `dirWriteEntry()` verificam `extensionAvailable(inode, blockIdx)` antes de alocar novo bloco quando uma nova extensão for necessária. |
| **4** | **Adequação ao escopo do enunciado** | As 5 funções de diretório/link estavam riscadas no enunciado (`TP-myFS-1.pdf`). | Remoção das 5 funções (`myFSOpenDir`, `myFSReadDir`, `myFSLink`, `myFSUnlink`, `myFSCloseDir`) e definição explícita dos 5 ponteiros como `NULL` em `installMyFS()`. |

---

## 3. Resultado da Suíte Final de 7 Cenários via API VFS

Todos os **7 cenários integrados** (sem chamar funções de diretório/link) passaram com **0 warnings em `myfs.c`** sob `gcc -Wall -Wextra -c *.c`:

- `[OK]` **Cenário 1 — Registro, Formatação e Montagem:** `installMyFS() == 1`, rejeição de disco não formatado e `blockSize` inválido (`0`, `500`, `513`), formatação válida (`512B`, `1024B`), montagem, recusa de formatar disco montado e recusa de montar segundo disco simultaneamente.
- `[OK]` **Cenário 2 — Persistência Real:** criação de `/persist.txt`, escrita, fechamento, desmontagem, desconexão, reconexão, montagem, reabertura pelo nome e leitura idêntica.
- `[OK]` **Cenário 3 — Fronteira de Blocos no Diretório Raiz (`260B × 1024B`):** criação de 5 arquivos via `vfsOpen()`, desmontagem/remontagem e reabertura/leitura íntegra do 4.º e 5.º arquivos (cruzando fronteira bloco `0` → bloco `1`).
- `[OK]` **Cenário 4 — Extensões de I-node (`> 8` blocos):** arquivo `/grande.bin` com `10240B` (`10` blocos) e diretório raiz com `35` entradas (`9100B` = `9` blocos no i-node `1`), validados após remontagem.
- `[OK]` **Cenário 5 — Parcial, Fronteira e 2 `fd`s Simultâneos:** leitura parcial (`100B + 200B + EOF 0`), escrita cruzando fronteira (`300B + 1000B`) e sincronização entre 2 descritores abertos simultaneamente no mesmo arquivo (`/compart.txt`) via `loadFDInode()`.
- `[OK]` **Cenário 6 — Ociosidade (`myFSIsIdle`):** bloqueio de `vfsUnmountRoot()` enquanto há arquivo aberto e desmontagem bem-sucedida após `vfsClose()`.
- `[OK]` **Cenário 7 — Erros de Borda, Disco Cheio e Área de I-nodes Cheia:** rejeição segura de `NULL`, `""`, `"/"`, `"/sub/arq"`, nome `> 255` e `fd`s inválidos/fechados, além de esgotamento de blocos de dados e da área de i-nodes sem *crash* nem corrupção.
