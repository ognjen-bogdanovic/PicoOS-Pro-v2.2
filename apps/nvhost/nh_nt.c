/* nh_nt.c -- the core of NVHost's NT kernel: processor block, IRQL,
 * threads (cooperative, each with its own stack), time, dispatcher objects
 * (events, semaphores, mutexes, timers), DPCs, pool memory and handles.
 *
 * Everything is single-processor and cooperative: a driver thread runs
 * until it waits, then the next runnable one gets the CPU.  That is a
 * faithful model of what a uniprocessor NT kernel guarantees a driver
 * (code at DISPATCH_LEVEL is never preempted anyway).
 */
#include "nh_nt.h"

typedef struct { const char *mod, *name; void *fn; } nt_export_t;
#define EXP(m, f) { m, #f, (void *)f }
#define EXPD(m, n, v) { m, n, (void *)(v) }

u8 *nh_kpcr;
u32 nh_irql;
int nt_trace;
static u32 calls, progress;
static u32 t0_ms;

void nt_track(const char *fn)
{
    calls++;
    if (nt_trace && calls < 4000) nh_log("  nt: %s", fn);
}
u32 nh_nt_calls(void) { return calls; }
void nt_progress(void) { progress++; }

/* ---------------------------------------------------------------- time -- */
u64 nt_interrupt_time(void) { return (u64)(plat_ms() - t0_ms + 1000u) * 10000ull; }
u64 nt_system_time(void)    { return 134401248000000000ull + nt_interrupt_time(); }

static struct { u32 low, high1, high2; } KeTickCount;
static void tick_update(void)
{
    u64 t = nh_div64(nt_interrupt_time(), 156250);
    KeTickCount.high2 = (u32)(t >> 32);
    KeTickCount.low = (u32)t;
    KeTickCount.high1 = (u32)(t >> 32);
}

/* ---------------------------------------------------------------- pool -- */
typedef struct { u32 magic, tag, size, pad; } pool_hdr_t;
static u32 pool_bytes, pool_blocks, pool_peak;

void *nt_pool_alloc(u32 n, u32 tag)
{
    /* blocks of a page or more are page aligned, as on NT */
    u32 align = n >= 4096 ? 4096 : 16;
    u8 *p = nh_alloc_aligned(n + 16, align);
    if (!p) { nh_log("  [pool] out of memory for %u bytes (tag %c%c%c%c)", n, tag, tag >> 8, tag >> 16, tag >> 24); return NULL; }
    /* keep the user part aligned: header lives in the first 16 bytes only
     * for small blocks; big blocks track their size in a side header */
    if (align == 16) {
        pool_hdr_t *h = (pool_hdr_t *)p;
        h->magic = 0x4C4F4F50u; h->tag = tag; h->size = n;
        p += 16;
    } else {
        /* aligned block: header lives in front of the NHAL header area */
        ((u32 *)p)[-3] = n;
        ((u32 *)p)[-4] = 0x47494250u;           /* "PBIG" */
    }
    pool_bytes += n; pool_blocks++;
    if (pool_bytes > pool_peak) pool_peak = pool_bytes;
    return p;
}

void nt_pool_free(void *v)
{
    if (!v) return;
    u8 *p = v;
    if (!((u32)p & 4095) && ((u32 *)p)[-4] == 0x47494250u) {
        pool_bytes -= ((u32 *)p)[-3]; pool_blocks--;
        ((u32 *)p)[-4] = 0;
        nh_free_aligned(p);
        return;
    }
    pool_hdr_t *h = (pool_hdr_t *)(p - 16);
    if (h->magic != 0x4C4F4F50u) { nh_log("  [pool] free of unknown block %p ignored", v); return; }
    h->magic = 0;
    pool_bytes -= h->size; pool_blocks--;
    nh_free_aligned(h);
}

/* --------------------------------------------------------------- names -- */
void us_to_a(const UNICODE_STRING *u, char *out, u32 cap)
{
    if (!u || !u->Buffer) { nh_strcpy0(out, "", cap); return; }
    nh_w2a(out, u->Buffer, u->Length / 2u, cap);
}
void oa_path(const OBJECT_ATTRIBUTES *oa, char *out, u32 cap)
{
    out[0] = 0;
    if (!oa) return;
    char nm[300];
    us_to_a(oa->ObjectName, nm, sizeof nm);
    if (oa->RootDirectory) {
        u32 h = (u32)oa->RootDirectory;
        if (h_type(h) == H_KEY) {
            nh_snprintf(out, cap, "%s%s%s", reg_path(h_get(h, H_KEY)), nm[0] ? "\\" : "", nm);
            return;
        }
    }
    nh_strcpy0(out, nm, cap);
}
int us_set_a(UNICODE_STRING *u, const char *s)
{
    u32 n = nh_strlen(s);
    wchar *w = nt_pool_alloc(n * 2 + 2, 0x53534E55u);
    if (!w) return 0;
    for (u32 i = 0; i <= n; i++) w[i] = (u8)s[i];
    u->Buffer = w; u->Length = (u16)(n * 2); u->MaximumLength = (u16)(n * 2 + 2);
    return 1;
}

/* ------------------------------------------------------------- handles -- */
#define HMAX 1024
static struct { int type; void *p; } handles[HMAX];
u32 h_new(int type, void *p)
{
    for (int i = 1; i < HMAX; i++) if (!handles[i].type) { handles[i].type = type; handles[i].p = p; return (u32)i * 4u + 0x80000000u; }
    nh_log("  [handles] table full");
    return 0;
}
static int h_index(u32 h) { if ((h & 0x80000003u) != 0x80000000u) return -1; int i = (int)((h & 0x7FFFFFFFu) >> 2); return i > 0 && i < HMAX ? i : -1; }
void *h_get(u32 h, int type) { int i = h_index(h); return i >= 0 && handles[i].type == type ? handles[i].p : NULL; }
int h_type(u32 h) { int i = h_index(h); return i >= 0 ? handles[i].type : H_FREE; }
void h_close(u32 h) { int i = h_index(h); if (i >= 0) { handles[i].type = H_FREE; handles[i].p = NULL; } }

/* -------------------------------------------------------------- threads -- */
typedef struct nh_thread {
    u8   kthread[0x400];      /* what the driver sees as a KTHREAD/ETHREAD */
    u32  magic;
    u32  esp;
    u8  *stack;
    void (NTAPI *fn)(void *);
    void *ctx;
    int  state;               /* 0 free, 1 runnable, 2 done */
    int  id;
    nh_jmp_t exit_jmp;
    char why[32];
} nh_thread_t;
#define TMAX 24
static nh_thread_t *threads[TMAX];
static nh_thread_t main_thread_store;
static nh_thread_t *cur_thread;
static u8 fake_process[0x600];
static u32 next_tid = 8;

void nt_ctx_switch(u32 *save, u32 to);
__asm__(".text\n.globl nt_ctx_switch\nnt_ctx_switch:\n"
        "  movl 4(%esp), %eax\n  movl 8(%esp), %edx\n"
        "  pushl %ebp\n  pushl %ebx\n  pushl %esi\n  pushl %edi\n"
        "  movl %esp, (%eax)\n  movl %edx, %esp\n"
        "  popl %edi\n  popl %esi\n  popl %ebx\n  popl %ebp\n  ret\n");

static void set_current(nh_thread_t *t)
{
    cur_thread = t;
    if (nh_kpcr) FIELD(nh_kpcr, 0x124, u32) = (u32)t->kthread;
}
void *nt_current_thread(void) { return cur_thread ? cur_thread->kthread : main_thread_store.kthread; }
void *nt_fake_process(void) { return fake_process; }

static void thread_start(void)
{
    nh_thread_t *t = cur_thread;
    if (!nh_setjmp(&t->exit_jmp)) t->fn(t->ctx);
    t->state = 2;
    nt_signal(t->kthread, 1);
    nt_progress();
    for (;;) nt_yield();         /* never scheduled again */
}

void *nt_spawn_thread(void (NTAPI *fn)(void *), void *ctx, const char *why)
{
    int slot = -1;
    for (int i = 1; i < TMAX; i++) if (!threads[i] || threads[i]->state == 0) { slot = i; break; }
    if (slot < 0) {
        /* reuse finished threads that nobody waits for any more */
        for (int i = 1; i < TMAX; i++) if (threads[i] && threads[i]->state == 2 && threads[i] != cur_thread) {
            plat_free(threads[i]->stack); threads[i]->state = 0; slot = i; break;
        }
    }
    if (slot < 0) { nh_log("  [threads] too many threads"); return NULL; }
    nh_thread_t *t = threads[slot];
    if (!t) { t = nh_zalloc(sizeof *t); if (!t) return NULL; threads[slot] = t; }
    else nh_memset(t, 0, sizeof *t);
    u32 ss = 128 * 1024;
    t->stack = plat_alloc(ss);
    if (!t->stack) return NULL;
    t->magic = 0x54485244u;
    t->fn = fn; t->ctx = ctx; t->state = 1; t->id = (int)(next_tid += 4);
    nh_strcpy0(t->why, why, sizeof t->why);
    DISP_HDR *h = (DISP_HDR *)t->kthread;
    h->Type = DO_THREAD; h->Size = 0xFF; h->SignalState = 0;
    FIELD(t->kthread, 0x150, u32) = (u32)fake_process;     /* ApcState.Process */
    u32 *sp = (u32 *)(t->stack + ss - 64);
    *--sp = 0;                       /* fake return of thread_start */
    *--sp = (u32)thread_start;
    *--sp = 0; *--sp = 0; *--sp = 0; *--sp = 0;   /* ebp ebx esi edi */
    t->esp = (u32)sp;
    nh_log("  thread %d started (%s, routine %p)", t->id, why, fn);
    nt_progress();
    return t->kthread;
}

void nt_thread_exit(void)
{
    if (cur_thread && cur_thread != &main_thread_store) nh_longjmp(&cur_thread->exit_jmp, 1);
    nh_abort("PsTerminateSystemThread called on the main thread");
}

static int in_pump;
static void pump(void);

/* give every other runnable thread one turn, then come back */
void nt_yield(void)
{
    pump();
    nh_thread_t *me = cur_thread;
    int start = 0;
    for (int i = 0; i < TMAX; i++) if ((i == 0 ? &main_thread_store : threads[i]) == me) start = i;
    for (int k = 1; k <= TMAX; k++) {
        int i = (start + k) % TMAX;
        nh_thread_t *t = i == 0 ? &main_thread_store : threads[i];
        if (!t || t == me) continue;
        if (i != 0 && t->state != 1) continue;
        set_current(t);
        nt_ctx_switch(&me->esp, t->esp);
        set_current(me);
        return;
    }
    plat_relax();
}

/* ----------------------------------------------------- dispatcher objs -- */
int nt_is_signaled(void *obj, int consume)
{
    DISP_HDR *h = obj;
    switch (h->Type) {
    case DO_NOTIFY_EVENT: case DO_NOTIFY_TIMER: case DO_THREAD: case DO_PROCESS:
        return h->SignalState > 0;
    case DO_SYNC_EVENT: case DO_SYNC_TIMER:
        if (h->SignalState > 0) { if (consume) h->SignalState = 0; return 1; }
        return 0;
    case DO_SEMAPHORE:
        if (h->SignalState > 0) { if (consume) h->SignalState--; return 1; }
        return 0;
    case DO_MUTANT:
        if (h->SignalState > 0) { if (consume) h->SignalState--; return 1; }
        return 0;
    default:
        return h->SignalState > 0;
    }
}
void nt_signal(void *obj, s32 state) { ((DISP_HDR *)obj)->SignalState = state; nt_progress(); }

NTSTATUS nt_wait(int n, void **objs, int all, s64 *timeout)
{
    u32 start = plat_ms();
    s64 limit_ms = -1;
    if (timeout) {
        s64 t = *timeout;
        if (t < 0) limit_ms = (s64)nh_div64((u64)-t, 10000);
        else {
            u64 now = nt_system_time();
            limit_ms = (u64)t > now ? (s64)nh_div64((u64)t - now, 10000) : 0;
        }
    }
    u32 seen = progress, quiet_since = plat_ms();
    for (;;) {
        if (all) {
            int ok = 1;
            for (int i = 0; i < n; i++) if (!nt_is_signaled(objs[i], 0)) ok = 0;
            if (ok) { for (int i = 0; i < n; i++) nt_is_signaled(objs[i], 1); return STATUS_SUCCESS; }
        } else {
            for (int i = 0; i < n; i++) if (nt_is_signaled(objs[i], 1)) return STATUS_SUCCESS + (u32)i;
        }
        if (limit_ms == 0) return STATUS_TIMEOUT;
        if (limit_ms > 0 && (s64)(plat_ms() - start) >= limit_ms) return STATUS_TIMEOUT;
        nt_yield();
        if (progress != seen) { seen = progress; quiet_since = plat_ms(); }
        else if (limit_ms < 0 && cur_thread == &main_thread_store && plat_ms() - quiet_since > 8000) {
            char m[96];
            nh_snprintf(m, sizeof m, "the driver waits forever for an object (type %u at %p)", ((DISP_HDR *)objs[0])->Type, objs[0]);
            nh_abort(m);
        }
    }
}

/* ------------------------------------------------------- DPCs, timers -- */
#define DPCMAX 64
static struct { void *dpc; void *a1, *a2; } dpcq[DPCMAX];
static int ndpc;
void nt_queue_dpc(void *dpc, void *a1, void *a2)
{
    for (int i = 0; i < ndpc; i++) if (dpcq[i].dpc == dpc) return;
    if (ndpc >= DPCMAX) { nh_log("  [dpc] queue full"); return; }
    dpcq[ndpc].dpc = dpc; dpcq[ndpc].a1 = a1; dpcq[ndpc].a2 = a2; ndpc++;
    FIELD(dpc, 0x1C, u32) = 1;      /* DpcData: marks it as queued */
    nt_progress();
}

#define TIMMAX 64
static struct { void *timer; u32 due, period; void *dpc; } timers[TIMMAX];

static void (*poll_hook)(void);
void nt_set_poll_hook(void (*fn)(void)) { poll_hook = fn; }

static void pump(void)
{
    if (in_pump) return;
    in_pump = 1;
    tick_update();
    u32 now = plat_ms();
    for (int i = 0; i < TIMMAX; i++) if (timers[i].timer && (s32)(now - timers[i].due) >= 0) {
        void *t = timers[i].timer, *d = timers[i].dpc;
        DISP_HDR *h = t;
        h->SignalState = 1; h->Inserted = 0;
        if (timers[i].period) { timers[i].due = now + timers[i].period; h->Inserted = 1; }
        else timers[i].timer = NULL;
        if (d) nt_queue_dpc(d, (void *)(u32)nt_system_time(), (void *)(u32)(nt_system_time() >> 32));
        nt_progress();
    }
    if (poll_hook && nh_irql < 2) poll_hook();
    while (ndpc && nh_irql < 2) {
        void *d = dpcq[0].dpc, *a1 = dpcq[0].a1, *a2 = dpcq[0].a2;
        for (int i = 1; i < ndpc; i++) dpcq[i - 1] = dpcq[i];
        ndpc--;
        FIELD(d, 0x1C, u32) = 0;
        void (NTAPI *fn)(void *, void *, void *, void *) = FIELD(d, 0x0C, void *);
        u32 old = nh_irql; nh_irql = 2; FIELD(nh_kpcr, 0x24, u8) = 2;
        if (fn) fn(d, FIELD(d, 0x10, void *), a1, a2);
        nh_irql = old; FIELD(nh_kpcr, 0x24, u8) = (u8)old;
    }
    in_pump = 0;
}
void nh_nt_pump(void) { pump(); }

/* =========================================================== exports ==== */
/* ---- IRQL and spin locks (single CPU: a lock is only an IRQL change) ---- */
static void set_irql(u32 v) { nh_irql = v; if (nh_kpcr) FIELD(nh_kpcr, 0x24, u8) = (u8)v; if (v < 2 && ndpc) pump(); }
static u32 NTAPI KeGetCurrentIrql(void) { return nh_irql; }
static u32 FASTCALL KfRaiseIrql(u32 n) { u32 o = nh_irql; set_irql(n & 0xFF); return o; }
static void FASTCALL KfLowerIrql(u32 n) { set_irql(n & 0xFF); }
static u32 NTAPI KeRaiseIrqlToDpcLevel(void) { u32 o = nh_irql; set_irql(2); return o; }
static u32 FASTCALL KfAcquireSpinLock(u32 *l) { u32 o = nh_irql; if (l) *l = 1; set_irql(2); return o; }
static void FASTCALL KfReleaseSpinLock(u32 *l, u32 old) { if (l) *l = 0; set_irql(old & 0xFF); }
static void FASTCALL KefAcquireSpinLockAtDpcLevel(u32 *l) { if (l) *l = 1; }
static void FASTCALL KefReleaseSpinLockFromDpcLevel(u32 *l) { if (l) *l = 0; }
static void FASTCALL KeAcquireInStackQueuedSpinLock(u32 *l, u32 *qh) { qh[0] = 0; qh[1] = (u32)l; qh[2] = nh_irql; if (l) *l = 1; set_irql(2); }
static void FASTCALL KeReleaseInStackQueuedSpinLock(u32 *qh) { u32 *l = (u32 *)qh[1]; if (l) *l = 0; set_irql(qh[2] & 0xFF); }
static void NTAPI KeInitializeSpinLock(u32 *l) { *l = 0; }

/* fast / guarded mutexes: Count at +0 (1 = free), OldIrql at +0x1C */
static void FASTCALL ExAcquireFastMutex(u32 *m) { while ((s32)m[0] <= 0) nt_yield(); m[0] = 0; m[1] = (u32)nt_current_thread(); m[7] = nh_irql; set_irql(1); }
static void FASTCALL ExReleaseFastMutex(u32 *m) { m[0] = 1; m[1] = 0; set_irql(m[7] & 0xFF); nt_progress(); }
static void FASTCALL ExAcquireFastMutexUnsafe(u32 *m) { while ((s32)m[0] <= 0) nt_yield(); m[0] = 0; m[1] = (u32)nt_current_thread(); }
static void FASTCALL ExReleaseFastMutexUnsafe(u32 *m) { m[0] = 1; m[1] = 0; nt_progress(); }
static void FASTCALL KeInitializeGuardedMutex(u32 *m) { nh_memset(m, 0, 32); m[0] = 1; }
static void FASTCALL KeAcquireGuardedMutex(u32 *m) { while ((s32)m[0] <= 0) nt_yield(); m[0] = 0; m[1] = (u32)nt_current_thread(); }
static void FASTCALL KeReleaseGuardedMutex(u32 *m) { m[0] = 1; m[1] = 0; nt_progress(); }
static u32 FASTCALL KeTryToAcquireGuardedMutex(u32 *m) { if ((s32)m[0] <= 0) return 0; m[0] = 0; m[1] = (u32)nt_current_thread(); return 1; }
static void NTAPI KeEnterCriticalRegion(void) {}
static void NTAPI KeLeaveCriticalRegion(void) {}

/* executive resources: we keep counters in the opaque 0x38-byte block */
static void NTAPI ExInitializeResourceLite_(u32 *r) { nh_memset(r, 0, 0x38); }
static NTSTATUS NTAPI ExInitializeResourceLite(u32 *r) { ExInitializeResourceLite_(r); return 0; }
static NTSTATUS NTAPI ExDeleteResourceLite(u32 *r) { (void)r; return 0; }
static u32 NTAPI ExAcquireResourceExclusiveLite(u32 *r, u32 wait)
{
    while (r[2] && r[3] != (u32)nt_current_thread()) { if (!(wait & 0xFF)) return 0; nt_yield(); }
    r[2]++; r[3] = (u32)nt_current_thread(); return 1;
}
static u32 NTAPI ExAcquireResourceSharedLite(u32 *r, u32 wait)
{
    while (r[2] && r[3] != (u32)nt_current_thread()) { if (!(wait & 0xFF)) return 0; nt_yield(); }
    r[4]++; return 1;
}
static void FASTCALL ExReleaseResourceLite(u32 *r)
{
    if (r[2]) { if (!--r[2]) r[3] = 0; } else if (r[4]) r[4]--;
    nt_progress();
}
static u32 NTAPI ExIsResourceAcquiredExclusiveLite(u32 *r) { return r[2] && r[3] == (u32)nt_current_thread(); }
static u32 NTAPI ExIsResourceAcquiredSharedLite(u32 *r) { return r[4] + r[2]; }

/* ---- events, semaphores, mutexes -------------------------------------- */
static void NTAPI KeInitializeEvent(DISP_HDR *e, u32 type, u32 state)
{ nh_memset(e, 0, 16); e->Type = (u8)(type ? DO_SYNC_EVENT : DO_NOTIFY_EVENT); e->Size = 4; e->SignalState = (state & 0xFF) ? 1 : 0;
  e->Wait.Flink = e->Wait.Blink = &e->Wait; }
static s32 NTAPI KeSetEvent(DISP_HDR *e, s32 inc, u32 wait) { (void)inc; (void)wait; s32 o = e->SignalState; nt_signal(e, 1); return o; }
static s32 NTAPI KeResetEvent(DISP_HDR *e) { s32 o = e->SignalState; e->SignalState = 0; return o; }
static void NTAPI KeClearEvent(DISP_HDR *e) { e->SignalState = 0; }
static s32 NTAPI KeReadStateEvent(DISP_HDR *e) { return e->SignalState; }
static void NTAPI KeInitializeSemaphore(DISP_HDR *s, s32 count, s32 limit)
{ nh_memset(s, 0, 20); s->Type = DO_SEMAPHORE; s->Size = 5; s->SignalState = count; ((s32 *)s)[4] = limit;
  s->Wait.Flink = s->Wait.Blink = &s->Wait; }
static s32 NTAPI KeReleaseSemaphore(DISP_HDR *s, s32 inc, s32 adj, u32 wait) { (void)inc; (void)wait; s32 o = s->SignalState; s->SignalState += adj; nt_progress(); return o; }
static s32 NTAPI KeReadStateSemaphore(DISP_HDR *s) { return s->SignalState; }
static void NTAPI KeInitializeMutex(DISP_HDR *m, u32 level) { (void)level; nh_memset(m, 0, 32); m->Type = DO_MUTANT; m->Size = 8; m->SignalState = 1;
  m->Wait.Flink = m->Wait.Blink = &m->Wait; }
static s32 NTAPI KeReleaseMutex(DISP_HDR *m, u32 wait) { (void)wait; s32 o = m->SignalState; if (m->SignalState < 1) m->SignalState++; nt_progress(); return o; }

static NTSTATUS NTAPI KeWaitForSingleObject(void *obj, u32 reason, u32 mode, u32 alertable, s64 *timeout)
{
    (void)reason; (void)mode; (void)alertable;
    return nt_wait(1, &obj, 0, timeout);
}
static NTSTATUS NTAPI KeWaitForMultipleObjects(u32 count, void **objs, u32 type, u32 reason, u32 mode, u32 alertable, s64 *timeout, void *wb)
{
    (void)reason; (void)mode; (void)alertable; (void)wb;
    return nt_wait((int)count, objs, type == 0 /* WaitAll */, timeout);
}
static NTSTATUS NTAPI KeDelayExecutionThread(u32 mode, u32 alertable, s64 *interval)
{
    (void)mode; (void)alertable;
    s64 t = interval ? *interval : 0;
    u32 ms = t < 0 ? (u32)nh_div64((u64)-t, 10000) : 0;
    u32 start = plat_ms();
    do nt_yield(); while (plat_ms() - start < ms);
    return STATUS_SUCCESS;
}

/* ---- DPCs ---------------------------------------------------------------- */
static void NTAPI KeInitializeDpc(u8 *d, void *fn, void *ctx)
{ nh_memset(d, 0, 32); d[0] = 0x13; d[1] = 1; FIELD(d, 0x0C, void *) = fn; FIELD(d, 0x10, void *) = ctx; }
static void NTAPI KeInitializeThreadedDpc(u8 *d, void *fn, void *ctx) { KeInitializeDpc(d, fn, ctx); d[0] = 0x18; }
static u32 NTAPI KeInsertQueueDpc(u8 *d, void *a1, void *a2) { if (FIELD(d, 0x1C, u32)) return 0; nt_queue_dpc(d, a1, a2); return 1; }
static void NTAPI KeSetImportanceDpc(u8 *d, u32 imp) { d[1] = (u8)imp; }
static void NTAPI KeSetTargetProcessorDpc(u8 *d, u32 n) { (void)d; (void)n; }
static u32 NTAPI KeRemoveQueueDpc(u8 *d)
{
    for (int i = 0; i < ndpc; i++) if (dpcq[i].dpc == d) { for (int j = i + 1; j < ndpc; j++) dpcq[j - 1] = dpcq[j]; ndpc--; FIELD(d, 0x1C, u32) = 0; return 1; }
    return 0;
}
static void NTAPI KeFlushQueuedDpcs(void) { pump(); }

/* ---- timers ---------------------------------------------------------------- */
static void NTAPI KeInitializeTimerEx(DISP_HDR *t, u32 type) { nh_memset(t, 0, 40); t->Type = (u8)(type ? DO_SYNC_TIMER : DO_NOTIFY_TIMER); t->Size = 10;
  t->Wait.Flink = t->Wait.Blink = &t->Wait; }
static void NTAPI KeInitializeTimer(DISP_HDR *t) { KeInitializeTimerEx(t, 0); }
static u32 NTAPI KeCancelTimer(DISP_HDR *t)
{
    for (int i = 0; i < TIMMAX; i++) if (timers[i].timer == t) { timers[i].timer = NULL; t->Inserted = 0; return 1; }
    return 0;
}
static u32 NTAPI KeSetTimerEx(DISP_HDR *t, s64 due, s32 period, void *dpc)
{
    u32 was = KeCancelTimer(t);
    u32 ms;
    if (due < 0) ms = (u32)nh_div64((u64)-due, 10000);
    else { u64 now = nt_system_time(); ms = (u64)due > now ? (u32)nh_div64((u64)due - now, 10000) : 0; }
    for (int i = 0; i < TIMMAX; i++) if (!timers[i].timer) {
        timers[i].timer = t; timers[i].due = plat_ms() + ms; timers[i].period = period > 0 ? (u32)period : 0; timers[i].dpc = dpc;
        t->SignalState = 0; t->Inserted = 1;
        FIELD(t, 0x20, void *) = dpc; FIELD(t, 0x24, s32) = period;
        return was;
    }
    nh_log("  [timer] table full");
    return was;
}
static u32 NTAPI KeSetTimer(DISP_HDR *t, s64 due, void *dpc) { return KeSetTimerEx(t, due, 0, dpc); }

/* ---- time ------------------------------------------------------------------- */
static u64 NTAPI KeQueryPerformanceCounter(u64 *freq) { if (freq) *freq = 10000000ull; return nt_interrupt_time(); }
static void NTAPI KeQuerySystemTime(u64 *t) { *t = nt_system_time(); }
static u64 NTAPI KeQueryInterruptTime(void) { return nt_interrupt_time(); }
static u32 NTAPI KeQueryTimeIncrement(void) { return 156250; }
static u32 NTAPI ExSetTimerResolution(u32 want, u32 set) { (void)want; (void)set; return 10000; }
static void NTAPI KeStallExecutionProcessor(u32 us)
{
    if (us >= 2000) { u32 s = plat_ms(); while (plat_ms() - s < us / 1000) {} return; }
    for (u32 i = 0; i < us; i++) plat_port_in(0x80, 1);   /* ~1 us per ISA read */
}

/* ---- processors --------------------------------------------------------- */
static u32 NTAPI KeQueryActiveProcessorCount(u32 *aff) { if (aff) *aff = 1; return 1; }
static u32 NTAPI KeQueryActiveProcessors(void) { return 1; }
static u32 NTAPI KeQueryMaximumProcessorCountEx(u32 group) { (void)group; return 1; }
static NTSTATUS NTAPI KeQueryLogicalProcessorRelationship(void *pn, u32 rel, u8 *buf, u32 *len)
{
    (void)pn;
    /* one processor core, one package: RelationProcessorCore / Package */
    u32 need = 0x4C;
    if (!len) return STATUS_INVALID_PARAMETER;
    if (!buf || *len < need) { *len = need; return STATUS_BUFFER_TOO_SMALL; }
    nh_memset(buf, 0, need);
    FIELD(buf, 0, u32) = rel == 0xFFFF ? 0 : rel; FIELD(buf, 4, u32) = need;
    FIELD(buf, 0x1C, u16) = 1;            /* GroupCount */
    FIELD(buf, 0x20, u32) = 1;            /* GroupMask[0].Mask */
    *len = need;
    return 0;
}
static void NTAPI KeSetSystemAffinityThread(u32 a) { (void)a; }
static s32 NTAPI KeSetPriorityThread(void *t, s32 p) { (void)t; (void)p; return 8; }
static void *NTAPI KeGetCurrentThread(void) { return nt_current_thread(); }
static u32 NTAPI KeInvalidateAllCaches(void) { return 1; }

/* floating point: PicoOS saves the FPU per task already */
static NTSTATUS NTAPI KeSaveFloatingPointState(void *s) { (void)s; return 0; }
static NTSTATUS NTAPI KeRestoreFloatingPointState(void *s) { (void)s; return 0; }

/* ---- APCs, process attach (no user mode in PicoOS) --------------------- */
static void NTAPI KeInitializeApc(u8 *a, void *t, u32 env, void *k, void *r, void *n, u32 m, void *c)
{ (void)env; (void)r; (void)m; nh_memset(a, 0, 0x30); FIELD(a, 8, void *) = t; FIELD(a, 0x14, void *) = k; FIELD(a, 0x1C, void *) = n; FIELD(a, 0x20, void *) = c; }
static u32 NTAPI KeInsertQueueApc(void *a, void *s1, void *s2, u32 inc) { (void)a; (void)s1; (void)s2; (void)inc; nh_log("  [apc] KeInsertQueueApc refused (no user mode)"); return 0; }
static void NTAPI KeStackAttachProcess(void *p, void *st) { (void)p; (void)st; }
static void NTAPI KeUnstackDetachProcess(void *st) { (void)st; }

/* ---- bug checks ----------------------------------------------------------- */
static u32 KiBugCheckData[5];
static void NTAPI KeBugCheckEx(u32 code, u32 a, u32 b, u32 c, u32 d)
{
    char m[120];
    KiBugCheckData[0] = code;
    nh_snprintf(m, sizeof m, "driver called KeBugCheckEx(0x%x, %x, %x, %x, %x)", code, a, b, c, d);
    nh_abort(m);
}
static u32 NTAPI KeRegisterBugCheckReasonCallback(void *r, void *fn, u32 why, u8 *comp) { (void)r; (void)fn; (void)why; (void)comp; return 1; }
static u32 NTAPI KeDeregisterBugCheckReasonCallback(void *r) { (void)r; return 1; }

/* ---- threads ------------------------------------------------------------- */
static NTSTATUS NTAPI PsCreateSystemThread(u32 *h, u32 acc, void *oa, u32 proc, u32 *cid, void (NTAPI *fn)(void *), void *ctx)
{
    (void)acc; (void)oa; (void)proc;
    void *t = nt_spawn_thread(fn, ctx, "PsCreateSystemThread");
    if (!t) return STATUS_INSUFFICIENT_RESOURCES;
    if (h) *h = h_new(H_THREAD, t);
    if (cid) { cid[0] = 4; cid[1] = (u32)((nh_thread_t *)t)->id; }
    return 0;
}
static NTSTATUS NTAPI PsTerminateSystemThread(NTSTATUS st) { (void)st; nt_thread_exit(); return 0; }
static u32 NTAPI PsGetCurrentProcessId(void) { return 4; }
static u32 NTAPI PsGetCurrentThreadId(void) { return cur_thread ? (u32)cur_thread->id : 4; }
static void *NTAPI IoGetCurrentProcess(void) { return fake_process; }
static u32 NTAPI PsGetProcessId(void *p) { (void)p; return 4; }
static s64 NTAPI PsGetProcessCreateTimeQuadPart(void *p) { (void)p; return 134401248000000000ll; }
static NTSTATUS NTAPI PsLookupProcessByProcessId(u32 pid, void **p) { (void)pid; *p = fake_process; return 0; }
static u32 NTAPI PsGetVersion(u32 *maj, u32 *min, u32 *build, UNICODE_STRING *csd)
{ if (maj) *maj = 10; if (min) *min = 0; if (build) *build = 16299; if (csd) { csd->Length = 0; } return 0; }
static void *NTAPI PsReferencePrimaryToken(void *p) { (void)p; static u8 tok[64]; return tok; }
static void NTAPI PsDereferencePrimaryToken(void *t) { (void)t; }
static void *NTAPI PsReferenceImpersonationToken(void *t, u8 *a, u8 *b, u32 *lvl) { (void)t; if (a) *a = 0; if (b) *b = 0; if (lvl) *lvl = 0; return NULL; }
static void NTAPI PsDereferenceImpersonationToken(void *t) { (void)t; }
static NTSTATUS NTAPI PsSetCreateProcessNotifyRoutineEx(void *fn, u32 remove) { (void)fn; (void)remove; return 0; }
static NTSTATUS NTAPI PsSetCreateThreadNotifyRoutine(void *fn) { (void)fn; return 0; }
static NTSTATUS NTAPI PsRemoveCreateThreadNotifyRoutine(void *fn) { (void)fn; return 0; }
static NTSTATUS NTAPI PsSetLoadImageNotifyRoutine(void *fn) { (void)fn; return 0; }
static NTSTATUS NTAPI PsRemoveLoadImageNotifyRoutine(void *fn) { (void)fn; return 0; }

/* ---- pool exports ----------------------------------------------------------- */
static void *NTAPI ExAllocatePoolWithTag(u32 type, u32 n, u32 tag) { (void)type; return nt_pool_alloc(n, tag); }
static void *NTAPI ExAllocatePoolWithQuotaTag(u32 type, u32 n, u32 tag) { (void)type; return nt_pool_alloc(n, tag); }
static void NTAPI ExFreePoolWithTag(void *p, u32 tag) { (void)tag; nt_pool_free(p); }

/* lookaside lists: the allocation fast path is inline in the driver, so the
 * GENERAL_LOOKASIDE_POOL layout must be right; depth 0 sends every
 * allocation and free through the callbacks below. */
static void *NTAPI la_alloc(u32 type, u32 n, u32 tag, void *la) { (void)type; (void)la; return nt_pool_alloc(n, tag); }
static void NTAPI la_free(void *p, void *la) { (void)la; nt_pool_free(p); }
static NTSTATUS NTAPI ExInitializeLookasideListEx(u8 *l, void *afn, void *ffn, u32 type, u32 flags, u32 size, u32 tag, u32 depth)
{
    (void)flags; (void)depth;
    nh_memset(l, 0, 0x48);
    FIELD(l, 0x08, u16) = 0; FIELD(l, 0x0A, u16) = 0;
    FIELD(l, 0x1C, u32) = type; FIELD(l, 0x20, u32) = tag; FIELD(l, 0x24, u32) = size;
    FIELD(l, 0x28, void *) = afn ? afn : (void *)la_alloc;
    FIELD(l, 0x2C, void *) = ffn ? ffn : (void *)la_free;
    FIELD(l, 0x30, void *) = l + 0x30; FIELD(l, 0x34, void *) = l + 0x30;
    return 0;
}
static void NTAPI ExDeleteLookasideListEx(u8 *l) { (void)l; }

/* interlocked lists (single CPU: just do it) */
static LIST_ENTRY *FASTCALL ExfInterlockedInsertTailList(LIST_ENTRY *head, LIST_ENTRY *e, u32 *lock)
{
    (void)lock;
    LIST_ENTRY *prev = head->Blink;
    e->Flink = head; e->Blink = prev; prev->Flink = e; head->Blink = e;
    return prev == head ? NULL : prev;
}
static LIST_ENTRY *FASTCALL ExfInterlockedRemoveHeadList(LIST_ENTRY *head, u32 *lock)
{
    (void)lock;
    LIST_ENTRY *e = head->Flink;
    if (e == head) return NULL;
    head->Flink = e->Flink; e->Flink->Blink = head;
    return e;
}
static void *FASTCALL InterlockedPopEntrySList(u32 *h)
{
    u32 *e = (u32 *)h[0];
    if (!e) return NULL;
    h[0] = e[0];
    ((u16 *)h)[2]--; ((u16 *)h)[3]++;
    return e;
}
static void *FASTCALL InterlockedPushEntrySList(u32 *h, u32 *e)
{
    u32 *old = (u32 *)h[0];
    e[0] = (u32)old; h[0] = (u32)e;
    ((u16 *)h)[2]++; ((u16 *)h)[3]++;
    return old;
}

/* ---- callbacks, ETW, misc -------------------------------------------------- */
static NTSTATUS NTAPI CmRegisterCallbackEx(void *fn, void *alt, void *drv, void *ctx, u64 *cookie, void *res) { (void)fn; (void)alt; (void)drv; (void)ctx; (void)res; if (cookie) *cookie = 0x1234; return 0; }
static NTSTATUS NTAPI CmUnRegisterCallback(u64 cookie) { (void)cookie; return 0; }
static NTSTATUS NTAPI EtwRegister(void *guid, void *cb, void *ctx, u64 *h) { (void)guid; (void)cb; (void)ctx; if (h) *h = 0x45545721ull; return 0; }
static NTSTATUS NTAPI EtwUnregister(u64 h) { (void)h; return 0; }
static NTSTATUS NTAPI EtwWrite(u64 h, void *desc, void *act, u32 n, void *data) { (void)h; (void)desc; (void)act; (void)n; (void)data; return 0; }
static u8 callback_objs[8][32];
static int ncallback;
static NTSTATUS NTAPI ExCreateCallback(void **obj, OBJECT_ATTRIBUTES *oa, u32 create, u32 multi)
{
    (void)multi;
    char p[128]; oa_path(oa, p, sizeof p);
    if (ncallback >= 8) return STATUS_INSUFFICIENT_RESOURCES;
    nh_log("  ExCreateCallback(%s, create=%u)", p, create & 0xFF);
    *obj = callback_objs[ncallback++];
    return 0;
}
static void *NTAPI ExRegisterCallback(void *obj, void *fn, void *ctx) { (void)fn; (void)ctx; return obj; }
static void NTAPI ExUnregisterCallback(void *h) { (void)h; }
static NTSTATUS NTAPI ExUuidCreate(u32 *u) { static u32 s = 0x9E3779B9u; for (int i = 0; i < 4; i++) { s = s * 1103515245u + 12345u + plat_ms(); u[i] = s; } return 0; }
static u32 NTAPI BCryptGenRandom(void *alg, u8 *buf, u32 n, u32 flags)
{
    (void)alg; (void)flags;
    static u32 s = 0x2545F491u;
    for (u32 i = 0; i < n; i++) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; s += plat_ms(); buf[i] = (u8)(s >> 11); }
    return 0;
}
static u32 NTAPI RtlRandomEx(u32 *seed) { *seed = *seed * 1103515245u + 12345u; return (*seed >> 1) & 0x7FFFFFFFu; }
static u8 KdDebuggerEnabled;
static u32 NTAPI KdRefreshDebuggerNotPresent(void) { return 1; }
static u32 CDECL DbgPrintEx(u32 comp, u32 level, const char *fmt, ...)
{
    (void)comp;
    if (nt_trace || level == 0) {
        char b[300]; __builtin_va_list ap; __builtin_va_start(ap, fmt);
        nh_vsnprintf(b, sizeof b, fmt, ap); __builtin_va_end(ap);
        u32 l = nh_strlen(b); while (l && (b[l - 1] == '\n' || b[l - 1] == '\r')) b[--l] = 0;
        nh_log("  dbg: %s", b);
    }
    return 0;
}
static u32 NTAPI vDbgPrintEx(u32 comp, u32 level, const char *fmt, __builtin_va_list ap)
{
    (void)comp;
    if (nt_trace || level == 0) {
        char b[300]; nh_vsnprintf(b, sizeof b, fmt, ap);
        u32 l = nh_strlen(b); while (l && (b[l - 1] == '\n' || b[l - 1] == '\r')) b[--l] = 0;
        nh_log("  dbg: %s", b);
    }
    return 0;
}
static void CDECL _purecall(void) { nh_abort("pure virtual function called in the driver"); }

const nt_export_t nt_exports_core[] = {
    EXP("hal", KeGetCurrentIrql), EXP("hal", KfRaiseIrql), EXP("hal", KfLowerIrql),
    EXP("hal", KeRaiseIrqlToDpcLevel), EXP("hal", KfAcquireSpinLock), EXP("hal", KfReleaseSpinLock),
    EXP("hal", KeAcquireInStackQueuedSpinLock), EXP("hal", KeReleaseInStackQueuedSpinLock),
    EXP("hal", ExAcquireFastMutex), EXP("hal", ExReleaseFastMutex),
    EXP("hal", KeQueryPerformanceCounter), EXP("hal", KeStallExecutionProcessor),
    EXP("nt", KefAcquireSpinLockAtDpcLevel), EXP("nt", KefReleaseSpinLockFromDpcLevel), EXP("nt", KeInitializeSpinLock),
    EXP("nt", ExAcquireFastMutexUnsafe), EXP("nt", ExReleaseFastMutexUnsafe),
    EXP("nt", KeInitializeGuardedMutex), EXP("nt", KeAcquireGuardedMutex), EXP("nt", KeReleaseGuardedMutex),
    EXP("nt", KeTryToAcquireGuardedMutex), EXP("nt", KeEnterCriticalRegion), EXP("nt", KeLeaveCriticalRegion),
    EXP("nt", ExInitializeResourceLite), EXP("nt", ExDeleteResourceLite), EXP("nt", ExAcquireResourceExclusiveLite),
    EXP("nt", ExAcquireResourceSharedLite), EXP("nt", ExReleaseResourceLite),
    EXP("nt", ExIsResourceAcquiredExclusiveLite), EXP("nt", ExIsResourceAcquiredSharedLite),
    EXP("nt", KeInitializeEvent), EXP("nt", KeSetEvent), EXP("nt", KeResetEvent), EXP("nt", KeClearEvent),
    EXP("nt", KeReadStateEvent), EXP("nt", KeInitializeSemaphore), EXP("nt", KeReleaseSemaphore),
    EXP("nt", KeReadStateSemaphore), EXP("nt", KeInitializeMutex), EXP("nt", KeReleaseMutex),
    EXP("nt", KeWaitForSingleObject), EXP("nt", KeWaitForMultipleObjects), EXP("nt", KeDelayExecutionThread),
    EXP("nt", KeInitializeDpc), EXP("nt", KeInitializeThreadedDpc), EXP("nt", KeInsertQueueDpc),
    EXP("nt", KeSetImportanceDpc), EXP("nt", KeSetTargetProcessorDpc), EXP("nt", KeRemoveQueueDpc), EXP("nt", KeFlushQueuedDpcs),
    EXP("nt", KeInitializeTimer), EXP("nt", KeInitializeTimerEx), EXP("nt", KeCancelTimer),
    EXP("nt", KeSetTimer), EXP("nt", KeSetTimerEx),
    EXP("nt", KeQuerySystemTime), EXP("nt", KeQueryInterruptTime), EXP("nt", KeQueryTimeIncrement),
    EXP("nt", ExSetTimerResolution), EXPD("nt", "KeTickCount", &KeTickCount),
    EXP("nt", KeQueryActiveProcessorCount), EXP("nt", KeQueryActiveProcessors), EXP("nt", KeQueryMaximumProcessorCountEx),
    EXP("nt", KeQueryLogicalProcessorRelationship), EXP("nt", KeSetSystemAffinityThread), EXP("nt", KeSetPriorityThread),
    EXP("nt", KeGetCurrentThread), EXP("nt", KeInvalidateAllCaches),
    EXP("nt", KeSaveFloatingPointState), EXP("nt", KeRestoreFloatingPointState),
    EXP("nt", KeInitializeApc), EXP("nt", KeInsertQueueApc), EXP("nt", KeStackAttachProcess), EXP("nt", KeUnstackDetachProcess),
    EXPD("nt", "KiBugCheckData", KiBugCheckData), EXP("nt", KeBugCheckEx),
    EXP("nt", KeRegisterBugCheckReasonCallback), EXP("nt", KeDeregisterBugCheckReasonCallback),
    EXP("nt", PsCreateSystemThread), EXP("nt", PsTerminateSystemThread), EXP("nt", PsGetCurrentProcessId),
    EXP("nt", PsGetCurrentThreadId), EXP("nt", IoGetCurrentProcess), EXP("nt", PsGetProcessId),
    EXP("nt", PsGetProcessCreateTimeQuadPart), EXP("nt", PsLookupProcessByProcessId), EXP("nt", PsGetVersion),
    EXP("nt", PsReferencePrimaryToken), EXP("nt", PsDereferencePrimaryToken), EXP("nt", PsReferenceImpersonationToken),
    EXP("nt", PsDereferenceImpersonationToken), EXP("nt", PsSetCreateProcessNotifyRoutineEx),
    EXP("nt", PsSetCreateThreadNotifyRoutine), EXP("nt", PsRemoveCreateThreadNotifyRoutine),
    EXP("nt", PsSetLoadImageNotifyRoutine), EXP("nt", PsRemoveLoadImageNotifyRoutine),
    EXP("nt", ExAllocatePoolWithTag), EXP("nt", ExAllocatePoolWithQuotaTag), EXP("nt", ExFreePoolWithTag),
    EXP("nt", ExInitializeLookasideListEx), EXP("nt", ExDeleteLookasideListEx),
    EXP("nt", ExfInterlockedInsertTailList), EXP("nt", ExfInterlockedRemoveHeadList),
    EXP("nt", InterlockedPopEntrySList), EXP("nt", InterlockedPushEntrySList),
    EXP("nt", CmRegisterCallbackEx), EXP("nt", CmUnRegisterCallback), EXP("nt", EtwRegister), EXP("nt", EtwUnregister),
    EXP("nt", EtwWrite), EXP("nt", ExCreateCallback), EXP("nt", ExRegisterCallback), EXP("nt", ExUnregisterCallback),
    EXP("nt", ExUuidCreate), EXP("ksecdd", BCryptGenRandom), EXP("nt", RtlRandomEx),
    EXPD("nt", "KdDebuggerEnabled", &KdDebuggerEnabled), EXP("nt", KdRefreshDebuggerNotPresent),
    EXP("nt", DbgPrintEx), EXP("nt", vDbgPrintEx), EXP("nt", _purecall),
    { 0, 0, 0 }
};

/* ------------------------------------------------------------- lookup -- */
extern const nt_export_t nt_exports_rtl[], nt_exports_io[], nt_exports_reg[];
static const nt_export_t *const tables[] = { nt_exports_core, nt_exports_rtl, nt_exports_io, nt_exports_reg };

#define MAXMISS 128
static const char *missing[MAXMISS];
static int nmissing;

void *nh_nt_lookup(const char *module, const char *name, int *is_stub)
{
    (void)module;
    for (u32 t = 0; t < sizeof tables / sizeof tables[0]; t++)
        for (const nt_export_t *e = tables[t]; e->name; e++)
            if (!nh_strcmp(e->name, name)) { if (is_stub) *is_stub = 0; return e->fn; }
    if (is_stub) *is_stub = 1;
    if (nmissing < MAXMISS) {
        char *c = plat_alloc(nh_strlen(name) + 1);
        if (c) { nh_strcpy0(c, name, nh_strlen(name) + 1); missing[nmissing++] = c; }
    }
    return nt_make_stub(module, name);
}
void *nt_find_export(const char *name)
{
    for (u32 t = 0; t < sizeof tables / sizeof tables[0]; t++)
        for (const nt_export_t *e = tables[t]; e->name; e++)
            if (!nh_strcmp(e->name, name)) return e->fn;
    return NULL;
}
int nh_nt_missing_count(void) { return nmissing; }
const char *nh_nt_missing(int i) { return i >= 0 && i < nmissing ? missing[i] : ""; }

/* every function NVHost does not provide becomes a stub that stops the
 * run with its name -- so a missing piece is reported, never guessed */
#define NSTUB 160
static const char *stub_name[NSTUB];
static int nstub;
static void stub_hit(int i)
{
    char m[120];
    nh_snprintf(m, sizeof m, "the driver called %s, which NVHost does not provide yet", i < nstub ? stub_name[i] : "?");
    nh_abort(m);
}
#define S1(n) static void NTAPI stub##n(void) { stub_hit(n); }
#define S10(a) S1(a##0) S1(a##1) S1(a##2) S1(a##3) S1(a##4) S1(a##5) S1(a##6) S1(a##7) S1(a##8) S1(a##9)
S10() S10(1) S10(2) S10(3) S10(4) S10(5) S10(6) S10(7) S10(8) S10(9) S10(10) S10(11) S10(12) S10(13) S10(14) S10(15)
#define R1(n) (void *)stub##n,
#define R10(a) R1(a##0) R1(a##1) R1(a##2) R1(a##3) R1(a##4) R1(a##5) R1(a##6) R1(a##7) R1(a##8) R1(a##9)
static void *const stubs[NSTUB] = { R10() R10(1) R10(2) R10(3) R10(4) R10(5) R10(6) R10(7) R10(8) R10(9) R10(10) R10(11) R10(12) R10(13) R10(14) R10(15) };

void *nt_make_stub(const char *module, const char *name)
{
    (void)module;
    for (int i = 0; i < nstub; i++) if (!nh_strcmp(stub_name[i], name)) return stubs[i];
    if (nstub >= NSTUB) return stubs[NSTUB - 1];
    char *c = plat_alloc(nh_strlen(name) + 1);
    if (!c) return stubs[NSTUB - 1];
    nh_strcpy0(c, name, nh_strlen(name) + 1);
    stub_name[nstub] = c;
    return stubs[nstub++];
}

/* ---------------------------------------------------------------- init -- */
void nh_nt_init(void)
{
    t0_ms = plat_ms();
    if (!nh_kpcr) nh_kpcr = nh_alloc_aligned(0x2000, 4096);
    u8 *k = nh_kpcr;
    FIELD(k, 0x00, u32) = 0xFFFFFFFFu;        /* NtTib.ExceptionList: end   */
    FIELD(k, 0x18, u32) = (u32)k;             /* NtTib.Self                 */
    FIELD(k, 0x1C, u32) = (u32)k;             /* SelfPcr                    */
    FIELD(k, 0x20, u32) = (u32)k + 0x120;     /* Prcb                       */
    FIELD(k, 0x24, u8)  = 0;                  /* Irql                       */
    FIELD(k, 0x34, u32) = 0;
    FIELD(k, 0x51, u8)  = 0;                  /* Number                     */
    nh_memset(&main_thread_store, 0, sizeof main_thread_store);
    main_thread_store.magic = 0x54485244u; main_thread_store.state = 1; main_thread_store.id = 4;
    ((DISP_HDR *)main_thread_store.kthread)->Type = DO_THREAD;
    FIELD(main_thread_store.kthread, 0x150, u32) = (u32)fake_process;
    ((DISP_HDR *)fake_process)->Type = DO_PROCESS;
    set_current(&main_thread_store);
    nh_irql = 0;
    tick_update();
    if (!plat_set_fs(k)) nh_log("  [warn] no FS segment: drivers that use SEH will not work");
}
