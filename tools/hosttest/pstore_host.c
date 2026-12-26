/* Host power-cycle and fault-injection tests for the real block/pstore/fs code. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>

#define PICO_H
#define FS_MAXFILES 128
#define FS_NAMELEN 32
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef struct {
    char name[FS_NAMELEN];
    char *data;
    u32 size, cap;
    int used;
    u32 flags;
} file_t;
#define kmalloc malloc
#define kfree free
/* Host malloc is not task-owned. */
static void mem_disown(void *p) { (void)p; }
static void task_yield(void) {}
static void utoa(u32 v, char *b, int base) { (void)base; sprintf(b, "%u", v); }
void fs_init(void);
file_t *fs_find(const char *name);
file_t *fs_create(const char *name);
file_t *fs_at(int i);
int fs_write(const char *name, const char *data, u32 len);
int fs_delete(const char *name);

#include "../../kernel/block.c"
static void serial_write(const char *s) { (void)s; }
#include "../../kernel/pstore.c"
#include "../../kernel/fs.c"

#define DISK_SECTORS (PSTORE_LBA + PSTORE_TOTAL_SECTORS)
static u8 *disk;
static int fail_lba = -1;
static int corrupt_lba = -1;
static int sync_calls, fail_sync;
static int checks;

static void require(int cond, const char *what)
{
    checks++;
    if (!cond) { fprintf(stderr, "FAIL: %s\n", what); exit(1); }
    printf("  ok  %s\n", what);
}

static int mock_read(block_dev_t *d, u32 lba, u32 count, void *buffer)
{
    (void)d;
    if (lba > DISK_SECTORS || count > DISK_SECTORS - lba) return -1;
    memcpy(buffer, disk + (size_t)lba * 512, (size_t)count * 512);
    return 0;
}
static int mock_write(block_dev_t *d, u32 lba, u32 count, void *buffer)
{
    (void)d;
    if ((int)lba == fail_lba) return -1;
    if (lba > DISK_SECTORS || count > DISK_SECTORS - lba) return -1;
    memcpy(disk + (size_t)lba * 512, buffer, (size_t)count * 512);
    if ((int)lba == corrupt_lba) disk[(size_t)lba * 512 + 17] ^= 0x5a;
    return 0;
}
static int mock_sync(block_dev_t *d)
{ (void)d; sync_calls++; return fail_sync ? -1 : 0; }

static block_dev_t *mock_device(void)
{
    int id = block_register("mock-usb", 512, DISK_SECTORS, NULL, mock_read, mock_write, mock_sync);
    require(id == 0 && block_count() == 1, "mock block device registered");
    return block_at(0);
}

static void release_ramfs(void)
{
    for (int i = 0;; i++) {
        file_t *f = fs_at(i);
        if (!f) break;
        if (f->data && f->cap) free(f->data);
    }
    fs_init();
}

static void reboot(void)
{
    release_ramfs();
    pstore_init();
    require(pstore_available(), "persistent store remounts after reboot");
}

static void file_equals(const char *name, const u8 *data, u32 len, const char *what)
{
    file_t *f = fs_find(name);
    require(f && f->size == len && !memcmp(f->data, data, len) &&
            (f->flags & FS_FILE_PERSIST), what);
}

int main(void)
{
    disk = (u8 *)calloc((size_t)DISK_SECTORS, 512);
    if (!disk) return 2;
    fs_init();
    block_init();
    block_dev_t *d = mock_device();
    require(pstore_format(d) == 0, "explicit empty persistence format and read-back");
    pstore_init();
    require(pstore_available() && pstore_generation() == 1 && pstore_used_bytes() == 8,
            "empty archive mounts at generation 1");

    u8 app[8176];
    for (u32 i = 0; i < sizeof app; i++) app[i] = (u8)(i * 13 + 7);
    require(fs_write("TinyTown.pico", (const char *)app, sizeof app) == (int)sizeof app,
            "application write is committed and verified");
    require(pstore_generation() == 2, "first commit changes active generation");
    reboot();
    file_equals("TinyTown.pico", app, sizeof app, "installed application survives power cycle");

    const char save1[] = "city=first;money=1200;population=42";
    require(fs_write("TinyTown.sav", save1, sizeof save1) == (int)sizeof save1,
            "save file committed to USB");
    reboot();
    file_equals("TinyTown.sav", (const u8 *)save1, sizeof save1, "save file survives second power cycle");

    const char save2[] = "city=second;money=9000;population=999";
    require(fs_write("TinyTown.sav", save2, sizeof save2) == (int)sizeof save2,
            "existing save can be replaced atomically");
    reboot();
    file_equals("TinyTown.sav", (const u8 *)save2, sizeof save2, "replacement survives reboot");

    /* A flush error is not a successful write, even if every data-sector
     * write itself appeared to succeed.  No new header may become visible. */
    u32 before = pstore_generation();
    int sync_before = sync_calls;
    fail_sync = 1;
    require(fs_write("sync-fail.txt", "not durable", 11) == -3 && sync_calls > sync_before,
            "device cache-flush failure is reported to the caller");
    require(pstore_generation() == before, "flush failure does not advance active generation");
    fail_sync = 0;
    reboot();
    require(!fs_find("sync-fail.txt"), "flush-failed file is absent after power cycle");
    file_equals("TinyTown.sav", (const u8 *)save2, sizeof save2,
                "previous archive survives flush failure");

    /* New payload is accepted by the mock, but its header write fails.  The
     * caller must see an error and the previous slot must still win. */
    before = pstore_generation();
    int failed_header = 1 - active_slot;
    fail_lba = (int)slot_lba(failed_header);
    require(fs_write("bad.txt", "must not survive", 17) == -3,
            "failed slot-header write is reported to the caller");
    require(pstore_generation() == before, "failed commit does not advance active generation");
    fail_lba = -1;
    reboot();
    require(!fs_find("bad.txt"), "power loss before header preserves previous archive");
    file_equals("TinyTown.sav", (const u8 *)save2, sizeof save2, "old save survives header fault");

    /* A device can also accept sectors but return different bytes.  The
     * read-back CRC must reject that new slot even with a valid header. */
    failed_header = 1 - active_slot;
    corrupt_lba = (int)slot_lba(failed_header) + 1;
    require(fs_write("corrupt.txt", "bad device data", 15) == -3,
            "read-back detects corrupted payload despite valid header");
    corrupt_lba = -1;
    reboot();
    require(!fs_find("corrupt.txt"), "corrupt new slot falls back to authenticated older slot");

    const char good[] = "verified after failures";
    require(fs_write("good.txt", good, sizeof good) == (int)sizeof good,
            "a later verified commit succeeds after injected faults");
    reboot();
    file_equals("good.txt", (const u8 *)good, sizeof good, "post-fault commit survives reboot");

    require(fs_delete("TinyTown.pico") == 0, "delete is itself a persistent transaction");
    reboot();
    require(!fs_find("TinyTown.pico"), "deleted application stays deleted after reboot");
    file_equals("TinyTown.sav", (const u8 *)save2, sizeof save2, "unrelated files survive delete");

    /* More than 32 files is needed when each optional app can also have a
     * desktop marker and the user has ordinary saved documents. */
    for (int i=0;i<50;i++) {
        char name[32]; snprintf(name,sizeof name,"extra%02d.pico",i);
        require(fs_write(name,"test",4)==4,"expanded directory persistent write");
    }
    reboot();
    for (int i=0;i<50;i++) {
        char name[32]; snprintf(name,sizeof name,"extra%02d.pico",i);
        file_equals(name,(const u8*)"test",4,"expanded directory survives reboot");
    }
    printf("ALL PSTORE/BLOCK/FS HOST CHECKS PASSED (%d checks)\n", checks);
    release_ramfs();
    free(disk);
    return 0;
}
