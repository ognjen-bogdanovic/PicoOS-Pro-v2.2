/* wl_bat.c -- WinLite's batch file interpreter (.bat / .cmd) and the
 * command line behind system(), CreateProcess and the Command Prompt.
 *
 * Supported: @, echo [on|off|.], rem / ::, set (plain, /a arithmetic,
 * /p prompt), if [/i] [not] (errorlevel n | exist f | defined v | a==b |
 * a op b), if/else with ( ) blocks, for %%v in (list) do, goto / :label /
 * :eof, call (:label or another batch), shift, setlocal / endlocal,
 * pause, cls, title, color, ver, dir, type, del / erase, copy, ren / move,
 * cd / md / rd (one flat folder), timeout, choice, start, exit [/b] [n],
 * & && ||, > >> redirection of built-in output, %var%, !var!, %var:~a,b%,
 * %0-%9, %*, %~1, %errorlevel%, %random%, %date%, %time%, %cd%.
 *
 * Programs (.exe) run one at a time: a batch file can start them, but a
 * running program cannot start another one.  Everything here uses the
 * PicoOS heap directly, because the program heap is wiped when a program
 * ends. */
#include "wl.h"

int wl_run_exe(const char *path, const char *args);

#define LINE 1024
static void *bm(u32 n) { void *p = api->malloc(n ? n : 1); if (p) memset(p, 0, n ? n : 1); return p; }
static void bf(void *p) { if (p) api->free(p); }
static char *bdup(const char *s) { size_t n = wl_strlen(s); char *d = bm((u32)n + 1); memcpy(d, s, n + 1); return d; }

/* ----------------------------------------------------- variables -- */
typedef struct { char name[32]; char *val; } var_t;
#define NVARS 96
static var_t vars[NVARS];
static var_t *saved_vars[8]; static int nsaved;
static int vars_ready;
static int errorlevel;
static int echo_on = 1;

static var_t *var_find(const char *n)
{
    for (int i = 0; i < NVARS; i++) if (vars[i].val && !wl_stricmp(vars[i].name, n)) return &vars[i];
    return 0;
}
static const char *var_get(const char *n) { var_t *v = var_find(n); return v ? v->val : 0; }
static void var_set(const char *n, const char *val)
{
    var_t *v = var_find(n);
    if (!val || !*val) { if (v) { bf(v->val); v->val = 0; } return; }
    if (!v) for (int i = 0; i < NVARS; i++) if (!vars[i].val) { v = &vars[i]; wl_strncpy0(v->name, n, 32); break; }
    if (!v) return;
    char *old = v->val;
    v->val = bdup(val);
    bf(old);
}
static void vars_init(void)
{
    if (vars_ready) return;
    vars_ready = 1;
    static const char *env[][2] = { { "PATH", "C:\\Windows\\System32;C:\\" }, { "SYSTEMROOT", "C:\\Windows" },
        { "WINDIR", "C:\\Windows" }, { "TEMP", "C:\\" }, { "TMP", "C:\\" }, { "USERNAME", "pico" },
        { "USERPROFILE", "C:\\" }, { "COMPUTERNAME", "PICOOS" }, { "OS", "Windows_NT" },
        { "PROCESSOR_ARCHITECTURE", "x86" }, { "NUMBER_OF_PROCESSORS", "1" }, { "COMSPEC", "C:\\Windows\\System32\\cmd.exe" },
        { "PATHEXT", ".COM;.EXE;.BAT;.CMD" }, { "PROMPT", "$P$G" }, { 0, 0 } };
    for (int i = 0; env[i][0]; i++) var_set(env[i][0], env[i][1]);
}
static void setlocal(void)
{
    if (nsaved >= 8) return;
    var_t *copy = bm(sizeof vars);
    for (int i = 0; i < NVARS; i++) if (vars[i].val) { copy[i] = vars[i]; copy[i].val = bdup(vars[i].val); }
    saved_vars[nsaved++] = copy;
}
static void endlocal(void)
{
    if (!nsaved) return;
    for (int i = 0; i < NVARS; i++) bf(vars[i].val);
    var_t *copy = saved_vars[--nsaved];
    memcpy(vars, copy, sizeof vars);
    bf(copy);
}

/* ------------------------------------------------------- output -- */
static char *cap; static u32 cap_n, cap_max; static int capturing, cap_null;
static void out(const char *s)
{
    size_t n = wl_strlen(s);
    if (capturing) {
        if (cap_null) return;
        if (cap_n + n + 1 > cap_max) {
            u32 nm = (cap_max ? cap_max * 2 : 4096); while (nm < cap_n + n + 1) nm *= 2;
            char *b = bm(nm); if (cap) { memcpy(b, cap, cap_n); bf(cap); } cap = b; cap_max = nm;
        }
        memcpy(cap + cap_n, s, n); cap_n += (u32)n;
        return;
    }
    /* LF -> CR LF for the console */
    const char *p = s;
    while (*p) {
        const char *nl = wl_strchr(p, '\n');
        if (!nl) { wl_con_write(p, wl_strlen(p)); break; }
        if (nl > p && nl[-1] == '\r') wl_con_write(p, (u32)(nl - p + 1));
        else { wl_con_write(p, (u32)(nl - p)); wl_con_write("\r\n", 2); }
        p = nl + 1;
    }
}
static void outf(const char *fmt, ...)
{
    char b[600];
    __builtin_va_list ap; __builtin_va_start(ap, fmt);
    wl_vsnprintf(b, sizeof b, fmt, (char *)ap);
    __builtin_va_end(ap);
    out(b);
}

/* --------------------------------------------------- script state -- */
typedef struct ctx {
    char **lines; int nlines;      /* the whole file (or 0 for a single command line) */
    int pc;
    char *args[10]; char *allargs;
    int shift;
    int exit_req, exit_b;          /* exit: leave everything; exit /b: leave this ctx */
    char goto_label[64];           /* pending goto, unwinds blocks */
    char path[64];
} ctx_t;
static int depth;

static int exec_line(ctx_t *c, const char *line);
int wl_cmd_download(const char *rest);

static const char *arg_n(ctx_t *c, int n)
{
    n += c->shift;
    if (n < 0 || n > 9) return "";
    return c->args[n] ? c->args[n] : "";
}
static void strip_quotes(char *s)
{
    size_t n = wl_strlen(s);
    if (n >= 2 && s[0] == '"' && s[n - 1] == '"') { wl_memmove(s, s + 1, n - 2); s[n - 2] = 0; }
}

/* %var% expansion; for-loop variables are substituted before this */
static void expand(ctx_t *c, const char *in, char *o, int max)
{
    int n = 0;
    #define PUT(ch) do { if (n < max - 1) o[n++] = (ch); } while (0)
    #define PUTS(str) do { const char *_s = (str); while (*_s) PUT(*_s++); } while (0)
    for (const char *p = in; *p; ) {
        if ((*p == '%' || *p == '!') && p[1]) {
            char d = *p;
            if (d == '%' && p[1] == '%') { PUT('%'); p += 2; continue; }
            if (d == '%' && p[1] >= '0' && p[1] <= '9') { PUTS(arg_n(c, p[1] - '0')); p += 2; continue; }
            if (d == '%' && p[1] == '*') { PUTS(c->allargs ? c->allargs : ""); p += 2; continue; }
            if (d == '%' && p[1] == '~') {
                const char *q = p + 2;
                while (*q && wl_isalpha((u8)*q) && !(q[0] >= '0' && q[0] <= '9')) q++;
                if (*q >= '0' && *q <= '9') {
                    char t[300]; wl_strncpy0(t, arg_n(c, *q - '0'), sizeof t); strip_quotes(t);
                    int has_n = 0, has_x = 0, has_f = 0;
                    for (const char *m = p + 2; m < q; m++) { if (*m == 'n') has_n = 1; if (*m == 'x') has_x = 1; if (*m == 'f' || *m == 'd' || *m == 'p') has_f = 1; }
                    if (has_n || has_x) {
                        char *b = wl_strrchr(t, '\\'); char *base = b ? b + 1 : t;
                        char *dot = wl_strrchr(base, '.');
                        char r[300] = "";
                        if (has_f) wl_strcat(r, "C:\\");
                        if (has_n) { wl_strncpy0(r + wl_strlen(r), base, dot && !has_x ? (size_t)(dot - base) + 1 : 260); }
                        else if (dot) wl_strcat(r, dot);
                        if (has_n && has_x) { r[0] = 0; if (has_f) wl_strcat(r, "C:\\"); wl_strcat(r, base); }
                        PUTS(r);
                    } else if (has_f) { PUTS("C:\\"); PUTS(t); }
                    else PUTS(t);
                    p = q + 1; continue;
                }
            }
            const char *e = wl_strchr(p + 1, d);
            if (e && e - p - 1 < 64 && e > p + 1) {
                char name[64]; int ln = (int)(e - p - 1);
                memcpy(name, p + 1, (size_t)ln); name[ln] = 0;
                char *colon = wl_strchr(name, ':');
                char sub[64] = "";
                if (colon) { wl_strncpy0(sub, colon + 1, 64); *colon = 0; }
                char val[512]; const char *v = var_get(name);
                char tmp[48];
                if (!v) {
                    if (!wl_stricmp(name, "ERRORLEVEL")) { wl_snprintf(tmp, sizeof tmp, "%d", errorlevel); v = tmp; }
                    else if (!wl_stricmp(name, "RANDOM")) { wl_snprintf(tmp, sizeof tmp, "%d", (int)(api->rand() & 0x7FFF)); v = tmp; }
                    else if (!wl_stricmp(name, "CD")) v = "C:\\";
                    else if (!wl_stricmp(name, "TIME") || !wl_stricmp(name, "DATE")) {
                        int y = 2026, mo = 1, dd = 1, h = 0, mi = 0, s = 0;
                        api->clock(&h, &mi, &s, &y, &mo, &dd);
                        if (!wl_stricmp(name, "TIME")) wl_snprintf(tmp, sizeof tmp, "%2d:%02d:%02d.%02d", h, mi, s, (int)(api->ms() / 10 % 100));
                        else wl_snprintf(tmp, sizeof tmp, "%02d-%02d-%04d", dd, mo, y);
                        v = tmp;
                    }
                }
                if (!v) {
                    /* an undefined %var% expands to nothing in a script, stays as is on the prompt */
                    if (!c->lines) { for (const char *k = p; k <= e; k++) PUT(*k); }
                    p = e + 1; continue;
                }
                wl_strncpy0(val, v, sizeof val);
                if (colon && sub[0] == '~') {
                    int len = (int)wl_strlen(val);
                    char *cm = wl_strchr(sub, ',');
                    int a = (int)wl_strtol(sub + 1, 0, 10), b = cm ? (int)wl_strtol(cm + 1, 0, 10) : len;
                    if (a < 0) a += len; if (a < 0) a = 0; if (a > len) a = len;
                    if (b < 0) b = len - a + b; if (b < 0) b = 0; if (a + b > len) b = len - a;
                    val[a + b] = 0;
                    PUTS(val + a);
                } else if (colon && wl_strchr(sub, '=')) {
                    char *eq = wl_strchr(sub, '='); *eq = 0;
                    const char *from = sub, *to = eq + 1;
                    size_t fl = wl_strlen(from);
                    for (char *s = val; *s; ) {
                        if (fl && !wl_strnicmp(s, from, fl)) { PUTS(to); s += fl; }
                        else PUT(*s++);
                    }
                } else PUTS(val);
                p = e + 1; continue;
            }
        }
        PUT(*p++);
    }
    o[n] = 0;
    #undef PUT
    #undef PUTS
}

/* ---------------------------------------------------------- words -- */
static const char *skip_ws(const char *s) { while (*s == ' ' || *s == '\t' || *s == ',' || *s == ';' || *s == '=') s++; return s; }
static const char *skip_sp(const char *s) { while (*s == ' ' || *s == '\t') s++; return s; }
/* next word (quotes kept) */
static const char *word(const char *s, char *w, int max)
{
    s = skip_sp(s);
    int n = 0, q = 0;
    while (*s && (q || (*s != ' ' && *s != '\t'))) { if (*s == '"') q = !q; if (n < max - 1) w[n++] = *s; s++; }
    w[n] = 0;
    return s;
}
static int is_word(const char *s, const char *w)
{
    size_t n = wl_strlen(w);
    return !wl_strnicmp(s, w, n) && (s[n] == 0 || s[n] == ' ' || s[n] == '\t' || s[n] == '.' || s[n] == '(' || s[n] == '/' || s[n] == ':' || s[n] == '"');
}
/* the end of a ( block starting at s (s points at '(') */
static const char *match_paren(const char *s)
{
    int d = 0, q = 0;
    for (; *s; s++) {
        if (*s == '"') q = !q;
        else if (!q && *s == '(') d++;
        else if (!q && *s == ')') { if (--d == 0) return s; }
        else if (!q && *s == '^' && s[1]) s++;
    }
    return 0;
}

/* run the lines of a ( ) block */
static void exec_block(ctx_t *c, const char *text)
{
    char *buf = bdup(text);
    char *p = buf;
    while (*p && !c->exit_req && !c->exit_b && !c->goto_label[0]) {
        /* one statement: up to a newline outside parentheses */
        char *s = p; int d = 0, q = 0;
        for (; *p; p++) {
            if (*p == '"') q = !q;
            else if (!q && *p == '(') d++;
            else if (!q && *p == ')') d--;
            else if (*p == '\n' && d <= 0) break;
        }
        char save = *p; *p = 0;
        exec_line(c, s);
        *p = save;
        if (*p) p++;
    }
    bf(buf);
}

/* ---------------------------------------------------- arithmetic -- */
static const char *ax;
static long a_expr(void);
static long a_prim(void)
{
    ax = skip_sp(ax);
    if (*ax == '(') { ax++; long v = a_expr(); ax = skip_sp(ax); if (*ax == ')') ax++; return v; }
    if (*ax == '-') { ax++; return -a_prim(); }
    if (*ax == '+') { ax++; return a_prim(); }
    if (*ax == '!') { ax++; return !a_prim(); }
    if (*ax == '~') { ax++; return ~a_prim(); }
    if (wl_isdigit((u8)*ax)) { char *e; long v = wl_strtol(ax, &e, 0); ax = e; return v; }
    char name[32]; int n = 0;
    while ((wl_isalnum((u8)*ax) || *ax == '_') && n < 31) name[n++] = *ax++;
    name[n] = 0;
    const char *v = var_get(name);
    return v ? wl_strtol(v, 0, 0) : 0;
}
static long a_mul(void)
{
    long v = a_prim();
    for (;;) {
        ax = skip_sp(ax);
        if (*ax == '*' && ax[1] != '=') { ax++; v *= a_prim(); }
        else if (*ax == '/' && ax[1] != '=') { ax++; long d = a_prim(); v = d ? v / d : 0; }
        else if (*ax == '%' && ax[1] != '=') { ax++; long d = a_prim(); v = d ? v % d : 0; }
        else return v;
    }
}
static long a_add(void)
{
    long v = a_mul();
    for (;;) {
        ax = skip_sp(ax);
        if (*ax == '+' && ax[1] != '=') { ax++; v += a_mul(); }
        else if (*ax == '-' && ax[1] != '=') { ax++; v -= a_mul(); }
        else return v;
    }
}
static long a_shift(void)
{
    long v = a_add();
    for (;;) {
        ax = skip_sp(ax);
        if (ax[0] == '<' && ax[1] == '<') { ax += 2; v <<= a_add(); }
        else if (ax[0] == '>' && ax[1] == '>') { ax += 2; v >>= a_add(); }
        else return v;
    }
}
static long a_bits(void)
{
    long v = a_shift();
    for (;;) {
        ax = skip_sp(ax);
        if (*ax == '&' && ax[1] != '=') { ax++; v &= a_shift(); }
        else if (*ax == '^' && ax[1] != '=') { ax++; v ^= a_shift(); }
        else if (*ax == '|' && ax[1] != '=') { ax++; v |= a_shift(); }
        else return v;
    }
}
static long a_assign(void)
{
    const char *save = ax;
    ax = skip_sp(ax);
    char name[32]; int n = 0;
    while ((wl_isalnum((u8)*ax) || *ax == '_') && n < 31 && !(n == 0 && wl_isdigit((u8)*ax))) name[n++] = *ax++;
    name[n] = 0;
    if (n) {
        const char *q = skip_sp(ax);
        char op = 0;
        if (q[0] == '=' && q[1] != '=') { op = '='; q++; }
        else if (q[1] == '=' && wl_strchr("+-*/%&|^", q[0])) { op = q[0]; q += 2; }
        if (op) {
            ax = q;
            long r = a_assign();
            const char *ov = var_get(name);
            long cur = ov ? wl_strtol(ov, 0, 0) : 0;
            switch (op) {
            case '+': r = cur + r; break; case '-': r = cur - r; break; case '*': r = cur * r; break;
            case '/': r = r ? cur / r : 0; break; case '%': r = r ? cur % r : 0; break;
            case '&': r = cur & r; break; case '|': r = cur | r; break; case '^': r = cur ^ r; break;
            }
            char t[24]; wl_snprintf(t, sizeof t, "%ld", r); var_set(name, t);
            return r;
        }
    }
    ax = save;
    return a_bits();
}
static long a_expr(void)
{
    long v = a_assign();
    while (*(ax = skip_sp(ax)) == ',') { ax++; v = a_assign(); }
    return v;
}

/* ------------------------------------------------ external programs -- */
static int find_program(const char *name, char *out_path);
/* Start another program next to the running one: the desktop opens it in
 * a new WinLite window ("winlite.pico\x01<file>\x02<arguments>"). */
int wl_spawn_window_ex(const char *file, const char *args, wl_child_t *child);
int wl_spawn_window(const char *file, const char *args) { return wl_spawn_window_ex(file, args, 0); }
int wl_spawn_window_ex(const char *file, const char *args, wl_child_t *child)
{
    char mapped[WL_PATH], s[300];
    u32 sz;
    if (!wl_map_path(file, mapped) || !wl_file_exists(mapped, &sz)) return 2;
    wl_snprintf(s, sizeof s, "winlite.pico\x01%s", mapped);
    if (!args) args = "";
    if (*args || child) {
        if (!child && wl_strlen(s) + wl_strlen(args) + 2 < 250) { wl_strcat(s, "\x02"); wl_strcat(s, args); }
        else {
            /* long command lines (installers pass ~600 characters) go through a
             * file: the launch request itself holds only ~300 characters */
            static u32 n;
            char af[48]; wl_snprintf(af, sizeof af, "WinLite/args%u_%u.txt", api->ms() & 0xFFFFF, n++);
            u32 al = wl_strlen(args);
            char *t = wl_alloc(al + 64);
            if (!t) return 8;
            t[0] = 0;
            if (child) {
                /* the child writes its exit code here: WaitForSingleObject(process) */
                wl_snprintf(child->exitfile, sizeof child->exitfile, "WinLite/exit%u_%u.txt", api->ms() & 0xFFFFF, n);
                wl_strncpy0(child->argsfile, af, sizeof child->argsfile);
                child->started = api->ms();
                api->fs_delete(child->exitfile);
                wl_strcat(t, "\x01" "EXIT="); wl_strcat(t, child->exitfile); wl_strcat(t, "\n");
                if (!child->pid) child->pid = wl_new_pid();
                { char pl[40]; wl_snprintf(pl, sizeof pl, "\x01" "PID=%u,%u\n", child->pid, wl_pid); wl_strcat(t, pl); }
            }
            wl_strcat(t, args);
            int wr = api->fs_write(af, t, wl_strlen(t));
            wl_free(t);
            if (wr < 0) return 8;
            wl_strcat(s, "\x02@@"); wl_strcat(s, af);
        }
    }
    wl_trace_text("WL spawn "); wl_trace_text(s + 13); wl_trace_text("\r\n");
    if (!api->win_launch) return 31;
    for (int i = 0; i < 30; i++) {                   /* the desktop takes one request at a time */
        if (api->win_launch(s)) return 0;
        api->sleep(100);
    }
    return 8;
}
/* ShellExecute: programs get their own window, web links go to the
 * browser and other files to the PicoOS app registered for the type */
int wl_open_file(const char *file, const char *params)
{
    char t[WL_PATH + 8];
    if (!file || !*file) return 2;
    wl_trace_text("WL open "); wl_trace_text(file); wl_trace_text("\r\n");
    wl_strncpy0(t, file, sizeof t);
    strip_quotes(t);
    if (!wl_strncmp(t, "http://", 7) || !wl_strncmp(t, "https://", 8)) {
        char s[300]; wl_snprintf(s, sizeof s, "browser.pico\x01%s", t);
        for (int i = 0; i < 30; i++) { if (api->win_launch && api->win_launch(s)) return 0; api->sleep(100); }
        return 8;
    }
    char path[WL_PATH];
    if (find_program(t, path)) return wl_spawn_window(path, params);
    char mapped[WL_PATH]; u32 sz;
    if (!wl_map_path(t, mapped) || !wl_file_exists(mapped, &sz)) return 2;
    const char *dot = wl_strrchr(mapped, '.');
    if (!dot || wl_strlen(dot) > 8) return 31;
    char h[24], prog[40]; int k = 0;
    for (const char *e = dot + 1; *e; e++) h[k++] = (char)wl_tolower((u8)*e);
    h[k] = 0; wl_strcat(h, ".open");
    int got = api->fs_read(h, prog, 31);
    if (got <= 0) {
        if (!wl_stricmp(dot, ".txt") || !wl_stricmp(dot, ".log") || !wl_stricmp(dot, ".ini")) wl_strcpy(prog, "note.pico"), got = 9;
        else if (!wl_stricmp(dot, ".htm") || !wl_stricmp(dot, ".html")) wl_strcpy(prog, "browser.pico"), got = 12;
        else return 31;
    }
    prog[got] = 0;
    for (int i = 0; i < got; i++) if (prog[i] == '\r' || prog[i] == '\n' || prog[i] == ' ') { prog[i] = 0; break; }
    char s[300];
    if (!wl_strcmp(prog, "browser.pico")) wl_snprintf(s, sizeof s, "%s\x01" "file:%s", prog, mapped);
    else wl_snprintf(s, sizeof s, "%s\x01%s", prog, mapped);
    for (int i = 0; i < 30; i++) { if (api->win_launch && api->win_launch(s)) return 0; api->sleep(100); }
    return 8;
}
/* CreateProcess: a program starts straight away with its exact command line
 * (no cmd.exe parsing - "&" and "%" in arguments are plain characters) */
int wl_create_process(const char *app, const char *cmd, wl_child_t *child)
{
    char prog[WL_PATH + 8], path[WL_PATH + 8];
    const char *rest = "";
    if (app && *app) {
        wl_strncpy0(prog, app, sizeof prog);
        /* the command line repeats the program name first: skip it */
        if (cmd) {
            const char *q = cmd;
            while (*q == ' ') q++;
            if (*q == '"') { q++; while (*q && *q != '"') q++; if (*q) q++; }
            else while (*q && *q != ' ' && *q != '\t') q++;
            rest = q;
        }
    } else if (cmd) {
        const char *q = cmd; int k = 0;
        while (*q == ' ') q++;
        if (*q == '"') { q++; while (*q && *q != '"' && k < WL_PATH) prog[k++] = *q++; if (*q) q++; }
        else while (*q && *q != ' ' && *q != '\t' && k < WL_PATH) prog[k++] = *q++;
        prog[k] = 0; rest = q;
    } else return -2;
    while (*rest == ' ' || *rest == '\t') rest++;
    if (!find_program(prog, path)) return -2;
    const char *dot = wl_strrchr(path, '.');
    if (dot && (!wl_stricmp(dot, ".bat") || !wl_stricmp(dot, ".cmd"))) return -1;   /* batch: the caller uses the shell */
    return wl_spawn_window_ex(path, rest, child);
}
static int find_program(const char *name, char *out_path)
{
    u32 sz;
    char t[WL_PATH];
    wl_strncpy0(t, name, sizeof t - 6);
    strip_quotes(t);
    if (wl_file_exists(t, &sz)) {
        const char *dot = wl_strrchr(t, '.');
        if (dot && (!wl_stricmp(dot, ".exe") || !wl_stricmp(dot, ".bat") || !wl_stricmp(dot, ".cmd") || !wl_stricmp(dot, ".com"))) { wl_strcpy(out_path, t); return 1; }
    }
    static const char *ext[] = { ".exe", ".bat", ".cmd", 0 };
    for (int i = 0; ext[i]; i++) {
        char p[WL_PATH + 8]; wl_snprintf(p, sizeof p, "%s%s", t, ext[i]);
        if (wl_file_exists(p, &sz)) { wl_strcpy(out_path, p); return 1; }
    }
    return 0;
}
static int run_external(ctx_t *c, const char *prog, const char *args, int is_call)
{
    char path[WL_PATH + 8];
    if (!find_program(prog, path)) {
        outf("'%s' is not recognized as an internal or external command,\noperable program or batch file.\n", prog);
        return 9009;
    }
    const char *dot = wl_strrchr(path, '.');
    if (dot && (!wl_stricmp(dot, ".bat") || !wl_stricmp(dot, ".cmd"))) {
        int r = wl_run_batch(path, args);
        /* without CALL, control does not come back to the calling batch */
        if (!is_call && c->lines) c->exit_b = 1;
        return r;
    }
    if (wl_proc.running) {
        /* a program starting a program: it opens in its own window */
        int e = wl_spawn_window(path, args);
        if (e) outf("WinLite: could not open a window for %s.\n", path);
        return e ? 1 : 0;
    }
    int r = wl_run_exe(path, args);
    if (r == -1) {
        outf("WinLite: %s could not run: %s\n", path, wl_last_error_text[0] ? wl_last_error_text : "unknown error");
        if (wl_proc.missing[0]) outf("Missing functions: %s\n", wl_proc.missing);
        return 1;
    }
    return r;
}

/* -------------------------------------------------------- if / for -- */
static int compare(const char *a, const char *op, const char *b, int ci)
{
    char x[300], y[300];
    wl_strncpy0(x, a, sizeof x); wl_strncpy0(y, b, sizeof y);
    char *ex, *ey;
    long nx = wl_strtol(x, &ex, 0), ny = wl_strtol(y, &ey, 0);
    int numeric = x[0] && y[0] && !*ex && !*ey;
    int d;
    if (numeric) d = nx < ny ? -1 : nx > ny ? 1 : 0;
    else { strip_quotes(x); strip_quotes(y); d = ci ? wl_stricmp(x, y) : wl_strcmp(x, y); }
    if (!wl_stricmp(op, "==") || !wl_stricmp(op, "EQU")) return d == 0;
    if (!wl_stricmp(op, "NEQ")) return d != 0;
    if (!wl_stricmp(op, "LSS")) return d < 0;
    if (!wl_stricmp(op, "LEQ")) return d <= 0;
    if (!wl_stricmp(op, "GTR")) return d > 0;
    if (!wl_stricmp(op, "GEQ")) return d >= 0;
    return 0;
}
/* the command after a condition: a ( block with optional else, or one command */
static void then_else(ctx_t *c, const char *rest, int cond)
{
    rest = skip_sp(rest);
    if (*rest == '(') {
        const char *e = match_paren(rest);
        if (!e) { out("The syntax of the command is incorrect.\n"); return; }
        char *body = bm((u32)(e - rest)); memcpy(body, rest + 1, (size_t)(e - rest - 1));
        const char *after = skip_sp(e + 1);
        if (cond) exec_block(c, body);
        else if (is_word(after, "else")) {
            const char *eb = skip_sp(after + 4);
            if (*eb == '(') {
                const char *ee = match_paren(eb);
                if (ee) { char *b2 = bm((u32)(ee - eb)); memcpy(b2, eb + 1, (size_t)(ee - eb - 1)); exec_block(c, b2); bf(b2); }
            } else exec_line(c, eb);
        }
        bf(body);
    } else {
        /* one command; "cmd else cmd2" on one line is not cmd syntax without (), keep it simple */
        if (cond) exec_line(c, rest);
    }
}
static void cmd_if(ctx_t *c, const char *s)
{
    int neg = 0, ci = 0;
    char w[300];
    const char *p = s;
    for (;;) {
        const char *q = word(p, w, sizeof w);
        if (!wl_stricmp(w, "/i")) { ci = 1; p = q; continue; }
        if (!wl_stricmp(w, "not")) { neg = !neg; p = q; continue; }
        break;
    }
    int cond = 0;
    const char *q = word(p, w, sizeof w);
    if (!wl_stricmp(w, "errorlevel")) {
        q = word(q, w, sizeof w); cond = errorlevel >= wl_strtol(w, 0, 10);
    } else if (!wl_stricmp(w, "exist")) {
        q = word(q, w, sizeof w); strip_quotes(w);
        u32 sz; cond = wl_file_exists(w, &sz);
        if (!cond && wl_strchr(w, '*')) { int cur = 0; char nm[32]; cond = wl_dir_entry(&cur, w, nm, &sz); }
        if (!cond) { size_t l = wl_strlen(w); if (l <= 3 || w[l - 1] == '\\' || !wl_stricmp(w, "nul")) cond = 1; }
    } else if (!wl_stricmp(w, "defined")) {
        q = word(q, w, sizeof w); cond = var_get(w) != 0;
    } else {
        /* a==b (spaces optional) or a OP b */
        char lhs[300], op[8], rhs[300];
        char *eq = 0;
        /* find == outside quotes in the remainder */
        {
            int qq = 0;
            for (const char *k = p; *k; k++) {
                if (*k == '"') qq = !qq;
                else if (!qq && k[0] == '=' && k[1] == '=') { eq = (char *)k; break; }
                else if (!qq && (*k == ' ' || *k == '(') && k > skip_sp(p) + 0) {
                    /* stop searching at the end of "a OP b" form */
                    const char *t = skip_sp(k);
                    if (is_word(t, "EQU") || is_word(t, "NEQ") || is_word(t, "LSS") || is_word(t, "LEQ") || is_word(t, "GTR") || is_word(t, "GEQ")) break;
                }
            }
        }
        if (eq) {
            const char *a0 = skip_sp(p);
            int ln = (int)(eq - a0); if (ln > 299) ln = 299;
            memcpy(lhs, a0, (size_t)ln); lhs[ln] = 0;
            while (ln && (lhs[ln - 1] == ' ')) lhs[--ln] = 0;
            wl_strcpy(op, "==");
            q = word(eq + 2, rhs, sizeof rhs);
        } else {
            wl_strncpy0(lhs, w, sizeof lhs);
            q = word(q, op, sizeof op);
            q = word(q, rhs, sizeof rhs);
        }
        cond = compare(lhs, op, rhs, ci);
    }
    then_else(c, q, neg ? !cond : cond);
}
static void subst_var(const char *in, char v, const char *val, char *o, int max)
{
    int n = 0;
    for (const char *p = in; *p; ) {
        if (p[0] == '%' && p[1] == '%' && p[2] == v) { for (const char *s = val; *s && n < max - 1; s++) o[n++] = *s; p += 3; continue; }
        if (p[0] == '%' && p[1] == '~' && p[2] == v) { char t[260]; wl_strncpy0(t, val, sizeof t); strip_quotes(t); for (const char *s = t; *s && n < max - 1; s++) o[n++] = *s; p += 3; continue; }
        if (p[0] == '%' && p[1] == v && !(p[2] == '%')) { for (const char *s = val; *s && n < max - 1; s++) o[n++] = *s; p += 2; continue; }
        if (n < max - 1) o[n++] = *p;
        p++;
    }
    o[n] = 0;
}
static void cmd_for(ctx_t *c, const char *s, const char *raw)
{
    /* for [/l] %%v in (set) do command; raw is the line before % expansion */
    (void)s;
    char w[300];
    const char *p = word(raw, w, sizeof w);
    int is_l = 0;
    if (!wl_stricmp(w, "/l")) { is_l = 1; p = word(p, w, sizeof w); }
    else if (!wl_stricmp(w, "/f") || !wl_stricmp(w, "/d") || !wl_stricmp(w, "/r")) { p = word(p, w, sizeof w); if (w[0] == '"') p = word(p, w, sizeof w); }
    char v = 0;
    if (w[0] == '%' && w[1] == '%') v = w[2]; else if (w[0] == '%') v = w[1];
    if (!v) { out("The syntax of the command is incorrect.\n"); return; }
    p = word(p, w, sizeof w);
    if (wl_stricmp(w, "in")) { out("The syntax of the command is incorrect.\n"); return; }
    p = skip_sp(p);
    if (*p != '(') { out("The syntax of the command is incorrect.\n"); return; }
    const char *e = match_paren(p);
    if (!e) { out("The syntax of the command is incorrect.\n"); return; }
    char set_raw[600]; int ln = (int)(e - p - 1); if (ln > 599) ln = 599;
    memcpy(set_raw, p + 1, (size_t)ln); set_raw[ln] = 0;
    char set[1024]; expand(c, set_raw, set, sizeof set);
    const char *body = skip_sp(e + 1);
    char dw[8]; body = word(body, dw, sizeof dw);
    if (wl_stricmp(dw, "do")) { out("The syntax of the command is incorrect.\n"); return; }
    body = skip_sp(body);
    char *line = bm(4096);
    if (is_l) {
        const char *k = set;
        long a = wl_strtol(skip_ws(k), (char **)&k, 0);
        long st = wl_strtol(skip_ws(k), (char **)&k, 0);
        long en = wl_strtol(skip_ws(k), (char **)&k, 0);
        int guard = 0;
        for (long i = a; st > 0 ? i <= en : st < 0 ? i >= en : 0; i += st) {
            char val[24]; wl_snprintf(val, sizeof val, "%ld", i);
            subst_var(body, v, val, line, 4096);
            exec_line(c, line);
            if (c->exit_req || c->exit_b || c->goto_label[0] || ++guard > 100000) break;
        }
    } else {
        const char *k = set;
        while (*k) {
            char item[260];
            k = skip_ws(k);
            if (!*k) break;
            int n = 0, q = 0;
            while (*k && (q || (*k != ' ' && *k != '\t' && *k != ',' && *k != ';'))) { if (*k == '"') q = !q; if (n < 259) item[n++] = *k; k++; }
            item[n] = 0;
            if (wl_strchr(item, '*') || wl_strchr(item, '?')) {
                int cur = 0; char nm[32]; u32 sz;
                while (wl_dir_entry(&cur, item, nm, &sz)) {
                    subst_var(body, v, nm, line, 4096);
                    exec_line(c, line);
                    if (c->exit_req || c->exit_b || c->goto_label[0]) break;
                }
            } else {
                subst_var(body, v, item, line, 4096);
                exec_line(c, line);
            }
            if (c->exit_req || c->exit_b || c->goto_label[0]) break;
        }
    }
    bf(line);
}

/* ------------------------------------------------------ built-ins -- */
static void cmd_dir(const char *arg)
{
    char pat[64]; wl_strncpy0(pat, *arg ? arg : "*", sizeof pat); strip_quotes(pat);
    int bare = 0;
    if (wl_strstr(pat, "/b") || wl_strstr(pat, "/B")) { bare = 1; char *k = wl_strchr(pat, '/'); *k = 0; while (k > pat && k[-1] == ' ') *--k = 0; if (!pat[0]) wl_strcpy(pat, "*"); }
    if (!wl_strchr(pat, '*') && !wl_strchr(pat, '?') && !wl_strchr(pat, '.')) wl_strcat(pat, "*");
    if (!bare) out(" Volume in drive C is PICOOS\n Directory of C:\\\n\n");
    int cur = 0, n = 0; char nm[32]; u32 sz, total = 0;
    while (wl_dir_entry(&cur, pat, nm, &sz)) {
        if (bare) outf("%s\n", nm);
        else outf("%14u  %s\n", sz, nm);
        n++; total += sz;
    }
    if (!bare) outf("%16d File(s) %14u bytes\n", n, total);
    errorlevel = n ? 0 : 1;
    if (!n && !bare) out("File Not Found\n");
}
static void cmd_type(const char *arg)
{
    char n[64]; word(arg, n, sizeof n); strip_quotes(n);
    u32 sz; u8 *d = wl_load_whole(n, &sz);
    if (!d) { out("The system cannot find the file specified.\n"); errorlevel = 1; return; }
    char *t = bm(sz + 1); memcpy(t, d, sz); t[sz] = 0;
    wl_free(d);
    for (u32 i = 0; i < sz; i++) if (!t[i]) t[i] = ' ';
    out(t);
    if (sz && t[sz - 1] != '\n') out("\n");
    bf(t);
    errorlevel = 0;
}
static int copy_file(const char *a, const char *b)
{
    u32 sz; u8 *d = wl_load_whole(a, &sz);
    if (!d) return 0;
    wl_file_t *f = wl_file_open(b, 1, 1, 1);
    if (!f) { wl_free(d); return 0; }
    wl_file_write(f, d, sz); wl_file_flush(f); wl_file_release(f);
    wl_free(d);
    return 1;
}
static void cmd_pause(void)
{
    out("Press any key to continue . . . ");
    wl_con_getch(0);
    out("\n");
}
static int con_color(const char *a)
{
    int v = (int)wl_strtoul(a, 0, 16);
    if (!*a) v = 0x07;
    wl_con_attr(v);
    int x, y, w, h; wl_con_info(&x, &y, &w, &h);
    for (int yy = 0; yy < h; yy++) for (int xx = 0; xx < w; xx++) { int at; int ch = wl_con_get_cell(xx, yy, &at); wl_con_put_cell(xx, yy, ch, v); }
    return 0;
}

static int run_label(ctx_t *parent, const char *label, const char *args);

/* one simple command (no & && ||), already % expanded */
static int exec_simple(ctx_t *c, char *cmd, const char *raw)
{
    char *s = (char *)skip_sp(cmd);
    while (*s == '@') s = (char *)skip_sp(s + 1);
    if (!*s) return errorlevel;
    if (s[0] == ':') return errorlevel;                              /* label or :: comment */
    if (is_word(s, "rem")) return errorlevel;

    /* redirection of built-in output: > file, >> file, 2> file, < file */
    char redir[64] = ""; int append = 0;
    {
        int q = 0;
        for (char *k = s; *k; k++) {
            if (*k == '"') q = !q;
            if (q || (*k != '>' && *k != '<')) continue;
            char *start = k;
            if (k > s && (k[-1] == '1' || k[-1] == '2') && (k - 1 == s || k[-2] == ' ')) start = k - 1;
            int is_err = *start == '2', in = *k == '<';
            int app = k[1] == '>';
            char *r = k + (app ? 2 : 1);
            if (*r == '&') { r++; while (wl_isdigit((u8)*r)) r++; wl_memmove(start, r, wl_strlen(r) + 1); k = start - 1; continue; }
            char tgt[64]; const char *end = word(r, tgt, sizeof tgt);
            if (!is_err && !in) { wl_strncpy0(redir, tgt, sizeof redir); append = app; }
            wl_memmove(start, end, wl_strlen(end) + 1);
            k = start - 1;
        }
        size_t l = wl_strlen(s); while (l && (s[l - 1] == ' ' || s[l - 1] == '\t')) s[--l] = 0;
    }
    if (redir[0]) { strip_quotes(redir); capturing = 1; cap_n = 0; cap_null = !wl_stricmp(redir, "nul"); }

    char w[260];
    const char *rest = word(s, w, sizeof w);
    /* "echo." "echo:" "cd.." "cd\" forms */
    char head[16]; int hn = 0;
    while (hn < 15 && w[hn] && (wl_isalpha((u8)w[hn]))) { head[hn] = w[hn]; hn++; }
    head[hn] = 0;
    const char *tail = s + hn;
    rest = skip_sp(rest);
    int r = errorlevel;

    if (!wl_stricmp(head, "echo")) {
        if (*tail == '.' || *tail == ':' || *tail == '(' || *tail == '/' || *tail == '\\') out(tail + 1), out("\n");
        else {
            const char *a = skip_sp(tail);
            const char *text = (*tail == ' ' || *tail == '\t') ? tail + 1 : tail;   /* keeps leading spaces */
            if (!*a) out(echo_on ? "ECHO is on.\n" : "ECHO is off.\n");
            else if (!wl_stricmp(a, "off")) echo_on = 0;
            else if (!wl_stricmp(a, "on")) echo_on = 1;
            else { out(text); out("\n"); }
        }
        r = 0;
    } else if (!wl_stricmp(w, "set") || !wl_strnicmp(w, "set/", 4)) {
        const char *a = !wl_stricmp(w, "set") ? rest : s + 3;
        a = skip_sp(a);
        if (!wl_strnicmp(a, "/a", 2)) {
            char ex[512]; wl_strncpy0(ex, skip_sp(a + 2), sizeof ex); strip_quotes(ex);
            ax = ex; long v = a_expr();
            if (!c->lines) outf("%ld\n", v);
            r = 0;
        } else if (!wl_strnicmp(a, "/p", 2)) {
            char t[300]; wl_strncpy0(t, skip_sp(a + 2), sizeof t); strip_quotes(t);
            char *eq = wl_strchr(t, '=');
            if (eq) {
                *eq = 0;
                if (capturing) { capturing = 0; }
                out(eq + 1);
                char in[256]; int n = wl_con_read(in, 255, 0);
                while (n > 0 && (in[n - 1] == '\n' || in[n - 1] == '\r')) n--;
                in[n] = 0;
                var_set(t, in);
            }
            r = 0;
        } else if (!*a) {
            for (int i = 0; i < NVARS; i++) if (vars[i].val) outf("%s=%s\n", vars[i].name, vars[i].val);
            r = 0;
        } else {
            char t[600]; wl_strncpy0(t, a, sizeof t); strip_quotes(t);
            char *eq = wl_strchr(t, '=');
            if (eq) { *eq = 0; var_set(t, eq + 1); r = 0; }
            else {
                int any = 0; size_t l = wl_strlen(t);
                for (int i = 0; i < NVARS; i++) if (vars[i].val && !wl_strnicmp(vars[i].name, t, l)) { outf("%s=%s\n", vars[i].name, vars[i].val); any = 1; }
                if (!any) outf("Environment variable %s not defined\n", t);
                r = any ? 0 : 1;
            }
        }
    } else if (!wl_stricmp(w, "if")) {
        cmd_if(c, rest);
        r = errorlevel;
    } else if (!wl_stricmp(w, "for")) {
        /* the raw (unexpanded) text keeps %%v intact */
        const char *rr = skip_sp(raw); while (*rr == '@') rr = skip_sp(rr + 1);
        cmd_for(c, rest, skip_sp(rr + 3));
        r = errorlevel;
    } else if (!wl_stricmp(w, "goto") || !wl_strnicmp(w, "goto:", 5)) {
        const char *l = !wl_stricmp(w, "goto") ? rest : s + 5;
        l = skip_sp(l);
        if (*l == ':') l++;
        char lab[64]; word(l, lab, sizeof lab);
        if (!wl_stricmp(lab, "eof")) c->exit_b = 1;
        else if (!c->lines) out("GOTO only works inside a batch file.\n");
        else wl_strncpy0(c->goto_label, lab, sizeof c->goto_label);
    } else if (!wl_stricmp(w, "call")) {
        char t[64]; const char *a = word(rest, t, sizeof t);
        a = skip_sp(a);
        if (t[0] == ':') r = run_label(c, t + 1, a);
        else if (t[0]) {
            /* call can also run a built-in command */
            char path[80];
            if (find_program(t, path)) r = run_external(c, t, a, 1);
            else r = exec_line(c, rest);
        }
    } else if (!wl_stricmp(w, "shift")) {
        if (c->shift < 9) c->shift++;
    } else if (!wl_stricmp(w, "setlocal")) { setlocal(); r = 0; }
    else if (!wl_stricmp(w, "endlocal")) { endlocal(); r = 0; }
    else if (!wl_stricmp(w, "pause")) { cmd_pause(); }
    else if (!wl_stricmp(w, "cls")) { wl_con_clear(); }
    else if (!wl_stricmp(w, "download") || !wl_stricmp(w, "wget") || !wl_stricmp(w, "curl")) { r = wl_cmd_download(rest); }
    else if (!wl_stricmp(w, "title")) { wl_con_title(rest); }
    else if (!wl_stricmp(w, "color")) { con_color(rest); }
    else if (!wl_stricmp(w, "ver")) { out("\nWinLite [Version 1.0] for PicoOS (Windows NT 5.1 compatible)\n\n"); }
    else if (!wl_stricmp(w, "dir")) { cmd_dir(rest); r = errorlevel; }
    else if (!wl_stricmp(w, "type")) { cmd_type(rest); r = errorlevel; }
    else if (!wl_stricmp(w, "del") || !wl_stricmp(w, "erase")) {
        char n[64]; const char *a = rest; int any = 0;
        while (*(a = skip_sp(a))) {
            a = word(a, n, sizeof n); strip_quotes(n);
            if (n[0] == '/') continue;
            if (wl_strchr(n, '*') || wl_strchr(n, '?')) {
                int cur = 0; char nm[32]; u32 sz;
                char list[16][32]; int k = 0;
                while (k < 16 && wl_dir_entry(&cur, n, nm, &sz)) wl_strcpy(list[k++], nm);
                for (int i = 0; i < k; i++) { wl_file_delete(list[i]); any = 1; }
            } else if (wl_file_delete(n)) any = 1;
            else outf("Could Not Find C:\\%s\n", n);
        }
        r = any ? 0 : 1;
    } else if (!wl_stricmp(w, "copy")) {
        char a[64], b[64]; const char *p = word(rest, a, sizeof a);
        while (a[0] == '/') p = word(p, a, sizeof a);
        word(p, b, sizeof b);
        strip_quotes(a); strip_quotes(b);
        if (!b[0] || !wl_strcmp(b, ".")) { const char *bs = wl_strrchr(a, '\\'); wl_strcpy(b, bs ? bs + 1 : a); }
        if (copy_file(a, b)) { out("        1 file(s) copied.\n"); r = 0; }
        else { out("The system cannot find the file specified.\n"); r = 1; }
    } else if (!wl_stricmp(w, "ren") || !wl_stricmp(w, "rename") || !wl_stricmp(w, "move")) {
        char a[64], b[64]; const char *p = word(rest, a, sizeof a);
        while (a[0] == '/') p = word(p, a, sizeof a);
        word(p, b, sizeof b);
        strip_quotes(a); strip_quotes(b);
        r = wl_file_rename(a, b) ? 0 : 1;
        if (r) out("The system cannot find the file specified.\n");
        else if (!wl_stricmp(w, "move")) out("        1 file(s) moved.\n");
    } else if (!wl_stricmp(head, "cd") || !wl_stricmp(head, "chdir")) {
        if (!*skip_sp(tail)) out("C:\\\n");
        r = 0;
    } else if (!wl_stricmp(w, "md") || !wl_stricmp(w, "mkdir") || !wl_stricmp(w, "rd") || !wl_stricmp(w, "rmdir") || !wl_stricmp(w, "pushd") || !wl_stricmp(w, "popd")) {
        r = 0;                                                       /* one flat folder */
    } else if ((w[0] && w[1] == ':' && !w[2])) {
        r = 0;                                                       /* drive change */
    } else if (!wl_stricmp(w, "timeout")) {
        char t[16]; const char *p = word(rest, t, sizeof t);
        if (!wl_stricmp(t, "/t")) word(p, t, sizeof t);
        long sec = wl_strtol(t, 0, 10);
        int nobreak = wl_strstr(rest, "/nobreak") || wl_strstr(rest, "/NOBREAK");
        u32 end = api->ms() + (u32)(sec < 0 ? 0 : sec) * 1000;
        while (sec >= 0 && (s32)(api->ms() - end) < 0) {
            outf("\rWaiting for %2u seconds, press a key to continue ...", (unsigned)((end - api->ms() + 999) / 1000));
            if (!nobreak && wl_con_kbhit()) { wl_con_getch(0); break; }
            wl_sleep(100);
        }
        if (sec < 0) cmd_pause();
        out("\n");
        r = 0;
    } else if (!wl_stricmp(w, "choice")) {
        char choices[32] = "YN", msg[200] = "";
        int ci = 0;
        const char *p = rest;
        while (*(p = skip_sp(p))) {
            char t[200]; p = word(p, t, sizeof t);
            if (!wl_stricmp(t, "/c")) { p = word(p, t, sizeof t); wl_strncpy0(choices, t, sizeof choices); }
            else if (!wl_strnicmp(t, "/c:", 3)) wl_strncpy0(choices, t + 3, sizeof choices);
            else if (!wl_stricmp(t, "/m")) { p = skip_sp(p); if (*p == '"') { const char *e = wl_strchr(p + 1, '"'); if (e) { int l = (int)(e - p - 1); if (l > 199) l = 199; memcpy(msg, p + 1, (size_t)l); msg[l] = 0; p = e + 1; } } else p = word(p, msg, sizeof msg); }
            else if (!wl_stricmp(t, "/cs")) ci = 0;
            else if (!wl_stricmp(t, "/n")) ;
            else if (t[0] != '/') { strip_quotes(t); wl_strncpy0(msg, t, sizeof msg); }
        }
        (void)ci;
        if (msg[0]) outf("%s ", msg);
        out("[");
        for (int i = 0; choices[i]; i++) { char t[4] = { choices[i], 0 }; if (i) out(","); out(t); }
        out("]?");
        for (;;) {
            int k = wl_con_getch(0);
            for (int i = 0; choices[i]; i++) if (wl_toupper(k) == wl_toupper((u8)choices[i])) { char t[4] = { (char)wl_toupper(k), '\n', 0 }; out(t); r = i + 1; goto chosen; }
        }
    chosen:;
    } else if (!wl_stricmp(w, "start")) {
        char t[80]; const char *p = word(rest, t, sizeof t);
        if (t[0] == '"') p = word(p, t, sizeof t);                  /* window title */
        while (t[0] == '/') p = word(p, t, sizeof t);
        r = run_external(c, t, skip_sp(p), 1);
    } else if (!wl_stricmp(w, "exit")) {
        char t[16]; const char *p = word(rest, t, sizeof t);
        if (!wl_stricmp(t, "/b")) { c->exit_b = 1; word(p, t, sizeof t); }
        else c->exit_req = 1;
        if (t[0]) r = (int)wl_strtol(t, 0, 10);
    } else if (!wl_stricmp(w, "help")) {
        out("WinLite Command Prompt. Built-in commands:\n"
            "  CALL CD CHOICE CLS COLOR COPY DEL DIR ECHO ENDLOCAL EXIT FOR GOTO IF\n"
            "  MOVE PAUSE REM REN SET SETLOCAL SHIFT START TIMEOUT TITLE TYPE VER\n"
            "  DOWNLOAD url [name]  (also WGET / CURL) saves a file in Downloads\n"
            "Type the name of a .exe or .bat file to run it.\n");
    } else if (!wl_stricmp(w, "path")) {
        if (*rest) var_set("PATH", rest[0] == '=' ? rest + 1 : rest); else outf("PATH=%s\n", var_get("PATH") ? var_get("PATH") : "");
    } else if (!wl_stricmp(w, "prompt") || !wl_stricmp(w, "chcp") || !wl_stricmp(w, "mode") || !wl_stricmp(w, "verify") || !wl_stricmp(w, "break")) {
        if (!wl_stricmp(w, "chcp") && !*rest) out("Active code page: 437\n");
        r = 0;
    } else if (!wl_stricmp(w, "date") || !wl_stricmp(w, "time")) {
        char e[64]; char nm[16]; wl_snprintf(nm, sizeof nm, "%%%s%%", w); expand(c, nm, e, sizeof e);
        outf("The current %s is: %s\n", !wl_stricmp(w, "date") ? "date" : "time", e);
        r = 0;
    } else if (!wl_stricmp(w, "cmd")) {
        char t[8]; const char *p = word(rest, t, sizeof t);
        if (!wl_stricmp(t, "/c") || !wl_stricmp(t, "/k")) r = exec_line(c, skip_sp(p));
    } else if (w[0]) {
        r = run_external(c, w, rest, 0);
    }

    if (redir[0]) {
        capturing = 0;
        if (!cap_null) {
            wl_file_t *f = wl_file_open(redir, 1, 1, !append);
            if (f) {
                if (append) f->pos = f->size;
                if (cap_n) wl_file_write(f, cap, cap_n);
                wl_file_flush(f); wl_file_release(f);
            }
        }
        cap_n = 0; cap_null = 0;
    }
    errorlevel = r;
    return r;
}

/* a line: & && || chains, expanded per command */
static int exec_line(ctx_t *c, const char *line)
{
    if (++depth > 40) { depth--; out("Batch nesting is too deep.\n"); return 1; }
    char *raw = bdup(line);
    char *p = raw;
    int last = errorlevel;
    int skip = 0;                       /* 1: skip the next command (&& after failure, || after success) */
    while (*p && !c->exit_req && !c->exit_b && !c->goto_label[0]) {
        char *s = p; int q = 0, d = 0;
        char op = 0;
        /* if / for own the rest of the line, & included (inside their blocks) */
        const char *h = skip_sp(s); while (*h == '@') h = skip_sp(h + 1);
        int owns = is_word(h, "if") || is_word(h, "for");
        for (; *p; p++) {
            if (*p == '"') q = !q;
            else if (q) continue;
            else if (*p == '^' && p[1]) { p++; continue; }
            else if (*p == '(') d++;
            else if (*p == ')') d--;
            else if (d <= 0 && !owns && *p == '&') { op = p[1] == '&' ? 'A' : '&'; break; }
            else if (d <= 0 && !owns && *p == '|') { op = p[1] == '|' ? 'O' : '|'; break; }
        }
        char save = *p; *p = 0;
        if (!skip) {
            char *exp = bm(LINE * 4);
            expand(c, s, exp, LINE * 4);
            /* ^ escapes */
            int k = 0; for (int i = 0; exp[i]; i++) { if (exp[i] == '^' && exp[i + 1]) i++; exp[k++] = exp[i]; } exp[k] = 0;
            last = exec_simple(c, exp, s);
            bf(exp);
        }
        *p = save;
        if (!*p) break;
        if (op == 'A') { p += 2; skip = last != 0; }
        else if (op == 'O') { p += 2; skip = last == 0; }
        else if (op == '|') {
            /* a pipe: the right side gets no input; run it only if it is not a filter */
            p += 1;
            const char *r = skip_sp(p);
            if (is_word(r, "more") || is_word(r, "find") || is_word(r, "findstr") || is_word(r, "sort")) break;
            skip = 0;
        } else { p += 1; skip = 0; }
    }
    bf(raw);
    depth--;
    return last;
}

/* --------------------------------------------------------- scripts -- */
static int find_label(ctx_t *c, const char *lab)
{
    for (int i = 0; i < c->nlines; i++) {
        const char *s = skip_sp(c->lines[i]);
        if (*s != ':' || s[1] == ':') continue;
        char l[64]; word(s + 1, l, sizeof l);
        if (!wl_stricmp(l, lab)) return i + 1;
    }
    return -1;
}
/* runs c from c->pc to the end (or exit / goto :eof) */
static int run_ctx(ctx_t *c)
{
    while (c->pc < c->nlines && !c->exit_req && !c->exit_b) {
        /* gather a statement: lines are joined while ( ) are open */
        char *stmt = bdup(c->lines[c->pc++]);
        int d = 0, q = 0;
        for (const char *k = stmt; *k; k++) { if (*k == '"') q = !q; else if (!q && *k == '(') d++; else if (!q && *k == ')') d--; }
        while (d > 0 && c->pc < c->nlines) {
            const char *nx = c->lines[c->pc++];
            size_t a = wl_strlen(stmt), b = wl_strlen(nx);
            char *t = bm((u32)(a + b + 2)); memcpy(t, stmt, a); t[a] = '\n'; memcpy(t + a + 1, nx, b + 1);
            bf(stmt); stmt = t;
            q = 0;
            for (const char *k = nx; *k; k++) { if (*k == '"') q = !q; else if (!q && *k == '(') d++; else if (!q && *k == ')') d--; }
        }
        const char *s = skip_sp(stmt);
        int quiet = *s == '@';
        if (echo_on && !quiet && *s && *s != ':' && !is_word(s, "rem")) { out("\nC:\\>"); out(s); out("\n"); }
        exec_line(c, stmt);
        bf(stmt);
        if (c->goto_label[0]) {
            int at = find_label(c, c->goto_label);
            if (at < 0) { outf("The system cannot find the batch label specified - %s\n", c->goto_label); c->exit_b = 1; }
            else c->pc = at;
            c->goto_label[0] = 0;
        }
        wl_yield();
    }
    return errorlevel;
}
static void set_args(ctx_t *c, const char *self, const char *args)
{
    c->args[0] = bdup(self);
    c->allargs = bdup(args ? args : "");
    const char *p = args ? args : "";
    for (int i = 1; i < 10; i++) {
        char w[260]; p = word(p, w, sizeof w);
        if (!w[0]) break;
        c->args[i] = bdup(w);
    }
}
static void free_args(ctx_t *c)
{
    for (int i = 0; i < 10; i++) bf(c->args[i]);
    bf(c->allargs);
}
static int run_label(ctx_t *parent, const char *label, const char *args)
{
    if (!parent->lines) return 1;
    int at = find_label(parent, label);
    if (at < 0) { outf("The system cannot find the batch label specified - %s\n", label); return 1; }
    ctx_t *c = bm(sizeof *c);
    c->lines = parent->lines; c->nlines = parent->nlines; c->pc = at;
    wl_strcpy(c->path, parent->path);
    char self[64]; wl_snprintf(self, sizeof self, ":%s", label);
    set_args(c, self, args);
    int r = run_ctx(c);
    if (c->exit_req) parent->exit_req = 1;
    free_args(c);
    bf(c);
    return r;
}

int wl_run_batch(const char *path, const char *args)
{
    vars_init();
    u32 sz;
    u8 *d = wl_load_whole(path, &sz);
    if (!d) { outf("The batch file cannot be found: %s\n", path); return 1; }
    char *text = bm(sz + 2);
    memcpy(text, d, sz); text[sz] = 0;
    wl_free(d);
    /* split lines */
    int n = 1;
    for (u32 i = 0; i < sz; i++) if (text[i] == '\n') n++;
    ctx_t *c = bm(sizeof *c);
    c->lines = bm((u32)n * sizeof(char *));
    char *p = text;
    while (*p && c->nlines < n) {
        char *e = wl_strchr(p, '\n');
        if (e) *e = 0;
        size_t l = wl_strlen(p);
        if (l && p[l - 1] == '\r') p[l - 1] = 0;
        c->lines[c->nlines++] = p;
        if (!e) break;
        p = e + 1;
    }
    wl_strncpy0(c->path, path, sizeof c->path);
    set_args(c, path, args);
    int old_echo = echo_on;
    echo_on = 1;
    wl_con_show(1);
    int r = run_ctx(c);
    echo_on = old_echo;
    free_args(c);
    bf(c->lines); bf(c); bf(text);
    while (nsaved) endlocal();
    return r;
}

/* a single command line (system(), CreateProcess, the prompt) */
int wl_shell(const char *line)
{
    vars_init();
    ctx_t *c = bm(sizeof *c);
    set_args(c, "cmd", "");
    int r = exec_line(c, line);
    int quit = c->exit_req;
    free_args(c);
    bf(c);
    return quit ? -1000 - r : r;
}

/* the interactive Command Prompt */
void wl_prompt(void)
{
    vars_init();
    wl_con_reset();
    wl_con_show(1);
    wl_con_title("WinLite Command Prompt");
    out("WinLite [Version 1.0] for PicoOS\n(c) PicoOS. Type HELP for commands, EXIT to leave.\n");
    for (;;) {
        out("\nC:\\>");
        char in[512];
        int n = wl_con_read(in, sizeof in - 1, 0);
        while (n > 0 && (in[n - 1] == '\n' || in[n - 1] == '\r')) n--;
        in[n] = 0;
        if (!n) continue;
        int r = wl_shell(in);
        if (r <= -1000) break;
        wl_con_show(1);
        wl_con_title("WinLite Command Prompt");
    }
}
