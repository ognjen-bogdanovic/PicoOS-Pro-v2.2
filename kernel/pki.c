/* pki.c -- validated PKI packages and atomic persistent installation. */
#include "pico.h"
#include "dstore.h"
#include "pstore.h"

#define PKI_MAX_FILES 8
#define PKI_HEADER 64u
#define PKI_ENTRY 48u

typedef struct {
    char name[32];
    u32 offset, size, crc, flags;
} pki_ent_t;

typedef struct {
    char name[FS_NAMELEN];
    char *data;
    u32 size, flags;
    u32 dlba, dsecs;            /* big-area file: only where it lives */
    int existed;
} pki_backup_t;

static struct {
    int active, stage;
    u32 index, percent, total;
    const u8 *data;
    u32 count;
    char package[FS_NAMELEN];   /* the downloaded package, dropped at commit */
    pki_ent_t ent[PKI_MAX_FILES];
    pki_info_t info;
    int transaction;
    int ram;                 /* 1: no USB storage, install lives in RAM for this session only */
    u32 backups;
    pki_backup_t backup[PKI_MAX_FILES + 1];
    int owner;          /* task that opened it; 0 = the kernel shell */
} session;
static char error[128];

static u32 pki_rd32(const u8 *p)
{ return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static u32 pki_crc32(const u8 *p, u32 n)
{
    u32 crc = 0xFFFFFFFFu;
    for (u32 i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc ^ 0xFFFFFFFFu;
}
static int fail(const char *s)
{
    serial_write("PKI: "); serial_write(s); serial_write("\n");
    strncpy(error, s, sizeof error - 1);
    error[sizeof error - 1] = 0;
    session.stage = -1;
    return -1;
}
static int name_ok(const char *s)
{
    int n = (int)strlen(s);
    if (!n || n >= 32 || strcmp(s, ".") == 0 || strcmp(s, "..") == 0) return 0;
    for (int i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 32 || c == '/' || c == '\\' || c == ':') return 0;
    }
    return 1;
}
/* the package itself may live in a folder, e.g. "Downloads/Game.pki" */
static int package_name_ok(const char *s)
{
    int n = (int)strlen(s);
    if (!n || n >= FS_NAMELEN || s[0] == '/' || s[n - 1] == '/') return 0;
    for (int i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 32 || c == '\\' || c == ':') return 0;
    }
    return 1;
}
static int has_suffix(const char *s, const char *suffix)
{
    int a = (int)strlen(s), b = (int)strlen(suffix);
    return a >= b && strcmp(s + a - b, suffix) == 0;
}

static void free_backups(void)
{
    for (u32 i = 0; i < session.backups; i++) {
        if (session.backup[i].data) kfree(session.backup[i].data);
        session.backup[i].data = NULL;
    }
    session.backups = 0;
}

/* Snapshot each old file before its first modification.  Package entries are
 * unique by offset/name validation in normal packages; repeated marker names
 * deliberately share one snapshot. */
static int backup_file(const char *name)
{
    for (u32 i = 0; i < session.backups; i++)
        if (!strcmp(session.backup[i].name, name)) return 1;
    if (session.backups >= PKI_MAX_FILES + 1) return 0;
    pki_backup_t *b = &session.backup[session.backups];
    memset(b, 0, sizeof *b);
    strncpy(b->name, name, sizeof b->name - 1);
    file_t *f = fs_find(name);
    if (f) {
        b->existed = 1; b->size = f->size; b->flags = f->flags;
        if (f->flags & FS_FILE_DISK) {
            /* the old run stays untouched until a commit drops it */
            b->dlba = f->dlba; b->dsecs = f->dsecs;
        } else {
            b->data = (char *)kmalloc(f->size + 1);
            if (!b->data) return 0;
            if (f->size) memcpy(b->data, f->data, f->size);
            b->data[f->size] = 0;
        }
    }
    session.backups++;
    return 1;
}

static void rollback_install(void)
{
    if (!session.transaction) return;
    /* New files are removed in reverse order, freeing their slots before an
     * older file may need to be recreated.  Old bytes are moved back directly
     * from the snapshots, so rollback does not depend on another large alloc. */
    for (u32 i = session.backups; i-- > 0; ) {
        pki_backup_t *b = &session.backup[i];
        file_t *f = fs_find(b->name);
        if (!b->existed) {
            if (f) fs_delete(b->name);       /* still deferred by the batch */
            continue;
        }
        if (!f) f = fs_create(b->name);
        if (!f) continue;                    /* no new slots remain in practice */
        if (f->data && f->cap) kfree(f->data);
        if (b->flags & FS_FILE_DISK) {
            f->data = NULL; f->cap = 0; f->size = b->size;
            f->dlba = b->dlba; f->dsecs = b->dsecs;
            f->flags = b->flags; f->used = 1;
            continue;
        }
        f->dlba = f->dsecs = 0;
        /* A backup becomes a live FS buffer after rollback and must outlive
         * the installer task that allocated it. */
        if (b->data) mem_disown(b->data);
        f->data = b->data;
        f->size = f->cap = b->size;
        if (b->data) f->cap = b->size + 1;  /* snapshot includes trailing NUL */
        f->flags = b->flags;
        f->used = 1;
        b->data = NULL;
    }
    pstore_batch_abort();
    session.transaction = 0;
}

static int install_fail(const char *s)
{
    rollback_install();
    return fail(s);
}

void pki_close(void)
{
    rollback_install();
    free_backups();
    memset(&session, 0, sizeof session);
    error[0] = 0;
}

int pki_open(const char *package, pki_info_t *out)
{
    /* an installer window closed with its X button never calls pki_close:
     * its task is gone, so the session is stale and gets rolled back here */
    if (session.active && session.owner && session.owner != task_self() && task_done(session.owner)) pki_close();
    if (session.active) return fail("Close the other installer before opening another package.");
    error[0] = 0;
    memset(&session, 0, sizeof session);
    if (!package || !package_name_ok(package)) return fail("Invalid package name.");
    u32 size = 0;
    const u8 *data = (const u8 *)fs_mapdata(package, &size);
    if (!data) return fail("The PKI package was not found.");
    if (size < PKI_HEADER || memcmp(data, "PKI1", 4)) return fail("This is not a PKI version 1 package.");
    if (pki_rd32(data + 4) != 1) return fail("Unsupported PKI package version.");
    u32 count = pki_rd32(data + 12);
    if (!count || count > PKI_MAX_FILES) return fail("The PKI package has an invalid file count.");
    u32 hs = PKI_HEADER + count * PKI_ENTRY;
    if (pki_rd32(data + 8) != hs || hs > size) return fail("The PKI directory is truncated.");
    u32 payload = pki_rd32(data + 16);
    if (payload != size - hs) return fail("The PKI payload size is invalid.");
    if (pki_rd32(data + 20) != pki_crc32(data + hs, payload)) return fail("The PKI payload CRC does not match.");

    u8 header[PKI_HEADER + PKI_MAX_FILES * PKI_ENTRY];
    memcpy(header, data, hs);
    memset(header + 28, 0, 4);
    if (pki_rd32(data + 28) != pki_crc32(header, hs)) return fail("The PKI header CRC does not match.");

    session.data = data;
    session.total = size;
    session.count = count;
    strncpy(session.package, package, sizeof session.package - 1);
    session.package[sizeof session.package - 1] = 0;
    memcpy(session.info.title, data + 32, 32);
    session.info.title[31] = 0;
    if (!session.info.title[0]) return fail("The package has no display name.");
    u32 expected = 0;
    int execs = 0;
    for (u32 i = 0; i < count; i++) {
        const u8 *p = data + PKI_HEADER + i * PKI_ENTRY;
        pki_ent_t *e = &session.ent[i];
        memcpy(e->name, p, 32); e->name[31] = 0;
        e->offset = pki_rd32(p + 32); e->size = pki_rd32(p + 36);
        e->crc = pki_rd32(p + 40); e->flags = pki_rd32(p + 44);
        if (!name_ok(e->name) || strcmp(e->name, package) == 0 || (e->flags & ~1u))
            return fail("The PKI directory contains an unsafe file entry.");
        for (u32 j = 0; j < i; j++)
            if (!strcmp(session.ent[j].name, e->name))
                return fail("The PKI directory contains a duplicate file name.");
        if (e->offset != expected || e->size > payload - expected)
            return fail("The PKI file offsets are invalid.");
        expected += e->size;
        const u8 *body = data + hs + e->offset;
        if (pki_crc32(body, e->size) != e->crc) return fail("A file inside the PKI package is corrupt.");
        if (e->flags & 1) {
            execs++;
            if (!has_suffix(e->name, ".pico") || e->size < 4 || memcmp(body, "PICO", 4))
                return fail("The package executable is not a valid PicoOS program.");
            strcpy(session.info.executable, e->name);
        }
        session.info.bytes += e->size;
    }
    if (expected != payload || execs != 1) return fail("A PKI package must contain exactly one executable.");
    session.info.files = count;
    session.active = 1;
    session.owner = task_self();
    session.stage = 0;
    session.percent = 0;
    if (out) *out = session.info;
    return 0;
}

int pki_info(pki_info_t *out)
{
    if (!session.active) return 0;
    session.owner = task_self();       /* the installer window takes it over */
    if (out) *out = session.info;
    return 1;
}

static void marker_name(const char *exec, char out[32])
{
    strcpy(out, exec);
    int n = (int)strlen(out);
    if (n >= 5 && strcmp(out + n - 5, ".pico") == 0) strcpy(out + n - 5, ".icon");
    else strncat(out, ".icon", 31 - strlen(out));
}

int pki_step(int desktop_icon, int *percent)
{
    if (!session.active) return fail("No PKI package is open.");
    session.owner = task_self();
    if (session.stage < 0) return -1;
    if (session.stage == 5) { if (percent) *percent = 100; return 0; }
    /* Without verified USB storage (booted from an ISO/CD, or no writable
     * stick) the app is installed in RAM for this session only: it works
     * until shutdown, and the installer says so. Same checks and rollback. */
    if (session.stage == 0) {
        session.ram = !pstore_available();
        if (!session.ram && pstore_batch_begin() < 0)
            return install_fail("The atomic USB installation transaction could not be started.");
        session.transaction = 1;
        session.stage = 1;
        session.index = 0;
        session.percent = 10;
    } else if (session.stage == 1) {
        pki_ent_t *e = &session.ent[session.index];
        u32 hs = PKI_HEADER + session.count * PKI_ENTRY;
        const char *body = (const char *)(session.data + hs + e->offset);
        if (!backup_file(e->name))
            return install_fail("There is not enough memory to protect the previous installation for rollback.");
        int w = fs_write(e->name, body, e->size);
        if (w != (int)e->size)
            return install_fail("An installed file could not be written. The previous installation was restored.");
        if ((e->flags & 1) && pico_check(e->name) != PICO_OK)
            return install_fail("The installed executable failed PicoOS validation. The previous installation was restored.");
        session.index++;
        session.percent = 10 + 70 * session.index / session.count;
        if (session.index == session.count) { session.stage = 2; session.index = 0; }
    } else if (session.stage == 2) {
        pki_ent_t *e = &session.ent[session.index];
        u32 size = 0;
        const u8 *body = (const u8 *)fs_mapdata(e->name, &size);
        if (!body || size != e->size || pki_crc32(body, size) != e->crc)
            return install_fail("Installed-file verification failed. The previous installation was restored.");
        session.index++;
        session.percent = 80 + 10 * session.index / session.count;
        if (session.index == session.count) session.stage = 3;
    } else if (session.stage == 3) {
        char marker[32];
        marker_name(session.info.executable, marker);
        if (!backup_file(marker))
            return install_fail("The desktop-icon setting could not be protected for rollback.");
        if (desktop_icon) {
            if (fs_write(marker, "PKI1\n", 5) != 5)
                return install_fail("The desktop-icon setting could not be written. The previous installation was restored.");
        } else if (fs_find(marker) && fs_delete(marker) != 0) {
            return install_fail("The old desktop-icon setting could not be removed. The previous installation was restored.");
        }
        session.percent = 95;
        session.stage = 4;
    } else if (session.stage == 4) {
        if (pico_check(session.info.executable) != PICO_OK)
            return install_fail("Final executable validation failed. The previous installation was restored.");
        /* The downloaded package has served its purpose: every entry is
         * written and verified, so drop it before the commit.  This halves
         * the durable space an install needs (a big DOOM/Quake package would
         * otherwise overflow the slot together with its own contents) and
         * frees the RAM holding it.  A failed commit below asks the user to
         * download again; nothing else in this stage reads package bytes. */
        if (session.package[0] && fs_find(session.package)) {
            char marker[32];
            marker_name(session.info.executable, marker);
            if (strcmp(marker, session.package) != 0) fs_delete(session.package);
        }
        /* Exactly one new slot becomes visible, after complete device sync and
         * read-back.  No earlier package file had its own durable commit. */
        if (!session.ram && pstore_batch_commit() < 0)
            return install_fail("Final USB verification failed. The previous installation was restored.");
        session.transaction = 0;
        free_backups();
        session.percent = 100;
        session.stage = 5;
    }
    if (percent) *percent = session.percent;
    return 0;
}

int pki_session_ram(void) { return session.ram; }

const char *pki_error(void) { return error; }
