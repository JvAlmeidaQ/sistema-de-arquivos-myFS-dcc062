#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "disk.h"
#include "inode.h"
#include "myfs.h"
#include "util.h"
#include "vfs.h"

int myFSIsIdle(Disk *d);

int main(void) {
    char diskPath[] = "/tmp/test_7_scen_disk.bin";
    char diskPath2[] = "/tmp/test_7_scen_disk2.bin";
    remove(diskPath);
    remove(diskPath2);

    // =========================================================================
    // CENÁRIO 1: Registro, Formatação (válidos/inválidos) e Montagem
    // =========================================================================
    vfsInit();
    assert(installMyFS() == 1);

    assert(diskCreateRawDisk(diskPath, 64) == 0);
    assert(diskCreateRawDisk(diskPath2, 4) == 0);
    Disk *d = diskConnect(0, diskPath);
    Disk *d2 = diskConnect(1, diskPath2);
    assert(d != NULL && d2 != NULL);

    // Montar disco não formatado deve falhar
    assert(vfsMountRoot(d, 1) == -1);

    // blockSize inválidos
    assert(vfsFormat(d, 0, 1) == -1);
    assert(vfsFormat(d, 500, 1) == -1);
    assert(vfsFormat(d, 513, 1) == -1);
    assert(vfsFormat(NULL, 1024, 1) == -1);

    // Formatação válida (512B e 1024B) e montagem
    assert(vfsFormat(d, 512, 1) > 10);
    int totalBlocks = vfsFormat(d, 1024, 1);
    assert(totalBlocks > 20);
    assert(vfsMountRoot(d, 1) == 0);

    // Recusa formatar disco montado e recusa montar segundo disco simultaneamente
    assert(vfsFormat(d, 1024, 1) == -1);
    assert(vfsFormat(d2, 1024, 1) > 1);
    assert(vfsMountRoot(d2, 1) == -1);
    printf("[OK] Cenario 1: Registro, Formatacao e Montagem\n");

    // =========================================================================
    // CENÁRIO 2: Persistência Real
    // =========================================================================
    int fd = vfsOpen("/persist.txt");
    assert(fd >= 1);
    const char *msg = "Dados persistidos entre desmontagens!";
    assert(vfsWrite(fd, msg, strlen(msg)) == (int)strlen(msg));
    assert(vfsClose(fd) == 0);

    assert(vfsUnmountRoot() == 0);
    assert(diskDisconnect(d) == 0);

    d = diskConnect(0, diskPath);
    assert(d != NULL);
    assert(vfsMountRoot(d, 1) == 0);

    fd = vfsOpen("/persist.txt");
    assert(fd >= 1);
    char rbuf[128] = {0};
    assert(vfsRead(fd, rbuf, sizeof(rbuf) - 1) == (int)strlen(msg));
    assert(strcmp(rbuf, msg) == 0);
    assert(vfsClose(fd) == 0);
    printf("[OK] Cenario 2: Persistencia Real\n");

    // =========================================================================
    // CENÁRIO 3: Fronteira de Blocos no Diretório Raiz (260B x 1024B)
    // =========================================================================
    assert(vfsUnmountRoot() == 0);
    assert(vfsFormat(d, 1024, 1) > 20);
    assert(vfsMountRoot(d, 1) == 0);

    for (int i = 1; i <= 5; i++) {
        char p[32], content[64];
        snprintf(p, sizeof(p), "/arq_%d.txt", i);
        snprintf(content, sizeof(content), "conteudo-arquivo-%d", i);
        fd = vfsOpen(p);
        assert(fd >= 1);
        assert(vfsWrite(fd, content, strlen(content)) == (int)strlen(content));
        assert(vfsClose(fd) == 0);
    }

    assert(vfsUnmountRoot() == 0);
    assert(vfsMountRoot(d, 1) == 0);

    for (int i = 4; i <= 5; i++) {
        char p[32], expected[64], actual[64] = {0};
        snprintf(p, sizeof(p), "/arq_%d.txt", i);
        snprintf(expected, sizeof(expected), "conteudo-arquivo-%d", i);
        fd = vfsOpen(p);
        assert(fd >= 1);
        assert(vfsRead(fd, actual, sizeof(actual) - 1) == (int)strlen(expected));
        assert(strcmp(actual, expected) == 0);
        assert(vfsClose(fd) == 0);
    }
    printf("[OK] Cenario 3: Fronteira de Blocos no Diretorio Raiz (260B x 1024B)\n");

    // =========================================================================
    // CENÁRIO 4: Extensões de i-node (> 8 blocos) no arquivo e na raiz
    // =========================================================================
    fd = vfsOpen("/grande.bin");
    assert(fd >= 1);
    unsigned char bigW[10240];
    for (int i = 0; i < (int)sizeof(bigW); i++) bigW[i] = (unsigned char)('A' + (i % 26));
    assert(vfsWrite(fd, (const char *)bigW, sizeof(bigW)) == (int)sizeof(bigW));
    assert(vfsClose(fd) == 0);

    // Cria mais 30 arquivos (total 35 entradas -> i-node 1 com 9 blocos > 8!)
    for (int i = 0; i < 30; i++) {
        char p[32], tag[32];
        snprintf(p, sizeof(p), "/lote_%02d.txt", i);
        snprintf(tag, sizeof(tag), "tag-%02d", i);
        fd = vfsOpen(p);
        assert(fd >= 1);
        assert(vfsWrite(fd, tag, strlen(tag)) == (int)strlen(tag));
        assert(vfsClose(fd) == 0);
    }

    assert(vfsUnmountRoot() == 0);
    assert(vfsMountRoot(d, 1) == 0);

    // Reabre /grande.bin após remontagem e confere todos os 10240B
    fd = vfsOpen("/grande.bin");
    assert(fd >= 1);
    unsigned char bigR[10240];
    memset(bigR, 0, sizeof(bigR));
    assert(vfsRead(fd, (char *)bigR, sizeof(bigR)) == (int)sizeof(bigR));
    assert(memcmp(bigW, bigR, sizeof(bigW)) == 0);
    assert(vfsClose(fd) == 0);

    // Reabre o último arquivo da lista (lote_29.txt, na 9ª página da raiz)
    fd = vfsOpen("/lote_29.txt");
    assert(fd >= 1);
    memset(rbuf, 0, sizeof(rbuf));
    assert(vfsRead(fd, rbuf, sizeof(rbuf) - 1) == 6);
    assert(strcmp(rbuf, "tag-29") == 0);
    assert(vfsClose(fd) == 0);
    printf("[OK] Cenario 4: Extensoes de i-node (> 8 blocos) em arquivo e raiz\n");

    // =========================================================================
    // CENÁRIO 5: Leitura/escrita parciais, fronteira e 2 FDs simultâneos
    // =========================================================================
    fd = vfsOpen("/parcial.txt");
    assert(fd >= 1);
    char pbuf[1300];
    for (int i = 0; i < 1300; i++) pbuf[i] = (char)('0' + (i % 10));
    assert(vfsWrite(fd, pbuf, 300) == 300);
    assert(vfsClose(fd) == 0);

    fd = vfsOpen("/parcial.txt");
    assert(fd >= 1);
    char r100[100], r300[300];
    assert(vfsRead(fd, r100, 100) == 100);
    assert(memcmp(r100, pbuf, 100) == 0);
    assert(vfsRead(fd, r300, 300) == 200);
    assert(memcmp(r300, pbuf + 100, 200) == 0);
    assert(vfsRead(fd, r300, 10) == 0);
    assert(vfsWrite(fd, pbuf + 300, 1000) == 1000);
    assert(vfsClose(fd) == 0);

    // 2 FDs simultâneos no mesmo arquivo
    int fdA = vfsOpen("/compart.txt");
    int fdB = vfsOpen("/compart.txt");
    assert(fdA >= 1 && fdB >= 1 && fdA != fdB);
    assert(vfsWrite(fdA, pbuf, 1200) == 1200);
    char rComp[1300] = {0};
    assert(vfsRead(fdB, rComp, 1200) == 1200);
    assert(memcmp(rComp, pbuf, 1200) == 0);
    assert(vfsClose(fdA) == 0);
    assert(vfsClose(fdB) == 0);
    printf("[OK] Cenario 5: Parcial, fronteira e 2 FDs simultaneos\n");

    // =========================================================================
    // CENÁRIO 6: Ociosidade (myFSIsIdle)
    // =========================================================================
    assert(myFSIsIdle(d) == 1);
    fd = vfsOpen("/parcial.txt");
    assert(fd >= 1);
    assert(myFSIsIdle(d) == 0);
    assert(vfsUnmountRoot() == -1);
    assert(vfsClose(fd) == 0);
    assert(myFSIsIdle(d) == 1);
    assert(vfsUnmountRoot() == 0);
    assert(vfsMountRoot(d, 1) == 0);
    printf("[OK] Cenario 6: Ociosidade (myFSIsIdle)\n");

    // =========================================================================
    // CENÁRIO 7: Erros de borda, disco cheio e área de i-nodes cheia
    // =========================================================================
    assert(vfsOpen(NULL) == -1);
    assert(vfsOpen("") == -1);
    assert(vfsOpen("/") == -1);
    assert(vfsOpen("/sub/arq") == -1);
    char tooLong[300];
    memset(tooLong, 'x', 256);
    tooLong[256] = '\0';
    assert(vfsOpen(tooLong) == -1);

    assert(vfsRead(0, rbuf, 10) == -1);
    assert(vfsRead(-1, rbuf, 10) == -1);
    assert(vfsRead(MAX_FDS + 1, rbuf, 10) == -1);
    assert(vfsWrite(0, "a", 1) == -1);
    assert(vfsClose(0) == -1);
    assert(vfsClose(1) == -1); // nenhum fd aberto!

    // Disco pequeno (d2, 4 cilindros) até encher blocos de dados e área de i-nodes
    assert(vfsUnmountRoot() == 0);
    assert(vfsMountRoot(d2, 1) == 0);

    // 7a. Enche blocos de dados
    fd = vfsOpen("/cheio.bin");
    assert(fd >= 1);
    char blk[1024];
    memset(blk, 'Z', sizeof(blk));
    int hitFull = 0;
    for (int i = 0; i < 500; i++) {
        int w = vfsWrite(fd, blk, sizeof(blk));
        if (w < (int)sizeof(blk)) {
            hitFull = 1;
            break;
        }
    }
    assert(hitFull == 1);
    assert(vfsClose(fd) == 0);

    // 7b. Enche área de i-nodes
    assert(vfsUnmountRoot() == 0);
    assert(vfsFormat(d2, 1024, 1) > 1);
    assert(vfsMountRoot(d2, 1) == 0);
    int hitInodeFull = 0;
    for (int i = 0; i < 100; i++) {
        char p[32];
        snprintf(p, sizeof(p), "/in_%d.txt", i);
        int f = vfsOpen(p);
        if (f < 0) {
            hitInodeFull = 1;
            break;
        }
        assert(vfsClose(f) == 0);
    }
    assert(hitInodeFull == 1);

    assert(vfsUnmountRoot() == 0);
    assert(diskDisconnect(d) == 0);
    assert(diskDisconnect(d2) == 0);
    remove(diskPath);
    remove(diskPath2);
    printf("[OK] Cenario 7: Erros de borda, disco cheio e area de i-nodes cheia\n");

    printf("\nTODOS OS 7 CENARIOS VFS PASSARAM COM SUCESSO!\n");
    return 0;
}
