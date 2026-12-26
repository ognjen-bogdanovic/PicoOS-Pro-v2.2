/* Full fs -> pstore -> block -> USB BOT test on a stick without SCSI sync. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#define PICO_H
#define FS_MAXFILES 32
#define FS_NAMELEN 32
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
typedef struct { char name[FS_NAMELEN]; char *data; u32 size, cap; int used; u32 flags; } file_t;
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
#include "usb.h"
#include "block.h"
#include "../../kernel/block.c"
#include "../../kernel/usbmsc.c"
static void serial_write(const char *s) { (void)s; }
#include "../../kernel/pstore.c"
#include "../../kernel/fs.c"

#define DISK_SECTORS (PSTORE_LBA + PSTORE_TOTAL_SECTORS)
static u8 *disk;
static int phase, command, sync_unsupported = 1;
static int sync_commands, sense_commands, write_commands, read_commands;
static u32 active_tag;
static u8 active_cdb[16];
static int checks;

static void require(int cond, const char *what)
{
    checks++;
    if (!cond) { fprintf(stderr, "FAIL: %s (command=%02x)\n", what, command); exit(1); }
    printf("  ok  %s\n", what);
}
static u32 le32(const u8 *p)
{ return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static u32 be32(const u8 *p)
{ return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static void wrle32(u8 *p, u32 v)
{ p[0]=(u8)v; p[1]=(u8)(v>>8); p[2]=(u8)(v>>16); p[3]=(u8)(v>>24); }
static void wrbe32(u8 *p, u32 v)
{ p[0]=(u8)(v>>24); p[1]=(u8)(v>>16); p[2]=(u8)(v>>8); p[3]=(u8)v; }

static int mock_bulk(usb_dev_t *ud, u8 epaddr, u16 mps, void *buffer,
                     u32 len, int in, int timeout)
{
    (void)ud; (void)epaddr; (void)mps; (void)timeout;
    u8 *b = buffer;
    if (!in && len == 31 && le32(b) == CBW_SIG) {
        active_tag = le32(b + 4);
        memcpy(active_cdb, b + 15, 16);
        command = active_cdb[0];
        if (command == 0x35) sync_commands++;
        if (command == 0x03) sense_commands++;
        if (command == 0x2A) write_commands++;
        if (command == 0x28) read_commands++;
        phase = le32(b + 8) ? 1 : 2;
        return 31;
    }
    if (phase == 1 && command == 0x2A && !in) {
        u32 lba = be32(active_cdb + 2);
        u32 count = ((u32)active_cdb[7] << 8) | active_cdb[8];
        if (lba + count > DISK_SECTORS || len != count * 512) return -1;
        memcpy(disk + (size_t)lba * 512, b, len);
        phase = 2; return (int)len;
    }
    if (phase == 1 && in) {
        if (command == 0x25) {
            if (len != 8) return -1;
            memset(b, 0, len);
            wrbe32(b, DISK_SECTORS - 1); wrbe32(b + 4, 512);
        } else if (command == 0x28) {
            u32 lba = be32(active_cdb + 2);
            u32 count = ((u32)active_cdb[7] << 8) | active_cdb[8];
            if (lba + count > DISK_SECTORS || len != count * 512) return -1;
            memcpy(b, disk + (size_t)lba * 512, len);
        } else if (command == 0x03) {
            if (len != 18) return -1;
            memset(b, 0, len); b[0] = 0x70;
            if (sync_unsupported) { b[2] = 5; b[12] = 0x20; }
        } else return -1;
        phase = 2; return (int)len;
    }
    if (phase == 2 && in && len == 13) {
        memset(b, 0, len);
        wrle32(b, CSW_SIG); wrle32(b + 4, active_tag);
        b[12] = (command == 0x35 && sync_unsupported) ? 1 : 0;
        phase = 0; return 13;
    }
    return -1;
}

static void release_ramfs(void)
{
    for (int i = 0;; i++) {
        file_t *f = fs_at(i); if (!f) break;
        if (f->data && f->cap) free(f->data);
    }
    fs_init();
}
static void reboot(void)
{
    release_ramfs(); pstore_init();
    require(pstore_available(), "USB persistence remounts after power cycle");
}
static void file_equals(const char *name, const void *data, u32 len, const char *what)
{
    file_t *f = fs_find(name);
    require(f && f->size == len && !memcmp(f->data, data, len) &&
            (f->flags & FS_FILE_PERSIST), what);
}

int main(void)
{
    disk = (u8 *)calloc((size_t)DISK_SECTORS, 512);
    if (!disk) return 2;
    fs_init(); block_init();
    usb_hc_t hc; usb_dev_t ud;
    memset(&hc, 0, sizeof hc); memset(&ud, 0, sizeof ud);
    hc.bulk = mock_bulk; ud.hc = &hc;
    require(usb_msc_attach(&ud, 0, 0x81, 2, 64, 64) == 0, "mock no-sync USB stick attached");
    block_dev_t *d = block_at(0);
    require(pstore_format(d) == 0, "empty archive formatted through rejected sync + read-back");
    require(sync_commands == 1 && sense_commands == 1, "unsupported cache command learned with REQUEST SENSE");
    pstore_init();
    require(pstore_available() && pstore_generation() == 1, "fresh archive mounted");

    const char wall[] = "WALLPAPER 1\ntheme=11\n";
    require(fs_write("wallpaper.cfg", wall, sizeof wall - 1) == (int)(sizeof wall - 1),
            "wallpaper commit succeeds without a cache command");
    u8 app[70003], icon[4099];
    for (u32 i = 0; i < sizeof app; i++) app[i] = (u8)(i * 29 + 3);
    for (u32 i = 0; i < sizeof icon; i++) icon[i] = (u8)(i * 17 + 9);
    const char *long_name = "TinyTown-Deluxe-Edition.pico";
    require(fs_write(long_name, (const char *)app, sizeof app) == (int)sizeof app,
            "large long-name application committed through USB BOT");
    require(fs_write("TinyTown-Deluxe-Edition.icon", "PKI1", 4) == 4,
            "desktop icon marker committed");
    require(fs_write("TinyTown-Deluxe-Edition.dat", (const char *)icon, sizeof icon) == (int)sizeof icon,
            "application data committed");
    require(sync_commands == 1 && sense_commands == 1,
            "later commits do not repeat a known unsupported command");

    reboot();
    file_equals("wallpaper.cfg", wall, sizeof wall - 1, "wallpaper survives power cycle");
    file_equals(long_name, app, sizeof app, "complete long-name executable survives power cycle");
    file_equals("TinyTown-Deluxe-Edition.icon", "PKI1", 4, "desktop shortcut survives power cycle");
    file_equals("TinyTown-Deluxe-Edition.dat", icon, sizeof icon, "application data survives power cycle");
    require(write_commands > 0 && read_commands > 0, "test used real READ/WRITE(10) commands and read-back");

    printf("ALL USB/PSTORE/FS NO-SYNC HOST CHECKS PASSED (%d checks)\n", checks);
    release_ramfs(); free(disk); return 0;
}
