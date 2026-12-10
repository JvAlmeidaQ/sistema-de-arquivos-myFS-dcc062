# Artefato 3: Guia de Consistência e Roteiro de Testes (7 Cenários VFS)

Este guia aplica os princípios de consistência de sistemas de arquivos (Tanenbaum, Seção 4.4.3) para validar todas as operações entregues em [myfs.c](../../myfs.c) via API VFS (`vfsInit`, `installMyFS`, `vfsFormat`, `vfsMountRoot`, `vfsOpen`, `vfsRead`, `vfsWrite`, `vfsClose`, `vfsUnmountRoot`, `myFSIsIdle`).

## 1. O que torna o `myFS` consistente?

Um sistema de arquivos guarda a mesma verdade em lugares diferentes (**Superbloco**, **I-nodes**, **Bitmap** e **Área de Dados**). Consistência significa que essas estruturas concordam entre si:

- **Consistência de Blocos (I-nodes × Bitmap):** todo bloco alocado em um i-node (inclusive extensões e o diretório raiz no i-node `1`) deve estar marcado como `1` no bitmap; blocos nunca alocados ficam `0`. Em caso de falha na criação de um arquivo em `myFSOpen()`, o bloco inicial é devolvido via `freeBlock()` e o i-node é limpo via `inodeClear()`.
- **Consistência de I-nodes (`bloco 0 != 0`):** como `inodeFindFreeInode()` (em `inode.c`) considera livre qualquer i-node com `bloco 0 == 0`, todo arquivo criado em `myFSOpen()` e o diretório raiz em `myFSFormat()` já nascem com seu 1.º bloco alocado.
- **Consistência de Descritores (`fds[]` × `myFSIsIdle()`):** desmontar via `myFSxMount(d, 0)` só é permitido quando todos os `fd`s daquele disco foram fechados via `myFSClose()`.

## 2. Mapa Visual: Falhas Clássicas e Prevenção no `myfs.c`

```mermaid
flowchart LR
    subgraph BUGS["Falhas Clássicas"]
        B1["Arquivo > 3 ou > 31 invisível após remount"]
        B2["Arquivo novo sobrescrevido por extensão"]
        B3["Crash / falha em arquivo > 8 blocos"]
        B4["Dados vizinhos corrompidos em escrita parcial"]
        B5["Sistema 'Preso' / Não Desmonta"]
    end

    subgraph PREVENCAO["Como foi prevenido no myfs.c"]
        C1["findInRootDir e addToRootDir usam dirReadEntry/dirWriteEntry<br/>em fluxo contínuo de 260B cruzando fronteiras de bloco"]
        C2["myFSOpen aloca o 1º bloco imediatamente na criação<br/>e myFSFormat aloca o bloco 0 do i-node 1"]
        C3["myFSFormat inicializa i-nodes 2..N com inodeCreate;<br/>getBlockAddrSafe e extensionAvailable protegem extensões"]
        C4["myFSWrite e dirWriteEntry fazem read-modify-write<br/>quando offset != 0 ou chunk < blockSize"]
        C5["myFSClose libera fds[idx].inode e zera inUse = 0,<br/>liberando myFSIsIdle(d) == 1"]
    end

    B1 --> C1
    B2 --> C2
    B3 --> C3
    B4 --> C4
    B5 --> C5
```

## 3. O "Raio-X" do Simulador (Como auditar o disco na prática)

No menu de Disco (`[D]` → `[R]`) do `main.c`, você pode ler qualquer intervalo de setores em hexadecimal:

1. **Bitmap em disco:** em um disco de `64` cilindros formatado com blocos de `1024` bytes (`2` setores), o setor `66` é o primeiro setor do bitmap:
   - Disco recém-formatado (só bloco `0` da raiz ocupado): byte `0` = `01` (`0000 0001`).
   - Após criar 1 arquivo pequeno de 1 bloco: byte `0` = `03` (`0000 0011`).
   - Após escrever `10` blocos (`10240` bytes) em um arquivo: `1` bloco da raiz + `10` do arquivo = `11` bits ligados (`FF 07`).
2. **Conteúdo previsível nos arquivos:** quando você escreve usando o menu `[I]` → `[W]` do simulador, ele preenche os bytes repetindo o nome do arquivo, permitindo confirmar visualmente nos setores de dados que os blocos foram gravados na posição correta.

## 4. Roteiro da Bateria de Testes Integrados (7 Cenários VFS)

| # | Cenário de Teste | O que executar via API VFS / Simulador | O que está sendo validado | Resultado Esperado |
| :-: | --- | --- | --- | --- |
| **1** | **Registro, Formatação e Montagem** | `installMyFS()`, tentar `vfsMountRoot` em disco não formatado, testar `blockSize` inválido (`0`, `500`, `513`), formatar (`512`, `1024`), montar, tentar formatar disco montado e montar 2.º disco. | Validações de `myFSFormat`, `myFSxMount`, `MYFS_MAGIC` e exclusividade de `mountedDisk`. | Rejeita inválidos (`-1`) e aceita formatação/montagem válidas (`0` no VFS). |
| **2** | **Persistência Real** | Formatar → Montar → `vfsOpen("/persist.txt")` → `vfsWrite` → `vfsClose` → `vfsUnmountRoot` → `diskDisconnect` → `diskConnect` → `vfsMountRoot` → `vfsOpen("/persist.txt")` → `vfsRead`. | Superbloco, `inodeSave()`, gravação real no arquivo de disco e localização pelo nome pós-remontagem. | Reabre o arquivo existente e lê exatamente os mesmos bytes gravados. |
| **3** | **Fronteira de Blocos na Raiz (`260B × 1024B`)** | Formatar com `1024B` → Criar **5 arquivos** via `vfsOpen` escrevendo conteúdo distinto → Desmontar e remontar → Reabrir e ler o **4.º e o 5.º**. | A 4.ª entrada começa no byte `780` (Bloco 0) e termina no `1039` (Bloco 1). Testa crescimento do i-node `1` e leitura/escrita cruzando blocos. | 4.º e 5.º arquivos encontrados pelo nome e lidos sem corrupção. |
| **4** | **Extensões de I-node (`> 8` blocos)** | Criar `/grande.bin` e escrever `10240B` (`10` blocos); criar mais `30` arquivos (total `> 31` entradas no i-node `1` = `9` blocos) → Desmontar, remontar e ler `/grande.bin` e o último arquivo. | Inicialização de `2..numInodes` no `myFSFormat()`, `inodeAddBlock()` encadeando extensões no arquivo e na raiz, e leitura via `getBlockAddrSafe()`. | Todos os `10240B` e o arquivo da 9.ª página da raiz são lidos intactos. |
| **5** | **Leitura/Escrita Parcial e 2 `fd`s Simultâneos** | Escrever `300B`, fechar, abrir, ler `100B` + `200B` (EOF `0`), escrever `1000B` cruzando bloco; abrir 2 `fd`s simultâneos no mesmo arquivo, escrever `1200B` em `fdA` e ler em `fdB`. | Aritmética de `cursor`, *read-modify-write* em escrita parcial e sincronização via `loadFDInode()`. | Nenhum byte vizinho corrompido; `fdB` lê os `1200B` escritos por `fdA`. |
| **6** | **Ociosidade (`myFSIsIdle`)** | Checar `myFSIsIdle == 1` → `vfsOpen` → `myFSIsIdle == 0` → `vfsUnmountRoot()` (deve falhar) → `vfsClose()` → `myFSIsIdle == 1` → `vfsUnmountRoot()` (deve passar). | Integração entre `fds[]`, `myFSClose()`, `myFSIsIdle()` e `myFSxMount(d, 0)`. | Desmontagem bloqueada enquanto houver arquivo aberto e liberada após fechar. |
| **7** | **Erros de Borda, Disco Cheio e I-nodes Cheios** | Testar `vfsOpen` com `NULL`, `""`, `"/"`, `"/sub/arq"`, nome `> 255`; `vfsRead`/`Write`/`Close` com `fd` inválido/fechado; encher blocos de dados e encher área de i-nodes em disco pequeno. | Validação defensiva, `allocBlock() == 0`, `findFreeInode() == 0` e `extensionAvailable() == 0`. | Todas as operações inválidas ou de limite retornam `-1` (ou escrita parcial limpa) sem *segfault*. |
