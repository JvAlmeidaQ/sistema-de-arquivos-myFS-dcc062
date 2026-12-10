# Guia 6: Roteiro de Testes ao Vivo no Simulador (`main.c`)

Roteiro passo a passo para demonstrar o funcionamento completo do `myFS` ao vivo durante a apresentação. Cada passo mostra **exatamente qual tecla apertar** e **o que digitar** nos prompts do terminal.

---

## 0. Compilar e Abrir o Simulador

Na raiz do repositório, rode o script (ele compila, abre o simulador e apaga todos os `.o` automaticamente ao encerrar):

```bash
./run.sh
```

> **Dica de navegação nos menus do `main.c`:**
> - `[D]` = Disco (`Build`, `Connect`, `Read sector`, `Disconnect`)
> - `[F]` = Sistema de Arquivos (`List`, `Format`, `Mount`, `Show FDs`, `Umount`)
> - `[I]` = Operações de Arquivo (`Open`, `Read`, `Write`, `Close`)
> - `[<]` = Voltar para o menu principal

---

## Passo 1 — Criar, Formatar e Montar o Disco (`disco64`)

> **O que prova:** `installMyFS()`, `myFSFormat()` e `myFSxMount(d, 1)`.

1. No menu principal, entre em **`D`** *(Disk operations)*:
   - Digite **`B`** *(Build disk)*:
     - `Raw disk file`: **`disco64`** *(se já existir e quiser zerado, pode sobrescrever)*
     - `Number of cylinders`: **`64`**
   - Digite **`C`** *(Connect disk)*:
     - `Raw disk file`: **`disco64`** *(recebe o **Disk ID `0`**)*
   - Digite **`<`** para voltar ao menu principal.

2. Entre em **`F`** *(File system management)*:
   - Digite **`L`** *(List supported filesystems)* → confira que aparece **`FS ID: 1; FS Name: myFS`**.
   - Digite **`F`** *(Format a disk)*:
     - `Disk ID`: **`0`**
     - `Filesystem ID`: **`1`**
     - `Block size in # of sectors`: **`2`** *(2 × 512B = bloco lógico de `1024` bytes)*
   - Digite **`M`** *(Mount root filesystem)*:
     - `Disk ID`: **`0`**
     - `Filesystem ID`: **`1`**
   - Digite **`<`** para voltar ao menu principal.

3. *(Opcional — Raio-X do bitmap zerado)* Entre em **`D`** → **`R`** *(Read sector range)*:
   - `Disk ID`: **`0`** | `From sector`: **`66`** | `To sector`: **`66`**
   - **Resultado esperado:** o primeiro byte do setor `66` é **`01`** (apenas o bloco `0` do diretório raiz está ocupado).
   - Digite **`<`** para voltar.

---

## Passo 2 — Fronteira de Blocos (`260B × 1024B`) e Persistência Real

> **O que prova:** `myFSOpen()`, `myFSWrite()`, `myFSClose()`, `dirWriteEntry()`/`dirReadEntry()` cruzando fronteira de bloco (4.º arquivo começa no byte `780` do Bloco `0` e termina no `1039` do Bloco `1`) e persistência real após desconectar o disco.

### 2.1 Criar e gravar 5 arquivos
Entre em **`I`** *(File operations)* e repita o bloco abaixo para **`/f1`**, **`/f2`**, **`/f3`**, **`/f4`** e **`/f5`**:

1. Digite **`O`** *(Open file)* → caminho: **`/f1`** *(vai abrir como **`FD 1`**)*.
2. Digite **`W`** *(Write bytes)* → `File descriptor`: **`1`** | `Number of bytes`: **`50`**.
3. Digite **`C`** *(Close file)* → `File descriptor`: **`1`**.

*(Repita para `/f2`, `/f3`, `/f4` e `/f5` — como você fecha cada um antes de abrir o próximo, o FD será sempre **`1`**).*

### 2.2 Desmontar, desconectar e reconectar o disco
1. Digite **`<`** → entre em **`F`** → digite **`U`** *(Umount)* → digite **`<`**.
2. Entre em **`D`** → digite **`D`** *(Disconnect)* → `Disk ID`: **`0`**.
3. Ainda em **`D`**, digite **`C`** *(Connect)* → `Raw disk file`: **`disco64`** → digite **`<`**.
4. Entre em **`F`** → digite **`M`** *(Mount)* → `Disk ID`: **`0`** | `Filesystem ID`: **`1`** → digite **`<`**.

### 2.3 Reabrir o 4.º e o 5.º arquivos após remontagem
Entre em **`I`**:
1. Digite **`O`** → **`/f4`** (`FD 1`).
2. Digite **`R`** *(Read bytes)* → `File descriptor`: **`1`** | `Number of bytes`: **`50`**.
   - **Resultado esperado:** imprime `50` caracteres repetindo `/f4`.
3. Digite **`C`** → **`1`**.
4. Repita com **`/f5`** (`O` → `/f5` → `R` `1`, `50` → `C` `1`).
   - **Resultado esperado:** imprime `50` caracteres repetindo `/f5`.

---

## Passo 3 — Arquivo Grande (`> 8` blocos / Extensões) e Leitura Parcial

> **O que prova:** `myFSWrite()`/`myFSRead()` com i-nodes de extensão (`> 8` blocos), `getBlockAddrSafe()`, `extensionAvailable()` e avanço do `cursor` em leituras parciais.

Ainda em **`I`** *(File operations)*:

1. **Criar e gravar `10` blocos (`10240` bytes > `8` blocos):**
   - Digite **`O`** → **`/grande.txt`** (`FD 1`).
   - Digite **`W`** → `FD`: **`1`** | `Number of bytes`: **`10240`**.
   - Digite **`C`** → **`1`**.

2. **Testar leitura parcial em duas chamadas seguidas:**
   - Digite **`O`** → **`/grande.txt`** (`FD 1`).
   - Digite **`R`** → `FD`: **`1`** | `Number of bytes`: **`200`** *(lê os primeiros `200` bytes)*.
   - Digite **`R`** → `FD`: **`1`** | `Number of bytes`: **`200`** *(lê os próximos `200` bytes a partir do `cursor = 200`)*.
   - Digite **`C`** → **`1`** → digite **`<`**.

3. *(Raio-X do bitmap crescido)* Entre em **`D`** → **`R`**:
   - `Disk ID`: **`0`** | `From sector`: **`66`** | `To sector`: **`66`**
   - **Resultado esperado:** os primeiros bytes do setor `66` mostram vários bits ligados (bloco raiz + blocos dos arquivos `/f1..f5` + `10` blocos de `/grande.txt`).
   - Digite **`<`** para voltar.

---

## Passo 4 — Bloqueio de Desmontagem (`myFSIsIdle`) e Erros de Borda

> **O que prova:** `myFSIsIdle()` impedindo corrupção ao desmontar com arquivo aberto, e validações defensivas de caminho em `extractRootFilename()`.

1. **Testar caminho inválido (sem crash):**
   - Entre em **`I`** → **`O`** → **`/sub/arq`** → **deve retornar `FAILED`** (não há subdiretórios).
   - Ainda em **`I`** → **`O`** → **`/`** → **deve retornar `FAILED`** (`/` não é arquivo).

2. **Testar `myFSIsIdle` bloqueando desmontagem:**
   - Ainda em **`I`** → **`O`** → **`/f1`** *(fica aberto como `FD 1`)*.
   - Digite **`<`** → entre em **`F`** → digite **`S`** *(Show FDs — confirma `FD 1` aberto)*.
   - Digite **`U`** *(Umount)* → **deve retornar `FAILED` (`Root filesystem is busy`)**.

3. **Fechar e desmontar com sucesso:**
   - Digite **`<`** → entre em **`I`** → **`C`** → `FD`: **`1`**.
   - Digite **`<`** → entre em **`F`** → **`U`** *(Umount)* → **agora deve dar `successfully unmounted`!**
   - Digite **`<`** e **`Q`** para sair do simulador.

---

## Bônus — Rodar a Suíte Automatizada Completa (7 Cenários)

Se quiser rodar todos os **7 cenários integrados** automaticamente em poucos segundos a partir da raiz do repositório:

```bash
gcc -Wall -Wextra -I . Docs/testes/test_7_scenarios.c \
  disk.c util.c inode.c vfs.c myfs.c -o /tmp/test_7_scenarios && /tmp/test_7_scenarios
```
