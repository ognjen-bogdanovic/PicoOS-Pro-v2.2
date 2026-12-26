/* Compile the real block.c and usbmsc.c against a mock BOT/SCSI USB stick. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <stddef.h>
#define PICO_H
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32;
void task_yield(void) {}
#include "usb.h"
#include "block.h"
#include "../../kernel/block.c"
#include "../../kernel/usbmsc.c"

#define DISK_SECTORS 128
static u8 disk[DISK_SECTORS * 512];
static int phase, command, fail_status, short_data, bad_tag, bad_residue;
static int sync_unsupported, sync_commands, sense_commands;
static u32 active_tag;
static u8 active_cdb[16];
static int commands;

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
        phase = le32(b + 8) ? 1 : 2;       /* data, then CSW */
        commands++;
        return 31;
    }
    if (phase == 1 && command == 0x2A && !in) {  /* WRITE(10) data */
        u32 lba = be32(active_cdb + 2);
        u32 count = ((u32)active_cdb[7] << 8) | active_cdb[8];
        if (lba + count > DISK_SECTORS || len != count * 512) return -1;
        memcpy(disk + lba * 512, b, len);
        phase = 2;
        return (int)len;
    }
    if (phase == 1 && in) {
        if (command == 0x25) {                   /* READ CAPACITY(10) */
            if (len != 8) return -1;
            memset(b, 0, len);
            wrbe32(b, DISK_SECTORS - 1); wrbe32(b + 4, 512);
        } else if (command == 0x28) {            /* READ(10) */
            u32 lba = be32(active_cdb + 2);
            u32 count = ((u32)active_cdb[7] << 8) | active_cdb[8];
            if (lba + count > DISK_SECTORS || len != count * 512) return -1;
            memcpy(b, disk + lba * 512, len);
        } else if (command == 0x03) {            /* REQUEST SENSE */
            if (len != 18) return -1;
            memset(b, 0, len);
            b[0] = 0x70;
            if (sync_unsupported) { b[2] = 5; b[12] = 0x20; }
        } else return -1;
        phase = 2;
        if (short_data) { short_data = 0; return (int)len - 1; }
        return (int)len;
    }
    if (phase == 2 && in && len == 13) {
        memset(b, 0, len);
        wrle32(b, CSW_SIG);
        wrle32(b + 4, bad_tag ? active_tag + 1 : active_tag);
        wrle32(b + 8, bad_residue ? 1 : 0);
        b[12] = (u8)((command == 0x35 && sync_unsupported) ? 1 : fail_status);
        bad_tag = bad_residue = fail_status = 0;
        phase = 0;
        return 13;
    }
    return -1;
}

static void reset_mock(void)
{
    memset(disk, 0, sizeof disk);
    phase = command = fail_status = short_data = bad_tag = bad_residue = 0;
    sync_unsupported = sync_commands = sense_commands = 0;
    commands = 0;
    block_init();
}

int main(void)
{
    usb_hc_t hc; usb_dev_t ud;
    memset(&hc, 0, sizeof hc); memset(&ud, 0, sizeof ud);
    ud.hc = &hc;
    reset_mock();
    assert(usb_msc_attach(&ud, 0, 0x81, 2, 64, 64) < 0); /* no bulk callback */

    hc.bulk = mock_bulk;
    assert(usb_msc_attach(&ud, 0, 0x81, 2, 64, 64) == 0);
    assert(block_count() == 1);
    block_dev_t *d = block_at(0);
    assert(d && d->sector_size == 512 && d->sector_count == DISK_SECTORS);
    assert(strcmp(d->name, "usb0") == 0);

    u8 a[4096], b[4096];
    for (unsigned i = 0; i < sizeof a; i++) a[i] = (u8)(i * 37 + 11);
    assert(block_write(d, 7, 1, a) == 0);
    memset(b, 0, sizeof b);
    assert(block_read(d, 7, 1, b) == 0);
    assert(memcmp(a, b, 512) == 0);
    assert(block_write(d, 20, 4, a) == 0);
    memset(b, 0, sizeof b);
    assert(block_read(d, 20, 4, b) == 0);
    if (memcmp(a, b, 2048) != 0) {
        for (int i = 0; i < 2048; i++) if (a[i] != b[i]) {
            fprintf(stderr, "four-sector mismatch at %d: %u != %u\n", i, a[i], b[i]);
            break;
        }
        return 2;
    }
    assert(block_sync(d) == 0);
    assert(command == 0x35);             /* SYNCHRONIZE CACHE, not TEST UNIT READY */
    assert(block_sync_all() == 0 && command == 0x35);
    fail_status = 1;
    assert(block_sync(d) < 0 && command == 0x03); /* no-sense response is not an unsupported-cache waiver */
    fail_status = 1;
    assert(block_sync_all() < 0 && command == 0x03);
    assert(block_read(d, 127, 2, b) < 0);

    fail_status = 1;
    assert(block_read(d, 20, 1, b) < 0);
    bad_tag = 1;
    assert(block_read(d, 20, 1, b) < 0);
    bad_residue = 1;
    assert(block_read(d, 20, 1, b) < 0);
    short_data = 1;
    assert(block_read(d, 20, 1, b) < 0);
    /* The short-transfer path consumed its CSW, so recovery needs no reset. */
    assert(block_read(d, 20, 1, b) == 0);
    assert(memcmp(a, b, 512) == 0);

    usb_msc_detach(&ud);
    assert(block_count() == 0);
    assert(block_read(d, 0, 1, b) < 0);
    phase = 0;
    assert(usb_msc_attach(&ud, 0, 0x81, 2, 64, 64) == 0);
    assert(block_count() == 1);
    assert(block_read(block_at(0), 20, 1, b) == 0);
    assert(memcmp(a, b, 512) == 0);

    /* A completed CHECK CONDITION with ILLEGAL REQUEST / invalid command is
     * the one supported no-cache fallback.  It is learned once; later syncs
     * do not keep issuing a command the device has rejected. */
    sync_unsupported = 1;
    int sync_before = sync_commands, sense_before = sense_commands;
    assert(block_sync(block_at(0)) == 0);
    assert(sync_commands == sync_before + 1 && sense_commands == sense_before + 1);
    assert(block_sync(block_at(0)) == 0 && block_sync_all() == 0);
    assert(sync_commands == sync_before + 1 && sense_commands == sense_before + 1);
    usb_msc_detach(&ud);

    printf("USBMSC/BOT/SCSI HOST CHECKS PASSED (%d commands)\n", commands);
    return 0;
}
