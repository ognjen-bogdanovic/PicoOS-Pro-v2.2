#include "pico.h"
#include "pstore.h"
#include "dstore.h"

/* A RAM filesystem.
 *
 * Files normally live in kmalloc'd buffers that grow when needed. A file can
 * also be *mounted in place*: the four programs that ship with PicoOS are
 * already sitting in the kernel image as const arrays, so the filesystem
 * just points at them instead of spending 7 KB of heap on a second copy.
 * Those entries have cap == 0. The moment anything writes to one, it gets
 * copied to the heap first, so read-only storage is invisible to callers.
 */

/* The directory lives on the heap, not in the kernel image: as a static
 * array it was 80 KB of zeroes inside the conventional-memory kernel, which
 * left no room for anything new below the 512 KB line. */
static file_t *files;

void fs_init(void)
{
    if (!files) {
        files = (file_t *)kmalloc(sizeof(file_t) * FS_MAXFILES);
        if (!files) panic("fs: no memory for the file table");
        mem_disown(files);
    }
    for (int i = 0; i < FS_MAXFILES; i++) {
        files[i].used = 0;
        files[i].data = NULL;
        files[i].size = files[i].cap = 0;
        files[i].flags = 0;
        files[i].dlba = files[i].dsecs = 0;
        files[i].name[0] = 0;
    }
}

/* Register a file that already exists in memory somewhere permanent.
 * Costs one directory slot and not a single byte of heap. */
int fs_mount(const char *name, const char *data, u32 len)
{
    file_t *f = fs_create(name);
    if (!f) return -1;
    f->data = (char *)data;
    f->size = len;
    f->cap  = 0;                 /* 0 means: not ours, do not free or grow */
    return (int)len;
}

file_t *fs_find(const char *name)
{
    for (int i = 0; i < FS_MAXFILES; i++)
        if (files[i].used && strcmp(files[i].name, name) == 0)
            return &files[i];
    return NULL;
}

file_t *fs_create(const char *name)
{
    file_t *f = fs_find(name);
    if (f) return f;
    for (int i = 0; i < FS_MAXFILES; i++) {
        if (!files[i].used) {
            files[i].used = 1;
            strncpy(files[i].name, name, FS_NAMELEN - 1);
            files[i].name[FS_NAMELEN - 1] = 0;
            files[i].data = NULL;
            files[i].size = files[i].cap = 0;
            files[i].flags = 0;
            files[i].dlba = files[i].dsecs = 0;
            return &files[i];
        }
    }
    return NULL;    /* directory full */
}

static int ensure_cap(file_t *f, u32 need)
{
    if (f->cap >= need) return 1;
    u32 ncap = f->cap ? f->cap : 64;
    while (ncap < need) ncap *= 2;
    char *nd = (char *)kmalloc(ncap);
    if (!nd) return 0;
    /* The filesystem, not whichever application happened to write, owns
     * this block. Otherwise task_reap frees live files on app exit. */
    mem_disown(nd);
    if (f->data) {
        u32 keep = f->size < ncap ? f->size : ncap;
        memcpy(nd, f->data, keep);
        if (f->cap) kfree(f->data);      /* cap 0 = mounted, not ours */
    }
    f->data = nd;
    f->cap  = ncap;
    return 1;
}

/* Put len bytes into a fresh run of the big storage area and point the file
 * at it.  The previous contents stay where they were until the archive no
 * longer names them (copy-on-write). */
static int disk_put(file_t *f, const char *data, u32 len)
{
    int h = dw_create(f->name, len, -1);
    if (h < 0) return h;
    if (dw_write(h, -1, 0, data, len) < 0) { dw_abort(h, -1); return -1; }
    u32 lba, secs;
    if (dw_info(h, &lba, &secs) < 0) { dw_abort(h, -1); return -1; }
    char *old = f->data;
    u32 oldcap = f->cap;
    u32 fl = irq_save();
    f->data = NULL; f->cap = 0; f->size = len;
    f->dlba = lba; f->dsecs = secs;
    f->flags |= FS_FILE_PERSIST | FS_FILE_DISK;
    irq_restore(fl);
    dw_release(h);                       /* the run belongs to the file now */
    if (old && oldcap) kfree(old);
    return 0;
}

static int big_ok(u32 len)
{
    return pstore_available() && dstore_ready() && len >= DSTORE_MIN_FILE;
}

static int finish_write(file_t *f, int ret)
{
    if (pstore_available()) f->flags |= FS_FILE_PERSIST;
    if (pstore_batch_active()) return ret;
    if ((f->flags & FS_FILE_PERSIST) && pstore_commit() < 0) return -3;
    return ret;
}

int fs_write(const char *name, const char *data, u32 len)
{
    file_t *f = fs_create(name);
    if (!f) return -1;
    if (big_ok(len) && disk_put(f, data, len) == 0) return finish_write(f, (int)len);
    /* small, or no room in the big area: the archive keeps the bytes */
    if (!ensure_cap(f, len + 1)) return -2;
    memcpy(f->data, data, len);
    f->data[len] = 0;
    f->size = len;
    f->flags &= ~FS_FILE_DISK;
    f->dlba = f->dsecs = 0;
    return finish_write(f, (int)len);
}

int fs_append(const char *name, const char *data, u32 len)
{
    file_t *f = fs_create(name);
    if (!f) return -1;
    if (!fs_load(f)) return -2;
    if (!ensure_cap(f, f->size + len + 1)) return -2;
    memcpy(f->data + f->size, data, len);
    f->size += len;
    f->data[f->size] = 0;
    if (!(big_ok(f->size) && disk_put(f, f->data, f->size) == 0)) {
        f->flags &= ~FS_FILE_DISK;
        f->dlba = f->dsecs = 0;
    }
    return finish_write(f, (int)f->size);
}

/* A writer from dstore that has been filled becomes this file.  The archive
 * commit decides: if it fails, the old file (or no file) is put back. */
int fs_attach_disk(const char *name, int writer, u32 size)
{
    u32 lba, secs;
    if (dw_info(writer, &lba, &secs) < 0) return -1;
    file_t *f = fs_find(name);
    int existed = f != NULL;
    if (!f) f = fs_create(name);
    if (!f) { dw_release(writer); return -1; }
    file_t old = *f;
    u32 fl = irq_save();
    f->data = NULL; f->cap = 0; f->size = size;
    f->dlba = lba; f->dsecs = secs;
    f->flags |= FS_FILE_PERSIST | FS_FILE_DISK;
    irq_restore(fl);
    dw_release(writer);
    if (!pstore_batch_active() && pstore_commit() < 0) {
        fl = irq_save();
        if (existed) *f = old;
        else { f->used = 0; f->flags = 0; f->size = 0; f->dlba = f->dsecs = 0; f->name[0] = 0; }
        irq_restore(fl);
        return -3;
    }
    if (old.data && old.cap) kfree(old.data);
    return 0;
}

int fs_rename(const char *from, const char *to)
{
    file_t *f = fs_find(from);
    if (!f || !to || !to[0] || strlen(to) >= FS_NAMELEN || fs_find(to)) return -1;
    char old[FS_NAMELEN];
    strcpy(old, f->name);
    strcpy(f->name, to);
    if ((f->flags & FS_FILE_PERSIST) && !pstore_batch_active() && pstore_commit() < 0) {
        strcpy(f->name, old);
        return -3;
    }
    return 0;
}

/* Bring a big-area file into memory, for code that wants f->data. */
int fs_load(file_t *f)
{
    if (!f) return 0;
    if (!(f->flags & FS_FILE_DISK) || f->data) return 1;
    char *b = (char *)kmalloc(f->size + 1);
    if (!b) { serial_write("FS: no memory to load a big file\n"); return 0; }
    if (dstore_read(f->dlba, 0, b, f->size) < 0) { serial_write("FS: big file read failed\n"); kfree(b); return 0; }
    b[f->size] = 0;
    mem_disown(b);
    u32 fl = irq_save();
    if (!f->data && (f->flags & FS_FILE_DISK)) { f->data = b; f->cap = f->size + 1; b = NULL; }
    irq_restore(fl);
    if (b) kfree(b);
    return 1;
}

int fs_read_at(const char *name, u32 off, char *buf, u32 len)
{
    file_t *f = fs_find(name);
    if (!f) return -1;
    if (off >= f->size) return 0;
    if (len > f->size - off) len = f->size - off;
    if (!len) return 0;
    if (f->data) { memcpy(buf, f->data + off, len); return (int)len; }
    if (!(f->flags & FS_FILE_DISK)) return 0;
    return dstore_read(f->dlba, off, buf, len) < 0 ? -2 : (int)len;
}

int fs_delete(const char *name)
{
    file_t *f = fs_find(name);
    if (!f) return -1;
    if (f->data && f->cap) kfree(f->data);
    u32 flags = f->flags;
    f->data = NULL;
    f->used = 0;
    f->size = f->cap = 0;
    f->flags = 0;
    f->dlba = f->dsecs = 0;
    f->name[0] = 0;
    if (pstore_batch_active()) return 0;
    if ((flags & FS_FILE_PERSIST) && pstore_commit() < 0) return -2;
    return 0;
}

/* A direct pointer to the file's bytes, for readers that want megabytes
 * without copying them (DOOM's WAD). The pointer stays valid until the
 * file is written, appended or deleted. */
const char *fs_mapdata(const char *name, u32 *size)
{
    file_t *f = fs_find(name);
    if (!f || !fs_load(f) || !f->data) return NULL;
    if (size) *size = f->size;
    return f->data;
}

int fs_count(void)
{
    int n = 0;
    for (int i = 0; i < FS_MAXFILES; i++) if (files[i].used) n++;
    return n;
}

file_t *fs_at(int i)
{
    int n = 0;
    for (int j = 0; j < FS_MAXFILES; j++) {
        if (files[j].used) {
            if (n == i) return &files[j];
            n++;
        }
    }
    return NULL;
}
