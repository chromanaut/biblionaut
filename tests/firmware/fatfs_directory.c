// Tests the patched dir_clear() of FatFS (app/firmware/fatfs.patch).
// tools/check-fatfs.py extracts the function from a firmware build into
// dir_clear.inc. The simulated disk accepts only consecutive writes of zeros
// inside one cluster.
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned int UINT, LBA_t, DWORD, FRESULT;
typedef unsigned char BYTE;
enum { FR_OK = 0, FR_DISK_ERR = 1, RES_OK = 0, MALLOC_CAP_DMA = 1, MALLOC_CAP_INTERNAL = 2 };
enum { SectorBytes = 512, FirstSector = 2048, Cluster = 4, Drive = 3 };
#define SS(fs) SectorBytes
#define MIN(a, b) ((a) < (b) ? (a) : (b))

typedef struct {
  BYTE pdrv;
  UINT csize;
  LBA_t winsect;
  BYTE win[SectorBytes];
} FATFS;

static struct {
  UINT sectors;
  UINT batch;
  bool refuse;
  bool failSync;
  UINT failWrite;  // The number of the write that fails, from 1, or 0 for none.
  UINT syncs, allocations, writes, cleared;
  void* buffer;
} disk;

static void fail(const char* condition, int line) {
  fprintf(stderr,
          "dir_clear: %u sectors, refuse allocation %d, fail sync %d, fail write %u, issued %u writes\n"
          "Line %d failed: %s\n",
          disk.sectors, disk.refuse, disk.failSync, disk.failWrite, disk.writes, line, condition);
  exit(EXIT_FAILURE);
}

#define CHECK(condition) ((condition) ? (void)0 : fail(#condition, __LINE__))

static FRESULT sync_window(FATFS* fs) {
  CHECK(fs->win[0] == 0xff && disk.writes == 0);
  ++disk.syncs;
  return disk.failSync ? FR_DISK_ERR : FR_OK;
}

static LBA_t clst2sect(FATFS* fs, DWORD cluster) {
  CHECK(fs->pdrv == Drive && cluster == Cluster);
  return FirstSector;
}

static void* heap_caps_malloc(UINT bytes, int caps) {
  CHECK(caps == (MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
  CHECK(bytes == MIN(8U, disk.sectors) * SectorBytes);
  CHECK(disk.buffer == NULL);
  ++disk.allocations;
  if (disk.refuse) return NULL;
  disk.buffer = malloc(bytes);
  CHECK(disk.buffer != NULL);
  memset(disk.buffer, 0xff, bytes);
  return disk.buffer;
}

static void heap_caps_free(void* buffer) {
  CHECK(buffer != NULL && buffer == disk.buffer);
  free(buffer);
  disk.buffer = NULL;
}

static int disk_write(BYTE drive, const BYTE* data, LBA_t sector, UINT count) {
  CHECK(drive == Drive && disk.syncs == 1);
  CHECK(sector == FirstSector + disk.cleared);
  CHECK(count == disk.batch && count <= disk.sectors - disk.cleared);
  for (UINT i = 0; i < count * SectorBytes; ++i) CHECK(data[i] == 0);
  ++disk.writes;
  if (disk.writes == disk.failWrite) return 1;
  disk.cleared += count;
  return RES_OK;
}

#include "dir_clear.inc"

static void check_clear(UINT sectors, bool refuse, UINT failWrite, bool failSync) {
  memset(&disk, 0, sizeof disk);
  disk.sectors = sectors;
  disk.batch = refuse ? 1 : MIN(8U, sectors);
  disk.refuse = refuse;
  disk.failWrite = failWrite;
  disk.failSync = failSync;
  FATFS fs = {.pdrv = Drive, .csize = sectors};
  memset(fs.win, 0xff, sizeof fs.win);

  FRESULT result = dir_clear(&fs, Cluster);
  CHECK(result == (failSync || failWrite ? FR_DISK_ERR : FR_OK));
  CHECK(disk.syncs == 1 && disk.buffer == NULL);
  CHECK(disk.allocations == (!failSync && sectors > 1 ? 1U : 0U));
  if (failSync) {
    CHECK(disk.writes == 0);
    return;
  }
  CHECK(fs.winsect == FirstSector);
  for (UINT i = 0; i < SectorBytes; ++i) CHECK(fs.win[i] == 0);
  CHECK(disk.writes == (failWrite ? failWrite : sectors / disk.batch));
  CHECK(disk.cleared == (failWrite ? (failWrite - 1) * disk.batch : sectors));
}

int main(void) {
  check_clear(64, false, 0, true);
  unsigned cases = 1;
  for (UINT sectors = 1; sectors <= 128; sectors *= 2) {
    for (unsigned refuse = 0; refuse <= 1; ++refuse) {
      // The first round has no failure. Each later round fails another write.
      UINT writes = refuse ? sectors : (sectors + 7) / 8;
      for (UINT fail = 0; fail <= writes; ++fail) {
        check_clear(sectors, refuse, fail, false);
        ++cases;
      }
    }
  }
  printf("FatFS directory clearing passed %u cases.\n", cases);
  return 0;
}
