/* wl_fault.c -- hardware exceptions for Windows programs (kernel api 38).
 *
 * On Windows a CPU fault (access violation, divide by zero, int3, an
 * illegal instruction) becomes a structured exception: the program's own
 * __try/__except handlers and C++ runtimes get to see it first, and only
 * an unhandled one ends the program.  PicoOS hands the fault to WinLite
 * (api->fault_hook); this file turns it into an EXCEPTION_RECORD and an
 * x86 CONTEXT, walks the SEH chain at fs:[0] and either resumes the
 * program with the (possibly changed) CONTEXT or reports cleanly which
 * exception stopped it and where - instead of the whole WinLite window
 * vanishing. */
#include "wl.h"

typedef u32 (*seh_fn)(u32 *rec, u32 *frame, u8 *ctx, void *disp);

/* entered by the kernel with EAX = its u32 ctx[20], on the faulting stack */
__asm__(".text\n.globl wl_fault_entry\nwl_fault_entry:\n"
        "  andl $-16, %esp\n  subl $12, %esp\n  pushl %eax\n  call wl_on_fault\n  hlt\n");
extern void wl_fault_entry(void);

/* load an x86 CONTEXT and continue there */
__asm__(".text\n.globl wl_ctx_resume\nwl_ctx_resume:\n"
        "  movl 4(%esp), %eax\n"
        "  movl 196(%eax), %ecx\n  subl $12, %ecx\n"
        "  movl 184(%eax), %edx\n  movl %edx, 8(%ecx)\n"      /* eip    */
        "  movl 192(%eax), %edx\n  movl %edx, 4(%ecx)\n"      /* eflags */
        "  movl 176(%eax), %edx\n  movl %edx, 0(%ecx)\n"      /* eax    */
        "  movl 164(%eax), %ebx\n  movl 160(%eax), %esi\n  movl 156(%eax), %edi\n"
        "  movl 180(%eax), %ebp\n  movl 168(%eax), %edx\n"
        "  movl %ecx, %esp\n  movl 172(%eax), %ecx\n"
        "  popl %eax\n  popfl\n  ret\n");
extern void wl_ctx_resume(u8 *ctx) __attribute__((noreturn));

/* vectored handlers (AddVectoredExceptionHandler): run before the SEH chain */
static struct { u32 fn; int used; } veh[16];
u32 wl_veh_add(u32 first, u32 fn)
{
    for (int i = 0; i < 16; i++) if (!veh[i].used) {
        if (first && i) {                                   /* keep order: first = call it first */
            for (int j = i; j > 0; j--) veh[j] = veh[j - 1];
            i = 0;
        }
        veh[i].fn = fn; veh[i].used = 1;
        return (u32)&veh[i] ^ 0x5EED0000u ^ fn;            /* opaque cookie */
    }
    return 0;
}
u32 wl_veh_remove(u32 h)
{
    for (int i = 0; i < 16; i++) if (veh[i].used && ((u32)&veh[i] ^ 0x5EED0000u ^ veh[i].fn) == h) {
        for (int j = i; j < 15; j++) veh[j] = veh[j + 1];
        veh[15].used = 0;
        return 1;
    }
    return 0;
}
void wl_veh_reset(void) { memset(veh, 0, sizeof veh); }
static u32 *kctx;              /* the kernel's buffer: [15] = busy */
static int  depth;
static u32  last_ms;

static const char *exc_text(u32 code)
{
    switch (code) {
    case 0xC0000005: return "access violation (bad memory address)";
    case 0xC0000094: return "integer divide by zero";
    case 0xC0000095: return "integer overflow";
    case 0x80000003: return "breakpoint (int3: the program stopped itself on purpose, usually a failed internal check)";
    case 0x80000004: return "single step";
    case 0xC000001D: return "illegal instruction (a CPU feature this PC or WinLite does not have)";
    case 0xC00000FD: return "stack overflow";
    case 0xC0000090: return "floating-point error";
    case 0x80000002: return "misaligned data";
    }
    return "CPU exception";
}

static void where(u32 eip, char *out, int max)
{
    for (wl_module_t *m = wl_modules; m; m = m->next) {
        if (m->builtin || !m->base) continue;
        if (eip >= (u32)m->base && eip < (u32)m->base + m->size) {
            wl_snprintf(out, (size_t)max, "%s+0x%x", m->name, eip - (u32)m->base);
            return;
        }
    }
    wl_snprintf(out, (size_t)max, "0x%08x", eip);
}

__attribute__((used)) void wl_on_fault(u32 *kc)
{
    u32 c[20];
    for (int i = 0; i < 20; i++) c[i] = kc[i];
    kctx = kc;
    u32 now = api->ms();
    if (now - last_ms > 2000) depth = 0;
    last_ms = now;
    if (++depth > 16) {                          /* faulting again and again: give up */
        kc[15] = 0;
        char w[48]; where(c[2], w, sizeof w);
        char m[200];
        wl_snprintf(m, sizeof m, "The program keeps faulting (%s at %s); it was stopped.", exc_text(0xC0000005), w);
        wl_fatal(m);
    }

    u32 code;
    switch (c[0]) {
    case 0:  code = 0xC0000094; break;
    case 1:  code = 0x80000004; break;
    case 3:  code = 0x80000003; c[2] -= 1; break;     /* Windows reports the int3 itself */
    case 4:  code = 0xC0000095; break;
    case 6:  code = 0xC000001D; break;
    case 12: code = 0xC00000FD; break;
    case 16: case 19: code = 0xC0000090; break;
    case 17: code = 0x80000002; break;
    default: code = 0xC0000005; break;               /* 13 GP, 14 page fault */
    }

    u32 rec[20];
    memset(rec, 0, sizeof rec);
    rec[0] = code; rec[3] = c[2];
    if (code == 0xC0000005) {
        rec[4] = 2;
        rec[5] = c[0] == 14 ? ((c[1] & 2) ? 1 : 0) : 0;   /* 0 read, 1 write */
        rec[6] = c[0] == 14 ? c[12] : 0xFFFFFFFF;
    }
    static u8 ctx[720] __attribute__((aligned(16)));
    memset(ctx, 0, sizeof ctx);
    u32 *x = (u32 *)ctx;
    x[0] = 0x10007;                                  /* CONTEXT_FULL */
    x[156 / 4] = c[8];  x[160 / 4] = c[7];  x[164 / 4] = c[4];  x[168 / 4] = c[6];
    x[172 / 4] = c[5];  x[176 / 4] = c[3];  x[180 / 4] = c[9];  x[184 / 4] = c[2];
    x[188 / 4] = c[13]; x[192 / 4] = c[11]; x[196 / 4] = c[10];
    {
        u16 sel; __asm__ volatile("mov %%ds, %0" : "=r"(sel)); x[152 / 4] = sel; x[148 / 4] = sel; x[200 / 4] = sel;
        __asm__ volatile("mov %%fs, %0" : "=r"(sel)); x[144 / 4] = sel;
        __asm__ volatile("mov %%gs, %0" : "=r"(sel)); x[140 / 4] = sel;
    }
    {
        char w[48]; where(c[2], w, sizeof w);
        char t[160];
        wl_snprintf(t, sizeof t, "WL fault %08x at %s esp=%x cr2=%x\r\n", code, w, c[10], c[12]);
        wl_trace_text(t);
    }
    kc[15] = 0;                                      /* handlers may fault again */

    {
        u32 ptrs[2] = { (u32)rec, (u32)ctx };
        for (int i = 0; i < 16 && veh[i].used; i++)
            if ((s32)((u32 (WINAPI *)(u32 *))veh[i].fn)(ptrs) == -1) wl_ctx_resume(ctx);   /* EXCEPTION_CONTINUE_EXECUTION */
    }
    /* the SEH chain at fs:[0], like Windows */
    u32 *frame = *(u32 **)wl_teb();
    for (int n = 0; frame && (u32)frame != 0xFFFFFFFF && n < 64; n++) {
        if ((u32)frame & 3) break;
        u32 r = ((seh_fn)frame[1])(rec, frame, ctx, 0);
        if (r == 0) { depth = depth > 0 ? depth : 0; wl_ctx_resume(ctx); }   /* ExceptionContinueExecution */
        frame = (u32 *)frame[0];
    }
    if (wl_proc.filter) {
        u32 ptrs[2] = { (u32)rec, (u32)ctx };
        u32 r = ((u32 (WINAPI *)(u32 *))wl_proc.filter)(ptrs);
        if (r == 0xFFFFFFFF) wl_ctx_resume(ctx);
    }
    char w[48]; where(c[2], w, sizeof w);
    char m[300];
    if (code == 0xC0000005 && c[0] == 14)
        wl_snprintf(m, sizeof m, "The program stopped: %s at %s (it tried to %s address 0x%08x).",
                    exc_text(code), w, (c[1] & 2) ? "write" : "read", c[12]);
    else
        wl_snprintf(m, sizeof m, "The program stopped: %s at %s.", exc_text(code), w);
    wl_fatal(m);
}

void wl_fault_init(void)
{
    if (api->version >= 38 && api->fault_hook) api->fault_hook((u32)wl_fault_entry);
}
