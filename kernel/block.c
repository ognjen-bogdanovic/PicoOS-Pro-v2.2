#include "pico.h"
#include "block.h"

static block_dev_t devices[BLOCK_MAX_DEV];

void block_init(void) { memset(devices, 0, sizeof devices); }

int block_register(const char *name, u32 sector_size, u32 sector_count,
                   void *driver, block_io_fn read, block_io_fn write,
                   block_sync_fn sync)
{
    if (!sector_size || !sector_count || !read) return -1;
    for (int i = 0; i < BLOCK_MAX_DEV; i++) {
        block_dev_t *d = &devices[i];
        if (d->online) continue;
        memset(d, 0, sizeof *d);
        strncpy(d->name, name ? name : "block", sizeof d->name - 1);
        d->sector_size = sector_size;
        d->sector_count = sector_count;
        d->driver = driver;
        d->read = read;
        d->write = write;
        d->sync = sync;
        d->online = 1;
        return i;
    }
    return -1;
}

void block_unregister(block_dev_t *d)
{
    if (d >= devices && d < devices + BLOCK_MAX_DEV) d->online = 0;
}

int block_count(void)
{
    int n = 0;
    for (int i = 0; i < BLOCK_MAX_DEV; i++) if (devices[i].online) n++;
    return n;
}

block_dev_t *block_at(int i)
{
    int n = 0;
    for (int j = 0; j < BLOCK_MAX_DEV; j++) {
        if (!devices[j].online) continue;
        if (n++ == i) return &devices[j];
    }
    return NULL;
}

static int valid(block_dev_t *d, u32 lba, u32 count, void *buffer, int write)
{
    if (!d || !d->online || !d->sector_size || !buffer || !count) return 0;
    if (lba >= d->sector_count || count > d->sector_count - lba) return 0;
    if (write && !d->write) return 0;
    return 1;
}

/* A sleeping lock owned by one task at a time.  Tasks are preempted, and
 * the USB drivers keep per-endpoint state (rings, one bounce buffer), so two
 * tasks must never be inside a block transfer at once - e.g. a download
 * worker writing file data while the desktop commits a saved setting.
 * A lock whose owner has died is taken over. */
void kmutex_lock(kmutex_t *m)
{
    int me = task_self();
    for (;;) {
        u32 f = irq_save();
        if (m->owner == 0 || m->owner == me + 1 || task_done(m->owner - 1)) {
            if (m->owner != me + 1) m->depth = 0;
            m->owner = me + 1;
            m->depth++;
            irq_restore(f);
            return;
        }
        irq_restore(f);
        task_yield();
    }
}

void kmutex_unlock(kmutex_t *m)
{
    u32 f = irq_save();
    if (m->owner == task_self() + 1 && --m->depth <= 0) { m->depth = 0; m->owner = 0; }
    irq_restore(f);
}

static kmutex_t io_lock;

int block_read(block_dev_t *d, u32 lba, u32 count, void *buffer)
{
    if (!valid(d, lba, count, buffer, 0)) return -1;
    kmutex_lock(&io_lock);
    int r = d->read(d, lba, count, buffer);
    kmutex_unlock(&io_lock);
    return r;
}

int block_write(block_dev_t *d, u32 lba, u32 count, void *buffer)
{
    if (!valid(d, lba, count, buffer, 1)) return -1;
    kmutex_lock(&io_lock);
    int r = d->write(d, lba, count, buffer);
    kmutex_unlock(&io_lock);
    return r;
}

int block_sync(block_dev_t *d)
{
    if (!d || !d->online) return -1;
    kmutex_lock(&io_lock);
    int r = d->sync ? d->sync(d) : 0;
    kmutex_unlock(&io_lock);
    return r;
}

int block_sync_all(void)
{
    int result = 0;
    for (int i = 0; i < BLOCK_MAX_DEV; i++) {
        if (devices[i].online && block_sync(&devices[i]) < 0) result = -1;
    }
    return result;
}

/* Flush every device, but never wait forever: used right before a restart or
 * power off. If another task still holds the I/O lock (a stuck USB transfer)
 * the machine must still restart, so give up after `ms` milliseconds. All
 * PicoOS writes are already committed and read back by pstore, so skipping
 * this last flush cannot lose a verified save. */
int block_sync_all_timeout(u32 ms)
{
    u32 t0 = timer_ms();
    for (;;) {
        u32 f = irq_save();
        int owner = io_lock.owner;
        int free_now = owner == 0 || owner == task_self() + 1 || task_done(owner - 1);
        irq_restore(f);
        if (free_now) break;
        if (timer_ms() - t0 > ms) return -1;
        task_yield();
    }
    return block_sync_all();
}
