/*
 * WinLite - pipes (from scratch)
 *
 * Named pipes (CreateNamedPipe / CreateFile("\\.\pipe\name") /
 * ConnectNamedPipe / CallNamedPipe / TransactNamedPipe ...) and anonymous
 * pipes (CreatePipe) between the threads of one WinLite program.  Each
 * pipe instance has two byte queues, one per direction.  Message-mode pipes
 * keep message boundaries.  Blocking calls let the other guest threads run
 * while they wait; overlapped calls complete at once when they can, signal
 * the OVERLAPPED event and otherwise wait like a blocking call.
 */
#include "wl.h"

#define A(n) static u32 WINAPI n

enum { PIPE_Q = 65536 };
typedef struct {
    u8  *b; u32 head, len;               /* ring buffer */
    u32  msg[64]; int nmsg;              /* message lengths (message mode) */
} pq_t;
typedef struct pipe {
    struct pipe *next;
    char name[96];                       /* lower case, "" for anonymous */
    int  msgmode, readmsg;
    int  server_open, client_open, connected, ever_connected;
    u32  connect_event;                  /* overlapped ConnectNamedPipe */
    u32  *connect_ov;
    pq_t to_client, to_server;
} pipe_t;
typedef struct { pipe_t *p; int server; } pend_t;

static pipe_t *pipes;
void wl_pipe_reset(void) { pipes = 0; }      /* the program's memory is gone with it */

static void q_init(pq_t *q) { q->b = wl_alloc(PIPE_Q); q->head = q->len = 0; q->nmsg = 0; }
static u32 q_put(pq_t *q, const u8 *d, u32 n, int msg)
{
    if (!q->b) return 0;
    u32 room = PIPE_Q - q->len;
    if (n > room) n = room;
    for (u32 i = 0; i < n; i++) q->b[(q->head + q->len + i) % PIPE_Q] = d[i];
    q->len += n;
    if (msg && q->nmsg < 64) q->msg[q->nmsg++] = n;
    return n;
}
/* take up to n bytes; in message mode at most the current message.
 * *more = bytes of the message that did not fit (ERROR_MORE_DATA) */
static u32 q_get(pq_t *q, u8 *d, u32 n, int msg, u32 *more, int peek)
{
    u32 avail = q->len;
    if (msg && q->nmsg) avail = q->msg[0];
    u32 k = n < avail ? n : avail;
    for (u32 i = 0; i < k; i++) if (d) d[i] = q->b[(q->head + i) % PIPE_Q];
    if (more) *more = avail - k;
    if (!peek) {
        q->head = (q->head + k) % PIPE_Q; q->len -= k;
        if (msg && q->nmsg) {
            q->msg[0] -= k;
            if (!q->msg[0]) { for (int i = 1; i < q->nmsg; i++) q->msg[i - 1] = q->msg[i]; q->nmsg--; }
        }
    }
    return k;
}

static void lower_name(char *o, const char *n, int max)
{
    int k = 0;
    for (; *n && k < max - 1; n++) { char c = *n; if (c == '/') c = '\\'; o[k++] = (char)wl_tolower((u8)c); }
    o[k] = 0;
}
int wl_is_pipe_name(const char *n)
{
    return n && (n[0] == '\\' || n[0] == '/') && (n[1] == '\\' || n[1] == '/') && n[2] == '.' &&
           (n[3] == '\\' || n[3] == '/') && !wl_strnicmp(n + 4, "pipe", 4) && (n[8] == '\\' || n[8] == '/');
}

static pipe_t *new_pipe(const char *name, int msgmode)
{
    pipe_t *p = wl_alloc(sizeof *p);
    if (!p) return 0;
    memset(p, 0, sizeof *p);
    if (name) lower_name(p->name, name, sizeof p->name);
    p->msgmode = msgmode; p->readmsg = msgmode;
    q_init(&p->to_client); q_init(&p->to_server);
    if (!p->to_client.b || !p->to_server.b) return 0;
    p->server_open = 1;
    p->next = pipes; pipes = p;
    return p;
}
static void maybe_free(pipe_t *p)
{
    if (p->server_open || p->client_open) return;
    for (pipe_t **pp = &pipes; *pp; pp = &(*pp)->next)
        if (*pp == p) { *pp = p->next; break; }
    wl_free(p->to_client.b); wl_free(p->to_server.b); wl_free(p);
}
static u32 new_end(pipe_t *p, int server)
{
    pend_t *e = wl_alloc(sizeof *e);
    if (!e) return 0;
    e->p = p; e->server = server;
    return wl_handle_new(HT_PIPE, e);
}
static pend_t *end_of(u32 h) { return wl_handle_get(h, HT_PIPE); }

static void wait_a_bit(void) { wl_yield(); api->sleep(1); }

static void complete_ov(u32 *ov, u32 status, u32 bytes)
{
    if (!ov) return;
    ov[0] = status; ov[1] = bytes;          /* Internal, InternalHigh */
    if (ov[4]) wl_set_event(ov[4] & ~1u, 1);
}

/* ------------------------------------------------ called by kernel32 -- */
/* CreateFile("\\.\pipe\name"): connect to a waiting instance */
u32 wl_pipe_open(const char *name)
{
    char n[96]; lower_name(n, name, sizeof n);
    int busy = 0;
    for (pipe_t *p = pipes; p; p = p->next) {
        if (!p->name[0] || wl_strcmp(p->name, n) || !p->server_open) continue;
        if (p->connected || p->client_open) { busy = 1; continue; }
        p->connected = p->ever_connected = 1; p->client_open = 1;
        if (p->connect_ov) { complete_ov(p->connect_ov, 0, 0); p->connect_ov = 0; }
        if (p->connect_event) { wl_set_event(p->connect_event, 1); p->connect_event = 0; }
        wl_set_error(0);
        return new_end(p, 0);
    }
    wl_set_error(busy ? 231 : 2);            /* ERROR_PIPE_BUSY / FILE_NOT_FOUND */
    return 0xFFFFFFFF;
}

int wl_pipe_read(u32 h, void *buf, u32 n, u32 *got, u32 *ov)
{
    pend_t *e = end_of(h);
    if (got) *got = 0;
    if (!e) { wl_set_error(6); return 0; }
    pipe_t *p = e->p;
    pq_t *q = e->server ? &p->to_server : &p->to_client;
    for (;;) {
        if (q->len) break;
        int other = e->server ? p->client_open : p->server_open;
        if (e->server && !p->ever_connected) { wl_set_error(536); return 0; }   /* ERROR_PIPE_LISTENING */
        if (!other) { wl_set_error(109); complete_ov(ov, 0xC000014B, 0); return 0; }   /* ERROR_BROKEN_PIPE */
        wait_a_bit();
    }
    u32 more = 0;
    u32 k = q_get(q, buf, n, p->readmsg, &more, 0);
    if (got) *got = k;
    if (more) { wl_set_error(234); complete_ov(ov, 0x80000005, k); return 0; }   /* ERROR_MORE_DATA */
    wl_set_error(0);
    complete_ov(ov, 0, k);
    return 1;
}

int wl_pipe_write(u32 h, const void *buf, u32 n, u32 *put, u32 *ov)
{
    pend_t *e = end_of(h);
    if (put) *put = 0;
    if (!e) { wl_set_error(6); return 0; }
    pipe_t *p = e->p;
    pq_t *q = e->server ? &p->to_client : &p->to_server;
    int other = e->server ? p->client_open : p->server_open;
    if (e->server && !p->connected) { wl_set_error(p->ever_connected ? 232 : 536); return 0; }
    if (!other) { wl_set_error(232); return 0; }                 /* ERROR_NO_DATA: pipe is being closed */
    u32 done = 0;
    const u8 *d = buf;
    while (done < n) {
        u32 k = q_put(q, d + done, n - done, 0);
        done += k;
        if (done < n) {
            other = e->server ? p->client_open : p->server_open;
            if (!other) break;
            wait_a_bit();                                        /* reader makes room */
        }
    }
    if (p->msgmode && q->nmsg < 64) q->msg[q->nmsg++] = done;
    if (put) *put = done;
    wl_set_error(0);
    complete_ov(ov, 0, done);
    return 1;
}

void wl_pipe_close(void *obj)
{
    pend_t *e = obj;
    if (!e) return;
    pipe_t *p = e->p;
    if (e->server) { p->server_open = 0; p->connected = 0; }
    else { p->client_open = 0; p->connected = 0; }
    maybe_free(p);
    wl_free(e);
}

/* ------------------------------------------------------------ exports -- */
static u32 create_named(const char *name, u32 open_mode, u32 pipe_mode)
{
    if (!wl_is_pipe_name(name)) { wl_set_error(123); return 0xFFFFFFFF; }   /* ERROR_INVALID_NAME */
    char n[96]; lower_name(n, name, sizeof n);
    if (open_mode & 0x00080000u)                                 /* FILE_FLAG_FIRST_PIPE_INSTANCE */
        for (pipe_t *p = pipes; p; p = p->next)
            if (p->name[0] && !wl_strcmp(p->name, n) && p->server_open) { wl_set_error(5); return 0xFFFFFFFF; }
    pipe_t *p = new_pipe(name, (pipe_mode & 4) != 0);            /* PIPE_TYPE_MESSAGE */
    if (!p) { wl_set_error(8); return 0xFFFFFFFF; }
    p->readmsg = (pipe_mode & 2) != 0;                           /* PIPE_READMODE_MESSAGE */
    wl_set_error(0);
    return new_end(p, 1);
}
A(p_CreateNamedPipeA)(const char *name, u32 om, u32 pm, u32 maxi, u32 outsz, u32 insz, u32 to, void *sa)
{
    (void)maxi; (void)outsz; (void)insz; (void)to; (void)sa;
    return create_named(name, om, pm);
}
A(p_CreateNamedPipeW)(const WCHAR *name, u32 om, u32 pm, u32 maxi, u32 outsz, u32 insz, u32 to, void *sa)
{
    (void)maxi; (void)outsz; (void)insz; (void)to; (void)sa;
    char n[200]; wl_w2a(name, -1, n, sizeof n);
    return create_named(n, om, pm);
}
A(p_CreatePipe)(u32 *rd, u32 *wr, void *sa, u32 size)
{
    (void)sa; (void)size;
    pipe_t *p = new_pipe(0, 0);
    if (!p) { wl_set_error(8); return 0; }
    p->connected = p->ever_connected = 1; p->client_open = 1;
    /* the read end is the server's, the write end the client's: data flows client -> server */
    *rd = new_end(p, 1); *wr = new_end(p, 0);
    return 1;
}
A(p_ConnectNamedPipe)(u32 h, u32 *ov)
{
    pend_t *e = end_of(h);
    if (!e || !e->server) { wl_set_error(6); return 0; }
    pipe_t *p = e->p;
    if (p->connected) { wl_set_error(535); complete_ov(ov, 0, 0); return 0; }   /* ERROR_PIPE_CONNECTED */
    if (p->ever_connected && !p->client_open) { wl_set_error(232); return 0; }  /* must Disconnect first */
    if (ov) {
        ov[0] = 0x103;                                           /* STATUS_PENDING */
        if (ov[4]) wl_set_event(ov[4] & ~1u, 0);
        p->connect_ov = ov;
        wl_set_error(997);                                       /* ERROR_IO_PENDING */
        return 0;
    }
    while (!p->connected) wait_a_bit();
    wl_set_error(0);
    return 1;
}
A(p_DisconnectNamedPipe)(u32 h)
{
    pend_t *e = end_of(h);
    if (!e || !e->server) { wl_set_error(6); return 0; }
    pipe_t *p = e->p;
    p->connected = 0; p->ever_connected = 0;
    p->to_client.len = p->to_server.len = 0; p->to_client.nmsg = p->to_server.nmsg = 0;
    if (p->client_open) p->client_open = 0;                      /* the client end is now broken */
    return 1;
}
A(p_SetNamedPipeHandleState)(u32 h, u32 *mode, u32 *cnt, u32 *to)
{
    (void)cnt; (void)to;
    pend_t *e = end_of(h);
    if (!e) { wl_set_error(6); return 0; }
    if (mode) e->p->readmsg = (*mode & 2) != 0;
    return 1;
}
A(p_GetNamedPipeHandleStateW)(u32 h, u32 *state, u32 *inst, u32 *cnt, u32 *to, WCHAR *user, u32 un)
{
    (void)cnt; (void)to;
    pend_t *e = end_of(h);
    if (!e) { wl_set_error(6); return 0; }
    if (state) *state = e->p->readmsg ? 2 : 0;
    if (inst) *inst = 1;
    if (user && un) user[0] = 0;
    return 1;
}
A(p_GetNamedPipeInfo)(u32 h, u32 *flags, u32 *outsz, u32 *insz, u32 *maxi)
{
    pend_t *e = end_of(h);
    if (!e) { wl_set_error(6); return 0; }
    if (flags) *flags = (e->server ? 1 : 0) | (e->p->msgmode ? 4 : 0);
    if (outsz) *outsz = PIPE_Q;
    if (insz) *insz = PIPE_Q;
    if (maxi) *maxi = 255;
    return 1;
}
A(p_PeekNamedPipe)(u32 h, void *buf, u32 n, u32 *rd, u32 *avail, u32 *left)
{
    pend_t *e = end_of(h);
    if (rd) *rd = 0;
    if (avail) *avail = 0;
    if (left) *left = 0;
    if (!e) { wl_set_error(6); return 0; }
    pipe_t *p = e->p;
    pq_t *q = e->server ? &p->to_server : &p->to_client;
    int other = e->server ? p->client_open : p->server_open;
    if (!q->len && !other && p->ever_connected) { wl_set_error(109); return 0; }
    u32 more = 0;
    u32 k = q_get(q, buf, buf ? n : 0, p->readmsg, &more, 1);
    if (rd) *rd = k;
    if (avail) *avail = q->len;
    if (left) *left = more;
    return 1;
}
A(p_TransactNamedPipe)(u32 h, void *in, u32 inl, void *out, u32 outl, u32 *got, u32 *ov)
{
    u32 put;
    if (got) *got = 0;
    if (!wl_pipe_write(h, in, inl, &put, 0)) return 0;
    return (u32)wl_pipe_read(h, out, outl, got, ov);
}
static u32 call_named(const char *name, void *in, u32 inl, void *out, u32 outl, u32 *got, u32 to)
{
    u32 start = api->ms();
    u32 h;
    for (;;) {
        h = wl_pipe_open(name);
        if (h != 0xFFFFFFFF) break;
        if (wl_get_error() != 231 || (to != 0xFFFFFFFF && api->ms() - start > (to ? to : 50))) return 0;
        wait_a_bit();
    }
    pend_t *e = end_of(h);
    e->p->readmsg = 1;
    u32 r = p_TransactNamedPipe(h, in, inl, out, outl, got, 0);
    wl_handle_close(h);
    return r;
}
A(p_CallNamedPipeA)(const char *n, void *in, u32 inl, void *out, u32 outl, u32 *got, u32 to)
{ return call_named(n, in, inl, out, outl, got, to); }
A(p_CallNamedPipeW)(const WCHAR *n, void *in, u32 inl, void *out, u32 outl, u32 *got, u32 to)
{ char a[200]; wl_w2a(n, -1, a, sizeof a); return call_named(a, in, inl, out, outl, got, to); }
static u32 wait_named(const char *name, u32 to)
{
    char n[96]; lower_name(n, name, sizeof n);
    u32 start = api->ms();
    for (;;) {
        int exists = 0;
        for (pipe_t *p = pipes; p; p = p->next) {
            if (!p->name[0] || wl_strcmp(p->name, n) || !p->server_open) continue;
            exists = 1;
            if (!p->connected && !p->client_open) return 1;
        }
        if (!exists) { wl_set_error(2); return 0; }
        u32 lim = to == 0 ? 50 : to;                             /* NMPWAIT_USE_DEFAULT_WAIT */
        if (to != 0xFFFFFFFF && api->ms() - start >= lim) { wl_set_error(121); return 0; }   /* ERROR_SEM_TIMEOUT */
        wait_a_bit();
    }
}
A(p_WaitNamedPipeA)(const char *n, u32 to) { return wait_named(n, to); }
A(p_WaitNamedPipeW)(const WCHAR *n, u32 to) { char a[200]; wl_w2a(n, -1, a, sizeof a); return wait_named(a, to); }
A(p_GetNamedPipeClientProcessId)(u32 h, u32 *id) { if (!end_of(h)) { wl_set_error(6); return 0; } if (id) *id = 0x42; return 1; }
A(p_ImpersonateNamedPipeClient)(u32 h) { if (!end_of(h)) { wl_set_error(6); return 0; } return 1; }   /* one user: already that user */

/* every WinLite I/O finishes inside the call: the OVERLAPPED already holds the result */
A(p_GetOverlappedResult)(u32 h, u32 *ov, u32 *got, u32 wait)
{
    (void)h;
    if (!ov) { wl_set_error(87); return 0; }
    while (ov[0] == 0x103 && wait) wait_a_bit();               /* a pending ConnectNamedPipe */
    if (ov[0] == 0x103) { wl_set_error(996); return 0; }        /* ERROR_IO_INCOMPLETE */
    if (got) *got = ov[1];
    switch (ov[0]) {
    case 0: return 1;
    case 0x80000005: wl_set_error(234); return 0;
    case 0xC000014B: wl_set_error(109); return 0;
    case 0xC0000011: wl_set_error(38); return 0;
    default: wl_set_error(31); return 0;
    }
}
A(p_GetOverlappedResultEx)(u32 h, u32 *ov, u32 *got, u32 ms, u32 alertable)
{
    (void)alertable;
    if (!ov) { wl_set_error(87); return 0; }
    u32 start = api->ms();
    while (ov[0] == 0x103 && (ms == 0xFFFFFFFF || api->ms() - start < ms)) wait_a_bit();
    if (ov[0] == 0x103) { wl_set_error(ms ? 258 : 996); return 0; }   /* WAIT_TIMEOUT / IO_INCOMPLETE */
    return p_GetOverlappedResult(h, ov, got, 0);
}
#define E(n, f) { n, (void *)f }
const wl_export_t wl_exp_pipe[] = {
    E("CreateNamedPipeA", p_CreateNamedPipeA), E("CreateNamedPipeW", p_CreateNamedPipeW), E("CreatePipe", p_CreatePipe),
    E("ConnectNamedPipe", p_ConnectNamedPipe), E("DisconnectNamedPipe", p_DisconnectNamedPipe),
    E("SetNamedPipeHandleState", p_SetNamedPipeHandleState), E("GetNamedPipeHandleStateW", p_GetNamedPipeHandleStateW),
    E("GetNamedPipeInfo", p_GetNamedPipeInfo), E("PeekNamedPipe", p_PeekNamedPipe), E("TransactNamedPipe", p_TransactNamedPipe),
    E("CallNamedPipeA", p_CallNamedPipeA), E("CallNamedPipeW", p_CallNamedPipeW),
    E("WaitNamedPipeA", p_WaitNamedPipeA), E("WaitNamedPipeW", p_WaitNamedPipeW),
    E("GetNamedPipeClientProcessId", p_GetNamedPipeClientProcessId), E("GetNamedPipeServerProcessId", p_GetNamedPipeClientProcessId),
    E("ImpersonateNamedPipeClient", p_ImpersonateNamedPipeClient),
    E("GetOverlappedResult", p_GetOverlappedResult), E("GetOverlappedResultEx", p_GetOverlappedResultEx),
    { 0, 0 }
};
