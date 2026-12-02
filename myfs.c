/*
*  myfs.c - Implementacao do sistema de arquivos MyFS
*
*  Autores: SUPER_PROGRAMADORES_C
*  Projeto: Trabalho Pratico II - Sistemas Operacionais
*  Organizacao: Universidade Federal de Juiz de Fora
*  Departamento: Dep. Ciencia da Computacao
*
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "myfs.h"
#include "vfs.h"
#include "inode.h"
#include "util.h"

/*
bloco : 2 setores (bloco 1024 bytes, setor 512 bytes)

setor 0       : indice do caderno (SUPERBLOCO)
setor 1       : em branco (reservada)
setors 2-65   : fichas dos arquivos (I-NODES)
setor 66      : lista de blocos livres/ocupadas (BITMAP)
setors 67+    : conteudo dos arquivos (DADOS)
*/

//Declaracoes globais

/* ---------------------------------------------------------------------
*  SUPERBLOCO - "ficha tecnica" do disco, gravada no setor 0
*  Guarda como o disco foi organizado na formatacao, para que a
*  montagem saiba onde fica cada regiao (i-nodes, bitmap, dados).
* --------------------------------------------------------------------- */

#define MYFS_MAGIC 0x6D794653u  //"myFS" em ASCII: marca de disco formatado
#define SUPERBLOCK_SECTOR 0     //Setor onde o superbloco e' gravado
#define SB_NUM_FIELDS 7         //Quantidade de campos do superbloco

typedef struct {
	unsigned int magic;             //MYFS_MAGIC se o disco e' myFS
	unsigned int blockSize;         //Tamanho do bloco em bytes
	unsigned int sectorsPerBlock;   //blockSize / DISK_SECTORDATASIZE
	unsigned int numInodes;         //Quantidade de i-nodes
	unsigned int bitmapBeginSector; //Primeiro setor do bitmap
	unsigned int dataBeginSector;   //Primeiro setor da area de dados
	unsigned int numDataBlocks;     //Quantidade de blocos de dados
} SuperBlock;

static SuperBlock sb;   //Copia em memoria do superbloco do disco montado

/* ---------------------------------------------------------------------
 *  ESTADO DO DISCO MONTADO
 * --------------------------------------------------------------------- */

static Disk *mountedDisk = NULL;      //Disco montado (NULL = nenhum)
static unsigned char *bitmap = NULL;  //Copia do bitmap na RAM

/* ---------------------------------------------------------------------
 *  TABELA DE DESCRITORES (compartilhada por arquivos e diretorios)
 *  O fd N devolvido ao usuario corresponde a fds[N-1] (fds comecam em 1).
 *  Por ser global, a tabela comeca zerada: todas as linhas livres.
 * --------------------------------------------------------------------- */

typedef struct {
	int inUse;             //1 = linha em uso, 0 = livre
	Disk *disk;            //Disco do arquivo
	unsigned int inumber;  //Numero do i-node do arquivo/diretorio
	Inode *inode;          //I-node carregado na memoria (opcional)
	unsigned int cursor;   //Posicao atual (bytes, ou entrada no diretorio)
	int type;              //FILETYPE_REGULAR ou FILETYPE_DIR (vfs.h)
} FileDescriptor;

static FileDescriptor fds[MAX_FDS];

//Grava o superbloco s no setor 0 do disco d, via ul2char.
static int superblockSave (Disk *d, SuperBlock *s) {
	unsigned char sector[DISK_SECTORDATASIZE]; //rascunho do setor 0
	unsigned int f[SB_NUM_FIELDS] = { s->magic, s->blockSize,
		s->sectorsPerBlock, s->numInodes, s->bitmapBeginSector,
		s->dataBeginSector, s->numDataBlocks };
	memset (sector, 0, DISK_SECTORDATASIZE);
	for (int a = 0; a < SB_NUM_FIELDS; a++)
		ul2char (f[a], &sector[a * sizeof(unsigned int)]);
	return diskWriteSector (d, SUPERBLOCK_SECTOR, sector);
}

//Le o setor 0 do disco d e preenche s, via char2ul.
static int superblockLoad (Disk *d, SuperBlock *s) {
	unsigned char sector[DISK_SECTORDATASIZE];
	unsigned int f[SB_NUM_FIELDS];
	if (diskReadSector (d, SUPERBLOCK_SECTOR, sector) < 0) return -1;
	for (int a = 0; a < SB_NUM_FIELDS; a++)
		char2ul (&sector[a * sizeof(unsigned int)], &f[a]);
	s->magic = f[0];
	s->blockSize = f[1];
	s->sectorsPerBlock = f[2];
	s->numInodes = f[3];
	s->bitmapBeginSector = f[4];
	s->dataBeginSector = f[5];
	s->numDataBlocks = f[6];
	return 0;
}


//Grava um setor inteiro com zeros.
static int zeroSector (Disk *d, unsigned long addr) {
	unsigned char sector[DISK_SECTORDATASIZE];
	memset (sector, 0, DISK_SECTORDATASIZE);
	return diskWriteSector (d, addr, sector);
}

//Funcao para verificacao se o sistema de arquivos esta ocioso, ou seja,
//se nao ha quisquer descritores de arquivos em uso atualmente. Retorna
//um positivo se ocioso ou, caso contrario, 0.
int myFSIsIdle (Disk *d) {
	for (int a = 0; a < MAX_FDS; a++)
		if (fds[a].inUse && fds[a].disk == d)
			return 0;     //algo aberto nesse disco: ocupado
	return 1;             //nada aberto: ocioso
}

//Funcao para formatacao de um disco com o novo sistema de arquivos
//com tamanho de blocos igual a blockSize. Retorna o numero total de
//blocos disponiveis no disco, se formatado com sucesso. Caso contrario,
//retorna -1.

#define MYFS_ROOT_INODE 1        //I-node reservado ao diretorio raiz
#define MYFS_BLOCKS_PER_INODE 4  //Proporcao: 1 i-node para cada 4 blocos
#define MYFS_BITS_PER_SECTOR (DISK_SECTORDATASIZE * 8) //bits de bitmap/setor

static unsigned int blockIndexToAddr (unsigned int index) {
	return sb.dataBeginSector + index * sb.sectorsPerBlock;
}

static int blockAddrToIndex (unsigned int addr) {
	if (addr < sb.dataBeginSector) return -1;               //antes da area de dados
	if ((addr - sb.dataBeginSector) % sb.sectorsPerBlock != 0)
		return -1;                                        //meio de um bloco
	unsigned int index = (addr - sb.dataBeginSector) / sb.sectorsPerBlock;
	if (index >= sb.numDataBlocks) return -1;             //depois do fim do disco
	return (int) index;
}

static int bitmapSaveSectorOf (unsigned int index) {
	unsigned int s = index / MYFS_BITS_PER_SECTOR;   //qual setor do bitmap
	return diskWriteSector (mountedDisk, sb.bitmapBeginSector + s,
	                        &bitmap[s * DISK_SECTORDATASIZE]);
}

static unsigned int allocBlock (void) {
	if (!mountedDisk) return 0;
	for (unsigned int i = 0; i < sb.numDataBlocks; i++) {
		if (!(bitmap[i / 8] & (1 << (i % 8)))) {
			bitmap[i / 8] |= (1 << (i % 8));
			if (bitmapSaveSectorOf (i) < 0) {
				bitmap[i / 8] &= ~(1 << (i % 8));        //se falhar desfaz
				return 0;
			}
			return blockIndexToAddr (i);
		}
	}
	return 0;
}

static int freeBlock (unsigned int addr) {
	int i = blockAddrToIndex (addr);
	if (!mountedDisk || i < 0) return -1;
	bitmap[i / 8] &= ~(1 << (i % 8));
	return bitmapSaveSectorOf (i);
}

//Le o bloco de endereco addr inteiro (sb.blockSize bytes) para buf.
static int readBlock (unsigned int addr, unsigned char *buf) {
	if (!mountedDisk || blockAddrToIndex (addr) < 0) return -1;
	for (unsigned int s = 0; s < sb.sectorsPerBlock; s++)
		if (diskReadSector (mountedDisk, addr + s,
		                    &buf[s * DISK_SECTORDATASIZE]) < 0)
			return -1;
	return 0;
}

//Grava o bloco de endereco addr inteiro (sb.blockSize bytes) a partir
//de buf.
static int writeBlock (unsigned int addr, unsigned char *buf) {
	if (!mountedDisk || blockAddrToIndex (addr) < 0) return -1;
	for (unsigned int s = 0; s < sb.sectorsPerBlock; s++)
		if (diskWriteSector (mountedDisk, addr + s,
		                     &buf[s * DISK_SECTORDATASIZE]) < 0)
			return -1;
	return 0;
}

//Procura um i-node livre SOMENTE dentro da area de i-nodes
static unsigned int findFreeInode (void) {
	if (!mountedDisk) return 0;
	for (unsigned int n = MYFS_ROOT_INODE + 1; n <= sb.numInodes; n++) {
		Inode *i = inodeLoad (n, mountedDisk);
		if (!i) return 0;
		unsigned int first = inodeGetBlockAddr (i, 0);  //bloco 0: sem risco do erro 2
		free (i);
		if (first == 0) return n;
	}
	return 0;
}

int myFSFormat (Disk *d, unsigned int blockSize) {
	SuperBlock s;
	unsigned char sector[DISK_SECTORDATASIZE];
	unsigned long numSectors;
	unsigned int inodesPerSector, inodeSectors, bitmapSectors;
	unsigned int estimatedBlocks, remaining;

	if (!d || d == mountedDisk || blockSize == 0 ||
	    blockSize % DISK_SECTORDATASIZE != 0)
		return -1;

	numSectors = diskGetNumSectors (d);
	inodesPerSector = inodeNumInodesPerSector ();
	if (numSectors <= inodeAreaBeginSector ()) return -1;

	if (zeroSector (d, SUPERBLOCK_SECTOR) < 0) return -1;

	s.magic = MYFS_MAGIC;
	s.blockSize = blockSize;
	s.sectorsPerBlock = blockSize / DISK_SECTORDATASIZE;

	//Area de i-nodes: 1 i-node para cada MYFS_BLOCKS_PER_INODE blocos
	//(folga para i-nodes de extensao), arredondada para setores inteiros
	estimatedBlocks = (numSectors - inodeAreaBeginSector ()) / s.sectorsPerBlock;
	s.numInodes = estimatedBlocks / MYFS_BLOCKS_PER_INODE;
	if (s.numInodes < inodesPerSector) s.numInodes = inodesPerSector;
	inodeSectors = (s.numInodes + inodesPerSector - 1) / inodesPerSector;
	s.numInodes = inodeSectors * inodesPerSector;

	//Bitmap logo depois da area de i-nodes
	s.bitmapBeginSector = inodeAreaBeginSector () + inodeSectors;
	if (numSectors <= s.bitmapBeginSector) return -1;

	//Tamanho do bitmap: 1 bit por bloco, arredondado para cima
	remaining = numSectors - s.bitmapBeginSector;
	bitmapSectors = (remaining / s.sectorsPerBlock + MYFS_BITS_PER_SECTOR - 1)
	                / MYFS_BITS_PER_SECTOR;
	if (bitmapSectors == 0) bitmapSectors = 1;
	if (remaining <= bitmapSectors) return -1;

	//Area de dados: todo o restante do disco
	s.dataBeginSector = s.bitmapBeginSector + bitmapSectors;
	s.numDataBlocks = (remaining - bitmapSectors) / s.sectorsPerBlock;
	if (s.numDataBlocks < 1) return -1;

	//setor reservado e area de i-nodes zerados
	if (zeroSector (d, 1) < 0) return -1;
	for (unsigned int a = 0; a < inodeSectors; a++)
		if (zeroSector (d, inodeAreaBeginSector () + a) < 0) return -1;

	//bitmap todo livre, exceto o bloco 0 (diretorio raiz)
	for (unsigned int a = 0; a < bitmapSectors; a++) {
		memset (sector, 0, DISK_SECTORDATASIZE);
		if (a == 0) sector[0] = 0x01;
		if (diskWriteSector (d, s.bitmapBeginSector + a, sector) < 0)
			return -1;
	}

	//bloco 0 zerado = diretorio raiz sem entradas
	for (unsigned int a = 0; a < s.sectorsPerBlock; a++)
		if (zeroSector (d, s.dataBeginSector + a) < 0) return -1;

	//diretorio raiz no i-node 1, ja com o bloco 0.
	Inode *root = inodeCreate (MYFS_ROOT_INODE, d);
	if (!root) return -1;
	inodeSetFileType (root, FILETYPE_DIR);
	inodeSetFileSize (root, 0);
	inodeSetOwner (root, 0);
	inodeSetGroupOwner (root, 0);
	inodeSetPermission (root, 0755);
	inodeSetRefCount (root, 1);
	if (inodeAddBlock (root, s.dataBeginSector) < 0) { //tambem salva
		free (root);
		return -1;
	}
	free (root);

	//superbloco
	if (superblockSave (d, &s) < 0) return -1;

	return (int) s.numDataBlocks;
}

//Funcao para montagem/desmontagem do sistema de arquivos, se possível.
//Na montagem (x=1) e' a chance de se fazer inicializacoes, como carregar
//o superbloco na memoria. Na desmontagem (x=0), quaisquer dados pendentes
//de gravacao devem ser persistidos no disco. Retorna um positivo se a
//montagem ou desmontagem foi bem sucedida ou, caso contrario, 0.
int myFSxMount (Disk *d, int x) {
	if (!d) return 0;

	//Montagem
	if (x == 1) {
		SuperBlock s;
		unsigned int bitmapSectors;
		if (mountedDisk) return 0;                 //ja ha disco montado
		if (superblockLoad (d, &s) < 0) return 0;  //le a ficha tecnica
		if (s.magic != MYFS_MAGIC) return 0;       //nao e' myFS

		//Traz o bitmap para a memoria
		bitmapSectors = s.dataBeginSector - s.bitmapBeginSector;
		unsigned char *bm = malloc (bitmapSectors * DISK_SECTORDATASIZE);
		if (!bm) return 0;
		for (unsigned int a = 0; a < bitmapSectors; a++)
			if (diskReadSector (d, s.bitmapBeginSector + a,
			                    &bm[a * DISK_SECTORDATASIZE]) < 0) {
				free (bm);
				return 0;
			}

		sb = s;
		bitmap = bm;
		mountedDisk = d;
		return 1;
	}

	//Desmontagem
	if (x == 0) {
		unsigned int bitmapSectors;
		if (d != mountedDisk) return 0;   //esse disco nao esta montado
		if (!myFSIsIdle (d)) return 0;    //ainda ha arquivos abertos

		//Grava o bitmap da memoria de volta no disco
		bitmapSectors = sb.dataBeginSector - sb.bitmapBeginSector;
		for (unsigned int a = 0; a < bitmapSectors; a++)
			if (diskWriteSector (d, sb.bitmapBeginSector + a,
			                     &bitmap[a * DISK_SECTORDATASIZE]) < 0)
				return 0;

		//Libera a memoria e "esquece" o disco
		free (bitmap);
		bitmap = NULL;
		mountedDisk = NULL;
		return 1;
	}

	return 0;   //x diferente de 0 e 1
}

//Funcao para abertura de um arquivo, a partir do caminho especificado
//em path, no disco montado especificado em d, no modo Read/Write,
//criando o arquivo se nao existir. Retorna um descritor de arquivo,
//em caso de sucesso. Retorna -1, caso contrario.
int myFSOpen (Disk *d, const char *path) {
	return -1;
}
	
//Funcao para a leitura de um arquivo, a partir de um descritor de arquivo
//existente. Os dados devem ser lidos a partir da posicao atual do cursor
//e copiados para buf. Terao tamanho maximo de nbytes. Ao fim, o cursor
//deve ter posicao atualizada para que a proxima operacao ocorra a partir
//do próximo byte apos o ultimo lido. Retorna o numero de bytes
//efetivamente lidos em caso de sucesso ou -1, caso contrario.
int myFSRead (int fd, char *buf, unsigned int nbytes) {
	return -1;
}

//Funcao para a escrita de um arquivo, a partir de um descritor de arquivo
//existente. Os dados de buf sao copiados para o disco a partir da posição
//atual do cursor e terao tamanho maximo de nbytes. Ao fim, o cursor deve
//ter posicao atualizada para que a proxima operacao ocorra a partir do
//proximo byte apos o ultimo escrito. Retorna o numero de bytes
//efetivamente escritos em caso de sucesso ou -1, caso contrario
int myFSWrite (int fd, const char *buf, unsigned int nbytes) {
	return -1;
}

//Funcao para fechar um arquivo, a partir de um descritor de arquivo
//existente. Retorna 0 caso bem sucedido, ou -1 caso contrario
int myFSClose (int fd) {
	return -1;
}

//Funcao para abertura de um diretorio, a partir do caminho
//especificado em path, no disco indicado por d, no modo Read/Write,
//criando o diretorio se nao existir. Retorna um descritor de arquivo,
//em caso de sucesso. Retorna -1, caso contrario.
int myFSOpenDir (Disk *d, const char *path) {
	return -1;
}

//Funcao para a leitura de um diretorio, identificado por um descritor
//de arquivo existente. Os dados lidos correspondem a uma entrada de
//diretorio na posicao atual do cursor no diretorio. O nome da entrada
//e' copiado para filename, como uma string terminada em \0 (max 255+1).
//O numero do inode correspondente 'a entrada e' copiado para inumber.
//Retorna 1 se uma entrada foi lida, 0 se fim de diretorio ou -1 caso
//mal sucedido
int myFSReadDir (int fd, char *filename, unsigned int *inumber) {
	return -1;
}

//Funcao para adicionar uma entrada a um diretorio, identificado por um
//descritor de arquivo existente. A nova entrada tera' o nome indicado
//por filename e apontara' para o numero de i-node indicado por inumber.
//Retorna 0 caso bem sucedido, ou -1 caso contrario.
int myFSLink (int fd, const char *filename, unsigned int inumber) {
	return -1;
}

//Funcao para remover uma entrada existente em um diretorio, 
//identificado por um descritor de arquivo existente. A entrada e'
//identificada pelo nome indicado em filename. Retorna 0 caso bem
//sucedido, ou -1 caso contrario.
int myFSUnlink (int fd, const char *filename) {
	return -1;
}

//Funcao para fechar um diretorio, identificado por um descritor de
//arquivo existente. Retorna 0 caso bem sucedido, ou -1 caso contrario.	
int myFSCloseDir (int fd) {
	return -1;
}

//Funcao para instalar seu sistema de arquivos no S.O., registrando-o junto
//ao virtual FS (vfs). Retorna um identificador unico (slot), caso
//o sistema de arquivos tenha sido registrado com sucesso.
//Caso contrario, retorna -1

#define MYFS_ID 1          //ID que o usuario digita no menu do simulador
#define MYFS_NAME "myFS"   //Nome exibido na listagem de sistemas de arquivos

static FSInfo myfsInfo;

int installMyFS (void) {
	myfsInfo.fsid = MYFS_ID;
	myfsInfo.fsname = MYFS_NAME;

	myfsInfo.isidleFn = myFSIsIdle;
	myfsInfo.formatFn = myFSFormat;
	myfsInfo.xMountFn = myFSxMount;
	myfsInfo.openFn = myFSOpen;
	myfsInfo.readFn = myFSRead;
	myfsInfo.writeFn = myFSWrite;
	myfsInfo.closeFn = myFSClose;
	myfsInfo.opendirFn = myFSOpenDir;
	myfsInfo.readdirFn = myFSReadDir;
	myfsInfo.linkFn = myFSLink;
	myfsInfo.unlinkFn = myFSUnlink;
	myfsInfo.closedirFn = myFSCloseDir;

	if (vfsRegisterFS (&myfsInfo) < 0) return -1;
	return MYFS_ID;
}
