# Guia Geral do Projeto — Trabalho Prático myFS (DCC062)

Este arquivo é o **ponto de partida** para navegar pelos guias, diagramas e resultados de validação do sistema de arquivos implementado em [myfs.c](../myfs.c).

> **Escopo entregue (conforme enunciado):** foram implementadas exclusivamente em `myfs.c` as **8 funções de operação sobre arquivos e gerência do sistema de arquivos** (`installMyFS`, `myFSIsIdle`, `myFSFormat`, `myFSxMount`, `myFSOpen`, `myFSRead`, `myFSWrite`, `myFSClose`), mantendo `opendirFn`, `readdirFn`, `linkFn`, `unlinkFn` e `closedirFn` como `NULL` em `installMyFS()`. O diretório raiz (`i-node 1`) é manipulado internamente por `myFSOpen()`.

---

## 1. Mapa da Pasta `Docs/`

### Guias de Estudo e Apresentação (leia nesta ordem)
1. [00_Visao_Geral_Teoria_myFS.md](guias/00_Visao_Geral_Teoria_myFS.md) — Teoria simplificada (Tanenbaum Cap. 4), grafo de dependências e as 3 ideias centrais do `myFS`.
2. [01_Mapa_do_Codigo_Existente.md](guias/01_Mapa_do_Codigo_Existente.md) — Como `util.c`, `inode.c` e cada camada do `myfs.c` se conectam.
3. [02_Fluxogramas_Logicos_myFS.md](guias/02_Fluxogramas_Logicos_myFS.md) — Fluxogramas lógicos da entrada de `260` bytes no diretório raiz, `myFSOpen`/`myFSClose`, `myFSRead`/`myFSWrite` e `myFSFormat`/`myFSxMount`.
4. [03_Guia_de_Consistencia_e_Testes.md](guias/03_Guia_de_Consistencia_e_Testes.md) — Consistência em disco, raio-x de setores no simulador e roteiro dos 7 cenários de teste via VFS.
5. [04_Guia_de_Apresentacao_e_Defesa.md](guias/04_Guia_de_Apresentacao_e_Defesa.md) — Ciclo de vida completo de um arquivo e resumo das decisões arquiteturais.
6. [05_Guia_Defesa_Oral_myFS.md](guias/05_Guia_Defesa_Oral_myFS.md) — Guia rápido para a sabatina presencial: tabela de globais, mapa das 8 funções + auxiliares na ordem exata do `myfs.c` e 14 perguntas e respostas.
7. [06_Roteiro_Testes_Ao_Vivo_Simulador.md](guias/06_Roteiro_Testes_Ao_Vivo_Simulador.md) — Passo a passo visual nos menus `[D]`, `[F]` e `[I]` do `main.c` para demonstrar o sistema ao vivo.
8. [04_Erros_Encontrados_e_Limitacoes.md](04_Erros_Encontrados_e_Limitacoes.md) — Anotação de erros nos arquivos "proibidos" do simulador, correções de integração em `myfs.c` e resultado da suíte dos 7 cenários.

### Diagramas Mermaid (`diagramas/`)
| Ordem | Arquivo | O que explica |
| :---: | --- | --- |
| 01 | [01_arquitetura_dependencias_modulos.mmd](diagramas/01_arquitetura_dependencias_modulos.mmd) | Camadas do projeto (`disk`/`util` → `inode` → infraestrutura/open/I/O/raiz interno em `myfs.c` → `vfs` → `main`) |
| 02 | [02_arquitetura_disco_vs_ram.mmd](diagramas/02_arquitetura_disco_vs_ram.mmd) | Regiões do disco virtual (`Superbloco`, `I-nodes`, `Bitmap`, `Dados`) vs globais em RAM (`sb`, `mountedDisk`, `bitmap`, `fds[]`) |
| 04 | [04_auxiliar_entrada_260B_offset.mmd](diagramas/04_auxiliar_entrada_260B_offset.mmd) | Leitura/escrita de uma entrada de 260 bytes no i-node `1` por `offset`, lidando com cruzamento de fronteira de bloco e `extensionAvailable()` |
| 09 | [09_ciclo_de_vida_completo.mmd](diagramas/09_ciclo_de_vida_completo.mmd) | Diagrama de sequência ponta a ponta (`installMyFS` → `Format` → `Mount` → `Open` → `Write` → `Close` → `Mount` → `Open` → `Read` → `Close` → `Umount`) |

### Referências Originais (`referencias/`)
- [TP-myFS-1.pdf](referencias/TP-myFS-1.pdf) — Enunciado oficial do trabalho prático.
- [Plano de Desenvolvimento — Trabalho Prático myFS (DCC062)-1.pdf](referencias/Plano%20de%20Desenvolvimento%20%E2%80%94%20Trabalho%20Pr%C3%A1tico%20myFS%20%28DCC062%29-1.pdf) — Plano original do grupo.
- [TP_Video_introdutorio_sem_timestamps.md](referencias/TP_Video_introdutorio_sem_timestamps.md) — Transcrição do vídeo introdutório do professor.

---

## 2. Estado Final do Código em `myfs.c`

Tudo que foi implementado pelo grupo fica **exclusivamente** em [myfs.c](../myfs.c) (sem modificar `vfs.h`, `vfs.c`, `inode.h`, `inode.c`, `disk.h`, `disk.c`, `util.h`, `util.c`, `main.c` ou `myfs.h`).

| Grupo | Funções no `myfs.c` | Status |
| --- | --- | --- |
| **Infraestrutura e VFS** | `installMyFS`, `myFSIsIdle`, `myFSFormat`, `myFSxMount`, `superblockSave`, `superblockLoad`, `zeroSector`, `blockIndexToAddr`, `blockAddrToIndex`, `bitmapSaveSectorOf`, `allocBlock`, `freeBlock`, `readBlock`, `writeBlock`, `findFreeInode` | Implementado e validado |
| **Gerência de Arquivos e Raiz Interna** | `myFSOpen`, `myFSClose`, `extractRootFilename`, `findInRootDir`, `addToRootDir`, `dirReadEntry`, `dirWriteEntry` | Implementado e validado |
| **Operações de I/O** | `myFSRead`, `myFSWrite`, `validateFileFD`, `loadFDInode`, `getBlockAddrSafe`, `extensionAvailable` | Implementado e validado |

---

## 3. Como Compilar e Testar

Na raiz do repositório ([SistemasOperacionais / myFS](../)):

```bash
gcc -Wall -Wextra *.c -o simulador
./simulador
```

Para validar o comportamento completo, siga os **7 cenários** em [03_Guia_de_Consistencia_e_Testes.md](guias/03_Guia_de_Consistencia_e_Testes.md) ou o roteiro ao vivo em [06_Roteiro_Testes_Ao_Vivo_Simulador.md](guias/06_Roteiro_Testes_Ao_Vivo_Simulador.md).
