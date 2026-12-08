/*
 *  myfs.c - Implementacao do sistema de arquivos MyFS
 *
 *  Autores: Gustavo Bersan Moreira Campos
 *           Murilo
 *           Theo
 *           Almeida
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
EXEMPLO de layout: disco de 64 cilindros (4096 setores) formatado com
blocos de 1024 bytes (2 setores de 512 bytes). Os numeros de setor mudam
com o tamanho do disco e do bloco; o codigo usa sempre os valores do
superbloco (sb).

setor 0        : indice do caderno (SUPERBLOCO)
setor 1        : em branco (reservado)
setores 2-65   : fichas dos arquivos (I-NODES)
setor 66       : lista de blocos livres/ocupados (BITMAP)
setores 67+    : conteudo dos arquivos (DADOS)
*/

// Declaracoes globais

/* ---------------------------------------------------------------------
 *  SUPERBLOCO - "ficha tecnica" do disco, gravada no setor 0
 *  Guarda como o disco foi organizado na formatacao, para que a
 *  montagem saiba onde fica cada regiao (i-nodes, bitmap, dados).
 * --------------------------------------------------------------------- */

#define MYFS_MAGIC 0x6D794653u //"myFS" em ASCII: marca de disco formatado
#define SUPERBLOCK_SECTOR 0	   // Setor onde o superbloco e' gravado
#define SB_NUM_FIELDS 7		   // Quantidade de campos do superbloco

typedef struct
{
	unsigned int magic;				// MYFS_MAGIC se o disco e' myFS
	unsigned int blockSize;			// Tamanho do bloco em bytes
	unsigned int sectorsPerBlock;	// blockSize / DISK_SECTORDATASIZE
	unsigned int numInodes;			// Quantidade de i-nodes
	unsigned int bitmapBeginSector; // Primeiro setor do bitmap
	unsigned int dataBeginSector;	// Primeiro setor da area de dados
	unsigned int numDataBlocks;		// Quantidade de blocos de dados
} SuperBlock;

static SuperBlock sb; // Copia em memoria do superbloco do disco montado

/* ---------------------------------------------------------------------
 *  ESTADO DO DISCO MONTADO
 * --------------------------------------------------------------------- */

static Disk *mountedDisk = NULL;	 // Disco montado (NULL = nenhum)
static unsigned char *bitmap = NULL; // Copia do bitmap na RAM

/* ---------------------------------------------------------------------
 *  TABELA DE DESCRITORES (compartilhada por arquivos e diretorios)
 *  O fd N devolvido ao usuario corresponde a fds[N-1] (fds comecam em 1).
 *  Por ser global, a tabela comeca zerada: todas as linhas livres.
 * --------------------------------------------------------------------- */

typedef struct
{
	int inUse;			  // 1 = linha em uso, 0 = livre
	Disk *disk;			  // Disco do arquivo
	unsigned int inumber; // Numero do i-node do arquivo/diretorio
	Inode *inode;		  // I-node carregado na memoria (opcional)
	unsigned int cursor;  // Posicao atual (bytes, ou entrada no diretorio)
	int type;			  // FILETYPE_REGULAR ou FILETYPE_DIR (vfs.h)
} FileDescriptor;

static FileDescriptor fds[MAX_FDS];

// Grava o superbloco s no setor 0 do disco d, via ul2char.
static int superblockSave(Disk *d, SuperBlock *s)
{
	unsigned char sector[DISK_SECTORDATASIZE]; // rascunho do setor 0
	unsigned int f[SB_NUM_FIELDS] = {s->magic, s->blockSize,
									 s->sectorsPerBlock, s->numInodes, s->bitmapBeginSector,
									 s->dataBeginSector, s->numDataBlocks};
	memset(sector, 0, DISK_SECTORDATASIZE);
	for (int a = 0; a < SB_NUM_FIELDS; a++)
		ul2char(f[a], &sector[a * sizeof(unsigned int)]);
	return diskWriteSector(d, SUPERBLOCK_SECTOR, sector);
}

// Le o setor 0 do disco d e preenche s, via char2ul.
static int superblockLoad(Disk *d, SuperBlock *s)
{
	unsigned char sector[DISK_SECTORDATASIZE];
	unsigned int f[SB_NUM_FIELDS];
	if (diskReadSector(d, SUPERBLOCK_SECTOR, sector) < 0)
		return -1;
	for (int a = 0; a < SB_NUM_FIELDS; a++)
		char2ul(&sector[a * sizeof(unsigned int)], &f[a]);
	s->magic = f[0];
	s->blockSize = f[1];
	s->sectorsPerBlock = f[2];
	s->numInodes = f[3];
	s->bitmapBeginSector = f[4];
	s->dataBeginSector = f[5];
	s->numDataBlocks = f[6];
	return 0;
}

// Grava um setor inteiro com zeros.
static int zeroSector(Disk *d, unsigned long addr)
{
	unsigned char sector[DISK_SECTORDATASIZE];
	memset(sector, 0, DISK_SECTORDATASIZE);
	return diskWriteSector(d, addr, sector);
}

// Funcao para verificacao se o sistema de arquivos esta ocioso, ou seja,
// se nao ha quisquer descritores de arquivos em uso atualmente. Retorna
// um positivo se ocioso ou, caso contrario, 0.
int myFSIsIdle(Disk *d)
{
	for (int a = 0; a < MAX_FDS; a++)
		if (fds[a].inUse && fds[a].disk == d)
			return 0; // algo aberto nesse disco: ocupado
	return 1;		  // nada aberto: ocioso
}

/* ---------------------------------------------------------------------
 *  FERRAMENTAS DE BLOCOS E I-NODES
 *  Endereco de bloco = numero do seu primeiro setor (sempre > 0).
 *  Indice de bloco   = posicao do bloco no bitmap (0..numDataBlocks-1).
 * --------------------------------------------------------------------- */

#define MYFS_ROOT_INODE 1							   // I-node reservado ao diretorio raiz
#define MYFS_BLOCKS_PER_INODE 4						   // Proporcao: 1 i-node para cada 4 blocos
#define MYFS_BITS_PER_SECTOR (DISK_SECTORDATASIZE * 8) // bits de bitmap/setor

static unsigned int blockIndexToAddr(unsigned int index)
{
	return sb.dataBeginSector + index * sb.sectorsPerBlock;
}

static int blockAddrToIndex(unsigned int addr)
{
	if (addr < sb.dataBeginSector)
		return -1; // antes da area de dados
	if ((addr - sb.dataBeginSector) % sb.sectorsPerBlock != 0)
		return -1; // meio de um bloco
	unsigned int index = (addr - sb.dataBeginSector) / sb.sectorsPerBlock;
	if (index >= sb.numDataBlocks)
		return -1; // depois do fim do disco
	return (int)index;
}

static int bitmapSaveSectorOf(unsigned int index)
{
	unsigned int s = index / MYFS_BITS_PER_SECTOR; // qual setor do bitmap
	return diskWriteSector(mountedDisk, sb.bitmapBeginSector + s,
						   &bitmap[s * DISK_SECTORDATASIZE]);
}

static unsigned int allocBlock(void)
{
	if (!mountedDisk)
		return 0;
	for (unsigned int i = 0; i < sb.numDataBlocks; i++)
	{
		if (!(bitmap[i / 8] & (1 << (i % 8))))
		{
			bitmap[i / 8] |= (1 << (i % 8));
			if (bitmapSaveSectorOf(i) < 0)
			{
				bitmap[i / 8] &= ~(1 << (i % 8)); // se falhar desfaz
				return 0;
			}
			return blockIndexToAddr(i);
		}
	}
	return 0;
}

static int freeBlock(unsigned int addr)
{
	int i = blockAddrToIndex(addr);
	if (!mountedDisk || i < 0)
		return -1;
	bitmap[i / 8] &= ~(1 << (i % 8));
	return bitmapSaveSectorOf(i);
}

// Le o bloco de endereco addr inteiro (sb.blockSize bytes) para buf.
static int readBlock(unsigned int addr, unsigned char *buf)
{
	if (!mountedDisk || blockAddrToIndex(addr) < 0)
		return -1;
	for (unsigned int s = 0; s < sb.sectorsPerBlock; s++)
		if (diskReadSector(mountedDisk, addr + s,
						   &buf[s * DISK_SECTORDATASIZE]) < 0)
			return -1;
	return 0;
}

// Grava o bloco de endereco addr inteiro (sb.blockSize bytes) a partir
// de buf.
static int writeBlock(unsigned int addr, unsigned char *buf)
{
	if (!mountedDisk || blockAddrToIndex(addr) < 0)
		return -1;
	for (unsigned int s = 0; s < sb.sectorsPerBlock; s++)
		if (diskWriteSector(mountedDisk, addr + s,
							&buf[s * DISK_SECTORDATASIZE]) < 0)
			return -1;
	return 0;
}

// Procura um i-node livre SOMENTE dentro da area de i-nodes
static unsigned int findFreeInode(void)
{
	if (!mountedDisk)
		return 0;
	for (unsigned int n = MYFS_ROOT_INODE + 1; n <= sb.numInodes; n++)
	{
		Inode *i = inodeLoad(n, mountedDisk);
		if (!i)
			return 0;
		unsigned int first = inodeGetBlockAddr(i, 0); // bloco 0: sem risco do erro 2
		free(i);
		if (first == 0)
			return n;
	}
	return 0;
}

// Funcao para formatacao de um disco com o novo sistema de arquivos
// com tamanho de blocos igual a blockSize. Retorna o numero total de
// blocos disponiveis no disco, se formatado com sucesso. Caso contrario,
// retorna -1.
int myFSFormat(Disk *d, unsigned int blockSize)
{
	SuperBlock s;
	unsigned char sector[DISK_SECTORDATASIZE];
	unsigned long numSectors;
	unsigned int inodesPerSector, inodeSectors, bitmapSectors;
	unsigned int estimatedBlocks, remaining;

	if (!d || d == mountedDisk || blockSize == 0 ||
		blockSize % DISK_SECTORDATASIZE != 0)
		return -1;

	numSectors = diskGetNumSectors(d);
	inodesPerSector = inodeNumInodesPerSector();
	if (numSectors <= inodeAreaBeginSector())
		return -1;

	if (zeroSector(d, SUPERBLOCK_SECTOR) < 0)
		return -1;

	s.magic = MYFS_MAGIC;
	s.blockSize = blockSize;
	s.sectorsPerBlock = blockSize / DISK_SECTORDATASIZE;

	// Area de i-nodes: 1 i-node para cada MYFS_BLOCKS_PER_INODE blocos
	//(folga para i-nodes de extensao), arredondada para setores inteiros
	estimatedBlocks = (numSectors - inodeAreaBeginSector()) / s.sectorsPerBlock;
	s.numInodes = estimatedBlocks / MYFS_BLOCKS_PER_INODE;
	if (s.numInodes < inodesPerSector)
		s.numInodes = inodesPerSector;
	inodeSectors = (s.numInodes + inodesPerSector - 1) / inodesPerSector;
	s.numInodes = inodeSectors * inodesPerSector;

	// Bitmap logo depois da area de i-nodes
	s.bitmapBeginSector = inodeAreaBeginSector() + inodeSectors;
	if (numSectors <= s.bitmapBeginSector)
		return -1;

	// Tamanho do bitmap: 1 bit por bloco, arredondado para cima
	remaining = numSectors - s.bitmapBeginSector;
	bitmapSectors = (remaining / s.sectorsPerBlock + MYFS_BITS_PER_SECTOR - 1) / MYFS_BITS_PER_SECTOR;
	if (bitmapSectors == 0)
		bitmapSectors = 1;
	if (remaining <= bitmapSectors)
		return -1;

	// Area de dados: todo o restante do disco
	s.dataBeginSector = s.bitmapBeginSector + bitmapSectors;
	s.numDataBlocks = (remaining - bitmapSectors) / s.sectorsPerBlock;
	if (s.numDataBlocks < 1)
		return -1;

	// setor reservado e area de i-nodes zerados
	if (zeroSector(d, 1) < 0)
		return -1;
	for (unsigned int a = 0; a < inodeSectors; a++)
		if (zeroSector(d, inodeAreaBeginSector() + a) < 0)
			return -1;

	// Inicializa os i-nodes 2..numInodes no disco para que inodeFindFreeInode
	// (usado por inodeAddBlock ao criar extensoes > 8 blocos) leia number != 0.
	for (unsigned int n = MYFS_ROOT_INODE + 1; n <= s.numInodes; n++)
	{
		Inode *empty = inodeCreate(n, d);
		if (!empty)
			return -1;
		free(empty);
	}

	// bitmap todo livre, exceto o bloco 0 (diretorio raiz)
	for (unsigned int a = 0; a < bitmapSectors; a++)
	{
		memset(sector, 0, DISK_SECTORDATASIZE);
		if (a == 0)
			sector[0] = 0x01;
		if (diskWriteSector(d, s.bitmapBeginSector + a, sector) < 0)
			return -1;
	}

	// bloco 0 zerado = diretorio raiz sem entradas
	for (unsigned int a = 0; a < s.sectorsPerBlock; a++)
		if (zeroSector(d, s.dataBeginSector + a) < 0)
			return -1;

	// diretorio raiz no i-node 1, ja com o bloco 0.
	Inode *root = inodeCreate(MYFS_ROOT_INODE, d);
	if (!root)
		return -1;
	inodeSetFileType(root, FILETYPE_DIR);
	inodeSetFileSize(root, 0);
	inodeSetOwner(root, 0);
	inodeSetGroupOwner(root, 0);
	inodeSetPermission(root, 0755);
	inodeSetRefCount(root, 1);
	if (inodeAddBlock(root, s.dataBeginSector) < 0)
	{ // tambem salva
		free(root);
		return -1;
	}
	free(root);

	// superbloco
	if (superblockSave(d, &s) < 0)
		return -1;

	return (int)s.numDataBlocks;
}

// Funcao para montagem/desmontagem do sistema de arquivos, se possível.
// Na montagem (x=1) e' a chance de se fazer inicializacoes, como carregar
// o superbloco na memoria. Na desmontagem (x=0), quaisquer dados pendentes
// de gravacao devem ser persistidos no disco. Retorna um positivo se a
// montagem ou desmontagem foi bem sucedida ou, caso contrario, 0.
int myFSxMount(Disk *d, int x)
{
	if (!d)
		return 0;

	// Montagem
	if (x == 1)
	{
		SuperBlock s;
		unsigned int bitmapSectors;
		if (mountedDisk)
			return 0; // ja ha disco montado
		if (superblockLoad(d, &s) < 0)
			return 0; // le a ficha tecnica
		if (s.magic != MYFS_MAGIC)
			return 0; // nao e' myFS

		// Traz o bitmap para a memoria
		bitmapSectors = s.dataBeginSector - s.bitmapBeginSector;
		unsigned char *bm = malloc(bitmapSectors * DISK_SECTORDATASIZE);
		if (!bm)
			return 0;
		for (unsigned int a = 0; a < bitmapSectors; a++)
			if (diskReadSector(d, s.bitmapBeginSector + a,
							   &bm[a * DISK_SECTORDATASIZE]) < 0)
			{
				free(bm);
				return 0;
			}

		sb = s;
		bitmap = bm;
		mountedDisk = d;
		return 1;
	}

	// Desmontagem
	if (x == 0)
	{
		unsigned int bitmapSectors;
		if (d != mountedDisk)
			return 0; // esse disco nao esta montado
		if (!myFSIsIdle(d))
			return 0; // ainda ha arquivos abertos

		// Grava o bitmap da memoria de volta no disco
		bitmapSectors = sb.dataBeginSector - sb.bitmapBeginSector;
		for (unsigned int a = 0; a < bitmapSectors; a++)
			if (diskWriteSector(d, sb.bitmapBeginSector + a,
								&bitmap[a * DISK_SECTORDATASIZE]) < 0)
				return 0;

		// Libera a memoria e "esquece" o disco
		free(bitmap);
		bitmap = NULL;
		mountedDisk = NULL;
		return 1;
	}

	return 0; // x diferente de 0 e 1
}

// Tamanho de uma entrada no diretorio raiz: inumber (4 bytes) + nome (256 bytes)
#define DIR_ENTRY_NAME_SIZE (MAX_FILENAME_LENGTH + 1)
#define DIR_ENTRY_SIZE (sizeof(unsigned int) + DIR_ENTRY_NAME_SIZE)

static unsigned int getBlockAddrSafe(Inode *inode, Disk *d, unsigned int blockIdx);
static int dirReadEntry(Inode *root, Disk *d, unsigned int offset, unsigned int *inum, char *filename);
static int dirWriteEntry(Inode *root, Disk *d, unsigned int offset, unsigned int inumber, const char *filename);

// Extrai e valida o nome do arquivo em path (apenas diretorio raiz).
// Retorna 0 em sucesso ou -1 se invalido.
static int extractRootFilename(const char *path, char *outName)
{
	if (!path)
		return -1;
	if (path[0] == '/')
		path++;
	if (path[0] == '\0')
		return -1;
	if (strchr(path, '/') != NULL)
		return -1;
	size_t len = strlen(path);
	if (len == 0 || len > MAX_FILENAME_LENGTH)
		return -1;
	memset(outName, 0, DIR_ENTRY_NAME_SIZE);
	memcpy(outName, path, len);
	return 0;
}

// Procura um arquivo pelo nome no diretorio raiz (formato continuo de 260B).
// Retorna o numero do i-node se encontrado, ou 0 caso contrario.
static unsigned int findInRootDir(Inode *root, Disk *d, const char *name)
{
	unsigned int rootSize = inodeGetFileSize(root);
	for (unsigned int offset = 0; offset + DIR_ENTRY_SIZE <= rootSize;
		 offset += DIR_ENTRY_SIZE)
	{
		unsigned int entryInum = 0;
		char entryName[DIR_ENTRY_NAME_SIZE];
		if (dirReadEntry(root, d, offset, &entryInum, entryName) < 0)
			break;
		if (entryInum != 0 && strcmp(entryName, name) == 0)
			return entryInum;
	}
	return 0;
}

// Adiciona uma entrada (name -> inum) no diretorio raiz, reaproveitando o
// primeiro buraco (inumber == 0) ou anexando ao fim, rejeitando duplicatas.
// Retorna 0 em sucesso ou -1 caso contrario.
static int addToRootDir(Inode *root, Disk *d, const char *name, unsigned int inum)
{
	unsigned int fileSize = inodeGetFileSize(root);
	unsigned int targetOffset = fileSize;
	int foundFree = 0;

	for (unsigned int offset = 0; offset + DIR_ENTRY_SIZE <= fileSize;
		 offset += DIR_ENTRY_SIZE)
	{
		unsigned int foundInum = 0;
		char foundName[DIR_ENTRY_NAME_SIZE];
		if (dirReadEntry(root, d, offset, &foundInum, foundName) < 0)
			return -1;
		if (foundInum == 0)
		{
			if (!foundFree)
			{
				foundFree = 1;
				targetOffset = offset;
			}
		}
		else if (strcmp(foundName, name) == 0)
		{
			return -1;
		}
	}

	if (dirWriteEntry(root, d, targetOffset, inum, name) < 0)
		return -1;

	if (!foundFree)
	{
		inodeSetFileSize(root, fileSize + DIR_ENTRY_SIZE);
		if (inodeSave(root) < 0)
			return -1;
	}
	return 0;
}

// Funcao para abertura de um arquivo, a partir do caminho especificado
// em path, no disco montado especificado em d, no modo Read/Write,
// criando o arquivo se nao existir. Retorna um descritor de arquivo,
// em caso de sucesso. Retorna -1, caso contrario.
int myFSOpen(Disk *d, const char *path)
{
	if (!d || d != mountedDisk || sb.blockSize == 0)
		return -1;

	char name[DIR_ENTRY_NAME_SIZE];
	if (extractRootFilename(path, name) < 0)
		return -1;

	int freeIdx = -1;
	for (int a = 0; a < MAX_FDS; a++)
	{
		if (!fds[a].inUse)
		{
			freeIdx = a;
			break;
		}
	}
	if (freeIdx < 0)
		return -1;

	Inode *root = inodeLoad(MYFS_ROOT_INODE, d);
	if (!root)
		return -1;

	unsigned int targetInum = findInRootDir(root, d, name);
	Inode *fileInode = NULL;

	if (targetInum != 0)
	{
		fileInode = inodeLoad(targetInum, d);
		if (!fileInode || inodeGetFileType(fileInode) != FILETYPE_REGULAR)
		{
			if (fileInode)
				free(fileInode);
			free(root);
			return -1;
		}
	}
	else
	{
		targetInum = findFreeInode();
		if (targetInum == 0)
		{
			free(root);
			return -1;
		}

		unsigned int firstBlock = allocBlock();
		if (firstBlock == 0)
		{
			free(root);
			return -1;
		}

		fileInode = inodeCreate(targetInum, d);
		if (!fileInode)
		{
			freeBlock(firstBlock);
			free(root);
			return -1;
		}

		inodeSetFileType(fileInode, FILETYPE_REGULAR);
		inodeSetFileSize(fileInode, 0);
		inodeSetOwner(fileInode, 0);
		inodeSetGroupOwner(fileInode, 0);
		inodeSetPermission(fileInode, 0644);
		inodeSetRefCount(fileInode, 1);

		if (inodeAddBlock(fileInode, firstBlock) < 0)
		{
			inodeClear(fileInode);
			free(fileInode);
			freeBlock(firstBlock);
			free(root);
			return -1;
		}

		if (addToRootDir(root, d, name, targetInum) < 0)
		{
			inodeClear(fileInode);
			free(fileInode);
			freeBlock(firstBlock);
			free(root);
			return -1;
		}
	}

	free(root);

	fds[freeIdx].inUse = 1;
	fds[freeIdx].disk = d;
	fds[freeIdx].inumber = targetInum;
	fds[freeIdx].inode = fileInode;
	fds[freeIdx].cursor = 0;
	fds[freeIdx].type = FILETYPE_REGULAR;

	return freeIdx + 1;
}

static int validateFileFD(int fd)
{
	if (!mountedDisk || sb.blockSize == 0)
		return -1;
	if (fd < 1 || fd > MAX_FDS)
		return -1;
	FileDescriptor *entry = &fds[fd - 1];
	if (!entry->inUse || entry->disk != mountedDisk)
		return -1;
	if (entry->type != FILETYPE_REGULAR)
		return -1;
	return fd - 1;
}

static Inode *loadFDInode(FileDescriptor *entry, int *owned)
{
	if (entry->inode != NULL)
	{
		unsigned int inum = entry->inumber ? entry->inumber : inodeGetNumber(entry->inode);
		Inode *fresh = inodeLoad(inum, entry->disk);
		if (fresh != NULL)
		{
			free(entry->inode);
			entry->inode = fresh;
		}
		*owned = 0;
		return entry->inode;
	}
	*owned = 1;
	return inodeLoad(entry->inumber, entry->disk);
}

static unsigned int getBlockAddrSafe(Inode *inode, Disk *d, unsigned int blockIdx)
{
	unsigned int directBlocks = inodeNumBlockAddresses();
	if (blockIdx < directBlocks)
	{
		return inodeGetBlockAddr(inode, blockIdx);
	}

	unsigned int inodeInts = DISK_SECTORDATASIZE / (inodeNumInodesPerSector() * sizeof(unsigned int));
	unsigned int extBlocks = inodeInts - 2;
	unsigned int extNum = 1 + (blockIdx - directBlocks) / extBlocks;

	unsigned int nextNum = inodeGetNextNumber(inode);
	for (unsigned int h = 1; h < extNum && nextNum != 0; h++)
	{
		Inode *ext = inodeLoad(nextNum, d);
		if (!ext)
			return 0;
		nextNum = inodeGetNextNumber(ext);
		free(ext);
	}
	if (nextNum == 0)
		return 0;

	return inodeGetBlockAddr(inode, blockIdx);
}

// Verifica se o proximo inodeAddBlock, num i-node que ja tem numBlocks
// blocos, conseguira criar uma extensao sem sair da area de i-nodes.
// O inodeAddBlock (inode.c) cria a extensao com inodeFindFreeInode, que
// procura a partir do ultimo i-node da cadeia e NAO para no fim da area:
// sem i-node livre la', ele pegaria um numero invalido no bitmap/dados.
// Retorna 1 se pode adicionar o bloco ou 0 se deve ser tratado como cheio.
static int extensionAvailable(Inode *inode, unsigned int numBlocks)
{
	unsigned int directBlocks = inodeNumBlockAddresses();
	unsigned int inodeInts = DISK_SECTORDATASIZE / (inodeNumInodesPerSector() * sizeof(unsigned int));
	unsigned int extBlocks = inodeInts - 2;

	// So' precisa de extensao nova com 8, 8+14, 8+28... blocos
	if (numBlocks < directBlocks || (numBlocks - directBlocks) % extBlocks != 0)
		return 1;

	// Ultimo i-node da cadeia: e' dele que a busca do inode.c parte
	unsigned int last = inodeGetNumber(inode);
	unsigned int nextNum = inodeGetNextNumber(inode);
	while (nextNum != 0)
	{
		Inode *ext = inodeLoad(nextNum, mountedDisk);
		if (!ext)
			return 0;
		last = nextNum;
		nextNum = inodeGetNextNumber(ext);
		free(ext);
	}

	// Existe i-node livre entre o ultimo da cadeia e o fim da area?
	for (unsigned int n = last; n <= sb.numInodes; n++)
	{
		Inode *i = inodeLoad(n, mountedDisk);
		if (!i)
			return 0;
		unsigned int first = inodeGetBlockAddr(i, 0);
		free(i);
		if (first == 0)
			return 1;
	}
	return 0;
}

// Funcao para a leitura de um arquivo, a partir de um descritor de arquivo
// existente. Os dados devem ser lidos a partir da posicao atual do cursor
// e copiados para buf. Terao tamanho maximo de nbytes. Ao fim, o cursor
// deve ter posicao atualizada para que a proxima operacao ocorra a partir
// do próximo byte apos o ultimo lido. Retorna o numero de bytes
// efetivamente lidos em caso de sucesso ou -1, caso contrario.
int myFSRead(int fd, char *buf, unsigned int nbytes)
{
	int idx = validateFileFD(fd);
	if (idx < 0 || !buf)
		return -1;

	FileDescriptor *entry = &fds[idx];
	int owned = 0;
	Inode *inode = loadFDInode(entry, &owned);
	if (!inode)
		return -1;

	unsigned int fileSize = inodeGetFileSize(inode);
	if (nbytes == 0 || entry->cursor >= fileSize)
	{
		if (owned)
			free(inode);
		return 0;
	}

	unsigned int remaining = fileSize - entry->cursor;
	unsigned int toRead = nbytes < remaining ? nbytes : remaining;

	unsigned char *blockBuf = malloc(sb.blockSize);
	if (!blockBuf)
	{
		if (owned)
			free(inode);
		return -1;
	}

	unsigned int totalRead = 0;
	int failed = 0;

	while (totalRead < toRead)
	{
		unsigned int blockIdx = entry->cursor / sb.blockSize;
		unsigned int blockOffset = entry->cursor % sb.blockSize;
		unsigned int spaceInBlock = sb.blockSize - blockOffset;
		unsigned int left = toRead - totalRead;
		unsigned int chunk = left < spaceInBlock ? left : spaceInBlock;

		unsigned int blockAddr = getBlockAddrSafe(inode, entry->disk, blockIdx);
		if (blockAddr == 0 || readBlock(blockAddr, blockBuf) < 0)
		{
			failed = 1;
			break;
		}

		memcpy(buf + totalRead, blockBuf + blockOffset, chunk);
		totalRead += chunk;
		entry->cursor += chunk;
	}

	free(blockBuf);
	if (owned)
		free(inode);

	if (failed && totalRead == 0)
		return -1;
	return (int)totalRead;
}

// Funcao para a escrita de um arquivo, a partir de um descritor de arquivo
// existente. Os dados de buf sao copiados para o disco a partir da posição
// atual do cursor e terao tamanho maximo de nbytes. Ao fim, o cursor deve
// ter posicao atualizada para que a proxima operacao ocorra a partir do
// proximo byte apos o ultimo escrito. Retorna o numero de bytes
// efetivamente escritos em caso de sucesso ou -1, caso contrario
int myFSWrite(int fd, const char *buf, unsigned int nbytes)
{
	int idx = validateFileFD(fd);
	if (idx < 0 || !buf)
		return -1;

	if (nbytes == 0)
		return 0;

	FileDescriptor *entry = &fds[idx];
	int owned = 0;
	Inode *inode = loadFDInode(entry, &owned);
	if (!inode)
		return -1;

	unsigned char *blockBuf = malloc(sb.blockSize);
	if (!blockBuf)
	{
		if (owned)
			free(inode);
		return -1;
	}

	unsigned int fileSize = inodeGetFileSize(inode);
	unsigned int totalWritten = 0;
	int failed = 0;

	while (totalWritten < nbytes)
	{
		unsigned int blockIdx = entry->cursor / sb.blockSize;
		unsigned int blockOffset = entry->cursor % sb.blockSize;
		unsigned int spaceInBlock = sb.blockSize - blockOffset;
		unsigned int left = nbytes - totalWritten;
		unsigned int chunk = left < spaceInBlock ? left : spaceInBlock;

		unsigned int blockAddr = getBlockAddrSafe(inode, entry->disk, blockIdx);
		int isNewBlock = 0;

		if (blockAddr == 0)
		{
			// Arquivo tem blockIdx blocos: confere se ha i-node para extensao
			if (!extensionAvailable(inode, blockIdx))
			{
				failed = 1;
				break;
			}
			blockAddr = allocBlock();
			if (blockAddr == 0)
			{
				failed = 1;
				break;
			}
			if (inodeAddBlock(inode, blockAddr) < 0)
			{
				freeBlock(blockAddr);
				failed = 1;
				break;
			}
			isNewBlock = 1;
		}

		if (blockOffset != 0 || chunk < sb.blockSize)
		{
			if (isNewBlock)
			{
				memset(blockBuf, 0, sb.blockSize);
			}
			else if (readBlock(blockAddr, blockBuf) < 0)
			{
				failed = 1;
				break;
			}
		}

		memcpy(blockBuf + blockOffset, buf + totalWritten, chunk);

		if (writeBlock(blockAddr, blockBuf) < 0)
		{
			failed = 1;
			break;
		}

		totalWritten += chunk;
		entry->cursor += chunk;
	}

	int saveErr = 0;
	if (entry->cursor > fileSize)
	{
		inodeSetFileSize(inode, entry->cursor);
		if (inodeSave(inode) < 0)
		{
			saveErr = 1;
		}
	}

	free(blockBuf);
	if (owned)
		free(inode);

	if (saveErr || (failed && totalWritten == 0))
		return -1;
	return (int)totalWritten;
}

// Funcao para fechar um arquivo, a partir de um descritor de arquivo
// existente. Retorna 0 caso bem sucedido, ou -1 caso contrario
int myFSClose(int fd)
{
	int idx = validateFileFD(fd);
	if (idx < 0)
		return -1;

	if (fds[idx].inode != NULL)
	{
		free(fds[idx].inode);
		fds[idx].inode = NULL;
	}
	fds[idx].inUse = 0;
	fds[idx].disk = NULL;
	fds[idx].inumber = 0;
	fds[idx].cursor = 0;
	fds[idx].type = 0;

	return 0;
}

// -------- Almeida ---------------

#define DIR_ENTRY_INODE_SIZE 4

static int dirReadEntry(Inode *root, Disk *d, unsigned int offset, unsigned int *inum, char *filename)
{

	unsigned char raw[DIR_ENTRY_SIZE];
	unsigned char *blockBuf = malloc(sb.blockSize);
	if (!blockBuf)
		return -1;

	unsigned int total = 0;
	while (total < DIR_ENTRY_SIZE)
	{
		unsigned int pos = offset + total;
		unsigned int blockIdx = pos / sb.blockSize;
		unsigned int blockOffset = pos % sb.blockSize;
		unsigned int spaceInBlock = sb.blockSize - blockOffset;
		unsigned int left = DIR_ENTRY_SIZE - total;
		unsigned int chunk = left < spaceInBlock ? left : spaceInBlock;

		unsigned int blockAddr = getBlockAddrSafe(root, d, blockIdx);
		if (blockAddr == 0 || readBlock(blockAddr, blockBuf) < 0)
		{
			free(blockBuf);
			return -1;
		}

		memcpy(raw + total, blockBuf + blockOffset, chunk);
		total += chunk;
	}

	free(blockBuf);

	char2ul(raw, inum);
	memcpy(filename, raw + DIR_ENTRY_INODE_SIZE, DIR_ENTRY_NAME_SIZE);
	filename[MAX_FILENAME_LENGTH] = '\0';
	return 0;
}

static int dirWriteEntry(Inode *root, Disk *d, unsigned int offset,
						 unsigned int inumber, const char *filename)
{
	unsigned char raw[DIR_ENTRY_SIZE];
	memset(raw, 0, DIR_ENTRY_SIZE);
	ul2char(inumber, raw);
	if (filename != NULL)
	{
		strncpy((char *)(raw + DIR_ENTRY_INODE_SIZE), filename, MAX_FILENAME_LENGTH);
	}

	unsigned char *blockBuf = malloc(sb.blockSize);
	if (!blockBuf)
		return -1;

	unsigned int total = 0;
	while (total < DIR_ENTRY_SIZE)
	{
		unsigned int pos = offset + total;
		unsigned int blockIdx = pos / sb.blockSize;
		unsigned int blockOffset = pos % sb.blockSize;
		unsigned int spaceInBlock = sb.blockSize - blockOffset;
		unsigned int left = DIR_ENTRY_SIZE - total;
		unsigned int chunk = left < spaceInBlock ? left : spaceInBlock;

		unsigned int blockAddr = getBlockAddrSafe(root, d, blockIdx);
		if (blockAddr == 0)
		{
			// Raiz tem blockIdx blocos: confere se ha i-node para extensao
			if (!extensionAvailable(root, blockIdx))
			{
				free(blockBuf);
				return -1;
			}
			blockAddr = allocBlock();
			if (blockAddr == 0)
			{
				free(blockBuf);
				return -1;
			}
			if (inodeAddBlock(root, blockAddr) < 0)
			{
				freeBlock(blockAddr);
				free(blockBuf);
				return -1;
			}
			memset(blockBuf, 0, sb.blockSize);
		}
		else if (readBlock(blockAddr, blockBuf) < 0)
		{
			free(blockBuf);
			return -1;
		}

		memcpy(blockBuf + blockOffset, raw + total, chunk);
		if (writeBlock(blockAddr, blockBuf) < 0)
		{
			free(blockBuf);
			return -1;
		}

		total += chunk;
	}

	free(blockBuf);
	return 0;
}

static int validateDirFD(int fd)
{
	if (mountedDisk == NULL || sb.blockSize == 0)
		return -1;
	if (fd < 1 || fd > MAX_FDS)
		return -1;
	FileDescriptor *entry = &fds[fd - 1];
	if (!entry->inUse || entry->disk != mountedDisk)
		return -1;
	if (entry->type != FILETYPE_DIR)
		return -1;
	return fd - 1;
}

static int isValidFilename(const char *filename)
{
	if (!filename)
		return 0;
	size_t len = strlen(filename);
	if (len == 0 || len > MAX_FILENAME_LENGTH)
		return 0;
	if (strchr(filename, '/') != NULL)
		return 0;
	return 1;
}

// Funcao para abertura de um diretorio, a partir do caminho
// especificado em path, no disco indicado por d, no modo Read/Write,
// criando o diretorio se nao existir. Retorna um descritor de arquivo,
// em caso de sucesso. Retorna -1, caso contrario.
int myFSOpenDir(Disk *d, const char *path)
{
	if (d == NULL || d != mountedDisk || path == NULL)
		return -1;
	if (strcmp(path, "/") != 0)
		return -1;

	for (int i = 0; i < MAX_FDS; i++)
	{
		if (!fds[i].inUse)
		{
			fds[i].inUse = 1;
			fds[i].disk = d;
			fds[i].inumber = MYFS_ROOT_INODE;
			fds[i].inode = NULL;
			fds[i].cursor = 0;
			fds[i].type = FILETYPE_DIR;
			return i + 1;
		}
	}

	return -1;
}

// Funcao para a leitura de um diretorio, identificado por um descritor
// de arquivo existente. Os dados lidos correspondem a uma entrada de
// diretorio na posicao atual do cursor no diretorio. O nome da entrada
// e' copiado para filename, como uma string terminada em \0 (max 255+1).
// O numero do inode correspondente 'a entrada e' copiado para inumber.
// Retorna 1 se uma entrada foi lida, 0 se fim de diretorio ou -1 caso
// mal sucedido
int myFSReadDir(int fd, char *filename, unsigned int *inumber)
{
	int idx = validateDirFD(fd);
	if (idx < 0 || !filename || !inumber)
		return -1;

	FileDescriptor *entry = &fds[idx];
	Inode *root = inodeLoad(MYFS_ROOT_INODE, entry->disk);
	if (!root)
		return -1;

	unsigned int fileSize = inodeGetFileSize(root);
	while (entry->cursor + DIR_ENTRY_SIZE <= fileSize)
	{
		unsigned int foundInum = 0;
		char foundName[DIR_ENTRY_NAME_SIZE];

		if (dirReadEntry(root, entry->disk, entry->cursor,
						 &foundInum, foundName) < 0)
		{
			free(root);
			return -1;
		}

		entry->cursor += DIR_ENTRY_SIZE;

		if (foundInum != 0)
		{
			strcpy(filename, foundName);
			*inumber = foundInum;
			free(root);
			return 1;
		}
	}

	// Fim do diretorio: volta o cursor ao inicio, para que a proxima
	// listagem no mesmo descritor mostre todas as entradas de novo
	entry->cursor = 0;
	free(root);
	return 0;
}

// Funcao para adicionar uma entrada a um diretorio, identificado por um
// descritor de arquivo existente. A nova entrada tera' o nome indicado
// por filename e apontara' para o numero de i-node indicado por inumber.
// Retorna 0 caso bem sucedido, ou -1 caso contrario.
int myFSLink(int fd, const char *filename, unsigned int inumber)
{
	int idx = validateDirFD(fd);
	if (idx < 0 || !isValidFilename(filename))
		return -1;
	if (inumber <= MYFS_ROOT_INODE || inumber > sb.numInodes)
		return -1;

	Disk *d = fds[idx].disk;
	Inode *root = inodeLoad(MYFS_ROOT_INODE, d);
	if (!root)
		return -1;

	Inode *target = inodeLoad(inumber, d);
	if (!target)
	{
		free(root);
		return -1;
	}

	// O i-node alvo precisa existir (ter bloco) e ser um arquivo regular;
	// senao o link apontaria para uma ficha livre, que seria reaproveitada
	// por outro arquivo
	if (inodeGetBlockAddr(target, 0) == 0 ||
		inodeGetFileType(target) != FILETYPE_REGULAR)
	{
		free(target);
		free(root);
		return -1;
	}

	if (addToRootDir(root, d, filename, inumber) < 0)
	{
		free(target);
		free(root);
		return -1;
	}

	inodeSetRefCount(target, inodeGetRefCount(target) + 1);
	if (inodeSave(target) < 0)
	{
		free(target);
		free(root);
		return -1;
	}

	free(target);
	free(root);
	return 0;
}

// Funcao para remover uma entrada existente em um diretorio,
// identificado por um descritor de arquivo existente. A entrada e'
// identificada pelo nome indicado em filename. Retorna 0 caso bem
// sucedido, ou -1 caso contrario.
int myFSUnlink(int fd, const char *filename)
{
	int idx = validateDirFD(fd);
	if (idx < 0 || !isValidFilename(filename))
		return -1;

	Disk *d = fds[idx].disk;
	Inode *root = inodeLoad(MYFS_ROOT_INODE, d);
	if (!root)
		return -1;

	unsigned int fileSize = inodeGetFileSize(root);
	unsigned int foundOffset = 0;
	unsigned int targetInum = 0;
	int found = 0;

	for (unsigned int offset = 0; offset + DIR_ENTRY_SIZE <= fileSize;
		 offset += DIR_ENTRY_SIZE)
	{
		unsigned int entryInum = 0;
		char entryName[DIR_ENTRY_NAME_SIZE];

		if (dirReadEntry(root, d, offset, &entryInum, entryName) < 0)
		{
			free(root);
			return -1;
		}

		if (entryInum != 0 && strcmp(entryName, filename) == 0)
		{
			found = 1;
			foundOffset = offset;
			targetInum = entryInum;
			break;
		}
	}

	if (!found)
	{
		free(root);
		return -1;
	}

	Inode *target = inodeLoad(targetInum, d);
	if (!target)
	{
		free(root);
		return -1;
	}

	// 0. Se este e' o ultimo nome do arquivo (o arquivo seria destruido),
	// recusa enquanto ele estiver aberto: o descritor continuaria apontando
	// para um i-node que pode ser reaproveitado por outro arquivo
	if (inodeGetRefCount(target) <= 1)
	{
		for (int a = 0; a < MAX_FDS; a++)
		{
			if (fds[a].inUse && fds[a].disk == d &&
				fds[a].type == FILETYPE_REGULAR && fds[a].inumber == targetInum)
			{
				free(target);
				free(root);
				return -1;
			}
		}
	}

	// 1. Remove a entrada do diretório raiz (zera inumber e nome)
	if (dirWriteEntry(root, d, foundOffset, 0, NULL) < 0)
	{
		free(target);
		free(root);
		return -1;
	}

	// 2. Atualiza refCount e decide se o arquivo sobrevive ou é destruído
	unsigned int refCount = inodeGetRefCount(target);
	if (refCount > 0)
		refCount--;

	if (refCount > 0)
	{
		inodeSetRefCount(target, refCount);
		if (inodeSave(target) < 0)
		{
			free(target);
			free(root);
			return -1;
		}
	}
	else
	{
		// Libera todos os blocos (diretos e extensões) no bitmap ANTES do inodeClear
		for (unsigned int b = 0;; b++)
		{
			unsigned int addr = getBlockAddrSafe(target, d, b);
			if (addr == 0)
				break;
			if (freeBlock(addr) < 0)
			{
				free(target);
				free(root);
				return -1;
			}
		}

		if (inodeClear(target) < 0)
		{
			free(target);
			free(root);
			return -1;
		}
	}

	free(target);
	free(root);
	return 0;
}

// Funcao para fechar um diretorio, identificado por um descritor de
// arquivo existente. Retorna 0 caso bem sucedido, ou -1 caso contrario.
int myFSCloseDir(int fd)
{
	int dirFD = validateDirFD(fd);
	if (dirFD < 0)
		return -1;

	if (fds[dirFD].inode != NULL)
		free(fds[dirFD].inode);

	fds[dirFD].inUse = 0;
	fds[dirFD].disk = NULL;
	fds[dirFD].inumber = 0;
	fds[dirFD].inode = NULL;
	fds[dirFD].cursor = 0;
	fds[dirFD].type = 0;

	return 0;
}

//-------------------------------

// Funcao para instalar seu sistema de arquivos no S.O., registrando-o junto
// ao virtual FS (vfs). Retorna um identificador unico (slot), caso
// o sistema de arquivos tenha sido registrado com sucesso.
// Caso contrario, retorna -1

#define MYFS_ID 1		 // ID que o usuario digita no menu do simulador
#define MYFS_NAME "myFS" // Nome exibido na listagem de sistemas de arquivos

static FSInfo myfsInfo;

int installMyFS(void)
{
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

	if (vfsRegisterFS(&myfsInfo) < 0)
		return -1;
	return MYFS_ID;
}
