/* browser_sites.c -- bounded, data-driven views for real web responses.
 *
 * YouTube's signed-out pages carry their catalogue in ytInitialData rather
 * than visible HTML. QuickJS parses that real JSON; videoRenderer objects
 * become ordinary links/cards for PicoOS's existing DOM renderer. DuckDuckGo's
 * static HTML endpoint supplies real result anchors and snippets. No search
 * result, title, channel or destination is hard-coded here.
 */
#include "browser_sites.h"
#include "quickjs.h"
#include <stdlib.h>
#include <string.h>

#define SITE_MAX_RESULTS 24

static int s_len(const char *s) { int n = 0; while (s && s[n]) n++; return n; }
static int s_eq(const char *a, const char *b)
{
    int i = 0; while (a[i] && a[i] == b[i]) i++; return a[i] == b[i];
}
static void s_copy(char *d, const char *s, u32 cap)
{
    u32 i = 0; if (!cap) return;
    while (s[i] && i + 1 < cap) { d[i] = s[i]; i++; }
    d[i] = 0;
}
static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int prefix_ci(const char *s, const char *p)
{
    int i = 0; while (p[i] && s[i] && lower(s[i]) == lower(p[i])) i++;
    return p[i] == 0;
}
static int host_is(const char *url, const char *host)
{
    const char *p = url;
    if (prefix_ci(p, "https://")) p += 8;
    else if (prefix_ci(p, "http://")) p += 7;
    else return 0;
    int n = s_len(host);
    if (!prefix_ci(p, host)) return 0;
    char c = p[n];
    return c == 0 || c == '/' || c == '?' || c == '#' || c == ':';
}
int browser_site_is_youtube(const char *url)
{
    return host_is(url, "www.youtube.com") || host_is(url, "youtube.com") ||
           host_is(url, "m.youtube.com");
}
int browser_site_is_duckduckgo(const char *url)
{
    return host_is(url, "duckduckgo.com") || host_is(url, "www.duckduckgo.com") ||
           host_is(url, "html.duckduckgo.com");
}

int browser_site_is_bing(const char *url)
{
    return (host_is(url, "www.bing.com") || host_is(url, "bing.com")) &&
           (strstr(url, "/search?") != NULL);
}
static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static void url_decode(const char *s, int len, char *out, u32 cap)
{
    u32 n = 0; int i = 0;
    if (!cap) return;
    while (i < len && n + 1 < cap) {
        int c = (u8)s[i++];
        if (c == '+') c = ' ';
        else if (c == '%' && i + 1 < len && hexval(s[i]) >= 0 && hexval(s[i + 1]) >= 0) {
            c = hexval(s[i]) * 16 + hexval(s[i + 1]); i += 2;
        }
        if (!c) c = ' ';
        out[n++] = (char)c;
    }
    out[n] = 0;
}
static int query_param(const char *url, const char *key, char *out, u32 cap)
{
    int kl = s_len(key), n = 0;
    const char *p = url;
    while (*p && *p != '?') p++;
    if (!*p) { if (cap) out[0] = 0; return 0; }
    p++;
    while (*p && *p != '#') {
        const char *end = p; while (*end && *end != '&' && *end != '#') end++;
        const char *eq = p; while (eq < end && *eq != '=') eq++;
        if ((eq - p) == kl && !memcmp(p, key, (u32)kl)) {
            if (eq < end) { url_decode(eq + 1, (int)(end - eq - 1), out, cap); n = 1; }
            else if (cap) out[0] = 0;
            return n;
        }
        p = *end ? end + 1 : end;
    }
    if (cap) out[0] = 0;
    return 0;
}

int browser_site_rewrite(const char *url, char *out, u32 cap)
{
    /* the signed-out YouTube home page has no video catalogue: show the
     * results for "trending" instead (the native view marks that chip) */
    if (browser_site_is_youtube(url)) {
        const char *p = url; if (prefix_ci(p, "https://")) p += 8; else if (prefix_ci(p, "http://")) p += 7;
        while (*p && *p != '/' && *p != '?' && *p != '#') p++;
        if (!*p || *p == '#' || (p[0] == '/' && (!p[1] || p[1] == '#' || p[1] == '?'))) {
            const char *t = "https://www.youtube.com/results?search_query=trending";
            if ((u32)s_len(t) + 1 > cap) return 0;
            u32 i = 0; while (t[i]) { out[i] = t[i]; i++; } out[i] = 0;
            return 1;
        }
        return 0;
    }
    int main_host = host_is(url, "duckduckgo.com") || host_is(url, "www.duckduckgo.com");
    int old_html = host_is(url, "html.duckduckgo.com") && strstr(url, "/html/") != NULL;
    if (!main_host && !old_html) return 0;
    const char *q = url; while (*q && *q != '?') q++;
    const char *base = "https://html.duckduckgo.com/html";
    u32 n = 0; if (!cap) return 0;
    while (base[n] && n + 1 < cap) { out[n] = base[n]; n++; }
    if (*q == '?') {
        const char *p = q; while (*p && *p != '#' && n + 1 < cap) out[n++] = *p++;
    }
    out[n] = 0;
    return n + 1 < cap;
}

/* ------------------------------ HTML builder --------------------------- */
typedef struct { char *p; u32 cap, n; int overflow; } build_t;
static void b_mem(build_t *b, const char *s, u32 n)
{
    if (b->overflow) return;
    if (n >= b->cap - b->n) { b->overflow = 1; return; }
    memcpy(b->p + b->n, s, n); b->n += n; b->p[b->n] = 0;
}
static void b_cat(build_t *b, const char *s) { b_mem(b, s, (u32)s_len(s)); }
static void b_ch(build_t *b, char c) { b_mem(b, &c, 1); }
static void b_num(build_t *b, int v)
{
    char t[16]; int n = 0, i = 0; char r[16];
    if (!v) { b_ch(b, '0'); return; }
    while (v > 0 && n < 15) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) r[i++] = t[--n]; b_mem(b, r, (u32)i);
}
static void b_escaped(build_t *b, const char *s, int len)
{
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '&') b_cat(b, "&amp;");
        else if (c == '<') b_cat(b, "&lt;");
        else if (c == '>') b_cat(b, "&gt;");
        else if (c == '"') b_cat(b, "&quot;");
        else if (c == '\'') b_cat(b, "&#39;");
        else if (c >= 32 || c == '\n' || c == '\t') b_ch(b, (char)c);
    }
}
static void b_text(build_t *b, const char *s) { b_escaped(b, s, s_len(s)); }

static void b_safe_ch(build_t *b, char c) { b_escaped(b, &c, 1); }

/* Strip markup and decode the common/numeric entities used in DDG results. */
static void b_fragment_text(build_t *b, const char *s, const char *end)
{
    int tag = 0;
    while (s < end) {
        char c = *s++;
        if (c == '<') { tag = 1; continue; }
        if (tag) { if (c == '>') tag = 0; continue; }
        if (c == '&') {
            const char *semi = s; while (semi < end && semi - s < 12 && *semi != ';') semi++;
            if (semi < end && *semi == ';') {
                int n = (int)(semi - s);
                if (n == 3 && !memcmp(s, "amp", 3)) b_safe_ch(b, '&');
                else if (n == 2 && !memcmp(s, "lt", 2)) b_safe_ch(b, '<');
                else if (n == 2 && !memcmp(s, "gt", 2)) b_safe_ch(b, '>');
                else if (n == 4 && !memcmp(s, "quot", 4)) b_safe_ch(b, '"');
                else if (n == 4 && !memcmp(s, "nbsp", 4)) b_safe_ch(b, ' ');
                else if (n == 3 && !memcmp(s, "apos", 3)) b_safe_ch(b, '\'');
                else if (n > 1 && s[0] == '#') {
                    int base = 10, at = 1, v = 0, ok = 1;
                    if (at < n && (s[at] == 'x' || s[at] == 'X')) { base = 16; at++; }
                    for (; at < n; at++) {
                        int d = base == 16 ? hexval(s[at]) : (s[at] >= '0' && s[at] <= '9' ? s[at] - '0' : -1);
                        if (d < 0) { ok = 0; break; } v = v * base + d;
                    }
                    if (ok && v > 0 && v < 256) b_safe_ch(b, (char)v); else b_safe_ch(b, '?');
                } else { b_safe_ch(b, '&'); b_mem(b, s, (u32)n); b_safe_ch(b, ';'); }
                s = semi + 1; continue;
            }
        }
        if ((u8)c >= 32 || c == '\n' || c == '\t') b_safe_ch(b, c);
    }
}

static const char *find_mem(const char *p, const char *end, const char *needle)
{
    int n = s_len(needle);
    if (!n) return p;
    for (; p + n <= end; p++) if (!memcmp(p, needle, (u32)n)) return p;
    return NULL;
}
static void attr_value(const char *a, const char *end, const char *name, char *out, u32 cap)
{
    int nl = s_len(name); if (cap) out[0] = 0;
    while (a + nl + 1 < end) {
        if (!memcmp(a, name, (u32)nl) && a[nl] == '=') {
            const char *p = a + nl + 1; char quote = 0;
            if (p < end && (*p == '"' || *p == '\'')) quote = *p++;
            const char *v = p;
            while (p < end && ((quote && *p != quote) || (!quote && *p != ' ' && *p != '\t' && *p != '>'))) p++;
            u32 n = (u32)(p - v); if (n >= cap) n = cap - 1;
            if (cap) { memcpy(out, v, n); out[n] = 0; }
            return;
        }
        a++;
    }
}
static void ddg_destination(const char *href, char *out, u32 cap)
{
    const char *u = href;
    while (*u) {
        if (!memcmp(u, "uddg=", 5)) {
            const char *e = u + 5; while (*e && *e != '&') e++;
            url_decode(u + 5, (int)(e - u - 5), out, cap); return;
        }
        u++;
    }
    if (href[0] == '/' && href[1] == '/') {
        s_copy(out, "https:", cap); u32 n = (u32)s_len(out);
        if (n + 1 < cap) s_copy(out + n, href, cap - n);
    } else if (href[0] == '/') {
        s_copy(out, "https://duckduckgo.com", cap); u32 n = (u32)s_len(out);
        if (n + 1 < cap) s_copy(out + n, href, cap - n);
    } else s_copy(out, href, cap);
}

static void b_other_engines(build_t *b, const char *query);
static int ddg_view(const char *url, const char *input, u32 len,
                    build_t *b, int *result_count)
{
    char query[256]; query_param(url, "q", query, sizeof query);
    b_cat(b, "<html><head><title>DuckDuckGo");
    if (query[0]) { b_cat(b, " - "); b_text(b, query); }
    b_cat(b, "</title><style>body{background:#f7f7f7;color:#222222}.brand{color:#de5833;font-size:28px}.search{background:#ffffff;border:1px solid #cccccc}.result{background:#ffffff;border:1px solid #dddddd}.meta{color:#666666;font-size:14px}a{color:#1a0dab}</style></head><body>");
    b_cat(b, "<h1 class=brand>DuckDuckGo</h1><div class=search><form action=\"https://html.duckduckgo.com/html\" method=get><p><input type=text name=q value=\"");
    b_text(b, query); b_cat(b, "\"><button>Search</button></p></form></div>");
    if (query[0]) { b_cat(b, "<h2>Results for "); b_text(b, query); b_cat(b, "</h2>"); }

    const char *end = input + len, *scan = input;
    int count = 0;
    while (scan < end && count < 10) {
        const char *mark = find_mem(scan, end, "result__a");
        if (!mark) break;
        const char *open = mark;
        while (open > input && !(open[0] == '<' && open[1] == 'a')) open--;
        if (open == input && !(open[0] == '<' && open[1] == 'a')) { scan = mark + 9; continue; }
        const char *tag_end = find_mem(mark, end, ">");
        const char *close = tag_end ? find_mem(tag_end + 1, end, "</a>") : NULL;
        if (!tag_end || !close) break;
        char href[1024], dest[1024]; attr_value(open, tag_end, "href", href, sizeof href);
        if (!href[0]) { scan = close + 4; continue; }
        ddg_destination(href, dest, sizeof dest);
        b_cat(b, "<div class=result><h3><a href=\""); b_text(b, dest); b_cat(b, "\">");
        b_fragment_text(b, tag_end + 1, close); b_cat(b, "</a></h3>");
        const char *next = find_mem(close + 4, end, "result__a");
        const char *limit = next ? next : end;
        const char *sm = find_mem(close + 4, limit, "result__snippet");
        if (sm) {
            const char *se = find_mem(sm, limit, ">");
            if (se) {
                const char *sc = find_mem(se + 1, limit, "</a>");
                const char *sd = find_mem(se + 1, limit, "</div>");
                const char *stop = sc && sd ? (sc < sd ? sc : sd) : (sc ? sc : sd);
                if (stop) { b_cat(b, "<p>"); b_fragment_text(b, se + 1, stop); b_cat(b, "</p>"); }
            }
        }
        b_cat(b, "<p class=meta>"); b_text(b, dest); b_cat(b, "</p></div>");
        count++; scan = close + 4;
    }
    if (!count) {
        int challenged = find_mem(input, end, "anomaly") || find_mem(input, end, "challenge");
        b_cat(b, "<div class=result><h2>No results from DuckDuckGo</h2><p>");
        if (challenged)
            b_cat(b, "DuckDuckGo answered with a bot check instead of results. It does this for some networks (often shared or data-centre addresses); from a normal home connection it usually works. Try again in a moment.");
        else
            b_cat(b, "DuckDuckGo returned no readable result entries for this request. Try a different search or reload the page.");
        b_cat(b, "</p>");
        if (query[0]) {
            /* the same words on Wikipedia: an exact title jumps straight to the article */
            char enc[400]; int o = 0;
            static const char hexd[] = "0123456789ABCDEF";
            for (int i = 0; query[i] && o < (int)sizeof enc - 4; i++) {
                unsigned char c = (unsigned char)query[i];
                if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') enc[o++] = (char)c;
                else if (c == ' ') enc[o++] = '+';
                else { enc[o++] = '%'; enc[o++] = hexd[c >> 4]; enc[o++] = hexd[c & 15]; }
            }
            enc[o] = 0;
            b_cat(b, "<p><a href=\"https://en.wikipedia.org/w/index.php?search="); b_text(b, enc);
            b_cat(b, "\">Search Wikipedia for "); b_text(b, query); b_cat(b, "</a></p>");
        }
        b_cat(b, "</div>");
    } else {
        b_cat(b, "<p class=meta>"); b_num(b, count); b_cat(b, " real results from DuckDuckGo's static HTML response.</p>");
        b_other_engines(b, query);
    }
    b_cat(b, "</body></html>");
    *result_count = count;
    return b->overflow ? -1 : 1;
}

/* ------------------------------ Bing ------------------------------------ */
/* Bing's ordinary result page is server-rendered: every result is an
 * <li class="b_algo"> with an <h2><a href=...>title</a></h2> and a <p>
 * snippet.  The href is usually Bing's click tracker
 * (bing.com/ck/a?...&u=a1<base64url of the real address>...): decode it so
 * the result opens the site itself and the status bar shows where it goes. */
static int b64val(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '-' || c == '+') return 62;
    if (c == '_' || c == '/') return 63;
    return -1;
}
static void bing_destination(const char *href, char *out, u32 cap)
{
    /* the attribute is HTML: &amp; separates the parameters */
    static char h[1024]; u32 n = 0;
    for (const char *p = href; *p && n + 1 < sizeof h; ) {
        if (!memcmp(p, "&amp;", 5)) { h[n++] = '&'; p += 5; }
        else h[n++] = *p++;
    }
    h[n] = 0;
    const char *u = strstr(h, "&u=a1");
    if (!u) u = strstr(h, "?u=a1");
    if (u && (prefix_ci(h, "https://www.bing.com/ck/") || prefix_ci(h, "/ck/"))) {
        u += 5;
        u32 o = 0; int acc = 0, bits = 0;
        while (*u && *u != '&' && o + 1 < cap) {
            int v = b64val((u8)*u++);
            if (v < 0) break;
            acc = (acc << 6) | v; bits += 6;
            if (bits >= 8) { bits -= 8; out[o++] = (char)((acc >> bits) & 0xFF); }
        }
        out[o] = 0;
        if (o > 8 && (prefix_ci(out, "http://") || prefix_ci(out, "https://"))) return;
    }
    if (h[0] == '/') { s_copy(out, "https://www.bing.com", cap); u32 l = (u32)s_len(out); if (l + 1 < cap) s_copy(out + l, h, cap - l); }
    else s_copy(out, h, cap);
}

static void b_search_head(build_t *b, const char *engine, const char *query)
{
    b_cat(b, "<html><head><title>");
    if (query[0]) { b_text(b, query); b_cat(b, " - "); }
    b_cat(b, "Search</title><style>body{background:#f7f7f7;color:#222222}.brand{color:#2b6cb0;font-size:28px}.search{background:#ffffff;border:1px solid #cccccc}.result{background:#ffffff;border:1px solid #dddddd}.meta{color:#1e7a34;font-size:14px}a{color:#1a0dab}</style></head><body>");
    b_cat(b, "<h1 class=brand>PicoOS Search</h1><div class=search><form action=\"https://html.duckduckgo.com/html\" method=get><p><input type=text name=q value=\"");
    b_text(b, query); b_cat(b, "\"><button>Search</button></p></form></div>");
    if (query[0]) {
        b_cat(b, "<p class=meta>Results for <b>"); b_text(b, query); b_cat(b, "</b> from "); b_cat(b, engine); b_cat(b, "</p>");
    }
}

static void b_other_engines(build_t *b, const char *query)
{
    if (!query[0]) return;
    char enc[600]; int o = 0;
    static const char hexd[] = "0123456789ABCDEF";
    for (int i = 0; query[i] && o < (int)sizeof enc - 4; i++) {
        unsigned char c = (unsigned char)query[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') enc[o++] = (char)c;
        else if (c == ' ') enc[o++] = '+';
        else { enc[o++] = '%'; enc[o++] = hexd[c >> 4]; enc[o++] = hexd[c & 15]; }
    }
    enc[o] = 0;
    b_cat(b, "<p class=meta>Also search: <a href=\"https://html.duckduckgo.com/html?q="); b_text(b, enc);
    b_cat(b, "\">DuckDuckGo</a> | <a href=\"https://www.bing.com/search?q="); b_text(b, enc);
    b_cat(b, "\">Bing</a> | <a href=\"https://en.wikipedia.org/w/index.php?search="); b_text(b, enc);
    b_cat(b, "\">Wikipedia</a></p>");
}

static int bing_view(const char *url, const char *input, u32 len, build_t *b, int *result_count)
{
    char query[256]; query_param(url, "q", query, sizeof query);
    b_search_head(b, "Bing", query);
    const char *end = input + len, *scan = input;
    int count = 0;
    while (scan < end && count < 12) {
        const char *li = find_mem(scan, end, "class=\"b_algo\"");
        if (!li) break;
        const char *next = find_mem(li + 14, end, "class=\"b_algo\"");
        const char *limit = next ? next : end;
        scan = li + 14;
        const char *h2 = find_mem(li, limit, "<h2");
        if (!h2) continue;
        const char *a = find_mem(h2, limit, "<a ");
        if (!a) continue;
        const char *tag_end = find_mem(a, limit, ">");
        const char *close = tag_end ? find_mem(tag_end + 1, limit, "</a>") : NULL;
        if (!tag_end || !close) continue;
        char href[1024], dest[1024];
        attr_value(a, tag_end, "href", href, sizeof href);
        if (!href[0]) continue;
        bing_destination(href, dest, sizeof dest);
        if (!prefix_ci(dest, "http")) continue;
        b_cat(b, "<div class=result><h3><a href=\""); b_text(b, dest); b_cat(b, "\">");
        b_fragment_text(b, tag_end + 1, close); b_cat(b, "</a></h3>");
        /* the snippet: the first <p> after the title */
        const char *pp = find_mem(close, limit, "<p");
        while (pp && pp[2] != '>' && pp[2] != ' ') pp = find_mem(pp + 2, limit, "<p");
        if (pp) {
            const char *pe = find_mem(pp, limit, ">");
            const char *pc = pe ? find_mem(pe + 1, limit, "</p>") : NULL;
            if (pe && pc) {
                const char *t = pe + 1;
                /* skip the leading date ("Nov 6, 2026 &#0183; ") */
                const char *dot = find_mem(t, pc, "&#0183;");
                if (dot && dot - t < 40) t = dot + 7;
                b_cat(b, "<p>"); b_fragment_text(b, t, pc); b_cat(b, "</p>");
            }
        }
        b_cat(b, "<p class=meta>"); b_text(b, dest); b_cat(b, "</p></div>");
        count++;
    }
    if (!count) {
        b_cat(b, "<div class=result><h2>No results</h2><p>The search engines gave no readable results for this request. Check the spelling, try other words, or try again in a moment.</p></div>");
    }
    b_other_engines(b, query);
    b_cat(b, "</body></html>");
    *result_count = count;
    return b->overflow ? -1 : 1;
}

/* A search typed into another engine that needs JavaScript (Google): the
 * words, so the browser can show them with an engine that works here. */
int browser_site_search_words(const char *url, char *out, u32 cap)
{
    if (cap) out[0] = 0;
    const char *p = url;
    if (prefix_ci(p, "https://")) p += 8; else if (prefix_ci(p, "http://")) p += 7; else return 0;
    if (prefix_ci(p, "www.")) p += 4;
    if (!prefix_ci(p, "google.")) return 0;
    while (*p && *p != '/' && *p != '?') p++;
    if (!prefix_ci(p, "/search?") && !prefix_ci(p, "/webhp?")) return 0;
    query_param(url, "q", out, cap);
    return out[0] != 0;
}

/* ------------------------------ YouTube JSON --------------------------- */
static int json_string(JSContext *ctx, JSValueConst obj, const char *key,
                       char *out, u32 cap)
{
    if (cap) out[0] = 0;
    JSValue v = JS_GetPropertyStr(ctx, obj, key);
    if (!JS_IsString(v)) { JS_FreeValue(ctx, v); return 0; }
    size_t n = 0; const char *s = JS_ToCStringLen(ctx, &n, v);
    if (s && cap) { if (n >= cap) n = cap - 1; memcpy(out, s, n); out[n] = 0; }
    if (s) JS_FreeCString(ctx, s);
    int ok = s && n; JS_FreeValue(ctx, v); return ok;
}
/* YouTube pages become a compact "PYT1" record list that the browser draws
 * natively (grid of cards, watch page with an Up next column):
 *   PYT1\n
 *   Q\t<search query>\n                       (search pages only)
 *   V\t<id>\t<title>\t<channel>\t<views>\t<age>\t<length>\n   (one per video)
 * Text stays UTF-8; tabs and newlines inside fields become spaces. */
static void b_plain(build_t *b, const char *s, int n)
{
    for (int i = 0; i < n; i++) {
        char c = s[i];
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
        b_ch(b, c);
    }
}
static int b_plain_field(build_t *b, JSContext *ctx, JSValueConst obj, const char *key)
{
    u32 before = b->n;
    JSValue v = JS_GetPropertyStr(ctx, obj, key);
    if (JS_IsString(v)) {
        size_t n = 0; const char *s = JS_ToCStringLen(ctx, &n, v);
        if (s) { b_plain(b, s, (int)n); JS_FreeCString(ctx, s); }
    } else if (JS_IsObject(v)) {
        JSValue simple = JS_GetPropertyStr(ctx, v, "simpleText");
        if (JS_IsString(simple)) {
            size_t n = 0; const char *s = JS_ToCStringLen(ctx, &n, simple);
            if (s) { b_plain(b, s, (int)n); JS_FreeCString(ctx, s); }
        } else {
            JSValue runs = JS_GetPropertyStr(ctx, v, "runs");
            if (JS_IsObject(runs)) {
                JSValue lv = JS_GetPropertyStr(ctx, runs, "length");
                uint32_t count = 0; JS_ToUint32(ctx, &count, lv); JS_FreeValue(ctx, lv);
                if (count > 32) count = 32;
                for (uint32_t i = 0; i < count; i++) {
                    JSValue run = JS_GetPropertyUint32(ctx, runs, i);
                    if (JS_IsObject(run)) b_plain_field(b, ctx, run, "text");
                    JS_FreeValue(ctx, run);
                }
            }
            JS_FreeValue(ctx, runs);
        }
        JS_FreeValue(ctx, simple);
    }
    JS_FreeValue(ctx, v);
    return b->n != before;
}
static void b_first_field(build_t *b, JSContext *ctx, JSValueConst obj, const char *const *keys, int n)
{
    for (int i = 0; i < n; i++) if (b_plain_field(b, ctx, obj, keys[i])) return;
}
/* duration from thumbnailOverlays[].thumbnailOverlayTimeStatusRenderer.text */
static void b_overlay_length(build_t *b, JSContext *ctx, JSValueConst video)
{
    JSValue list = JS_GetPropertyStr(ctx, video, "thumbnailOverlays");
    JSValue lv = JS_GetPropertyStr(ctx, list, "length");
    uint32_t count = 0; JS_ToUint32(ctx, &count, lv); JS_FreeValue(ctx, lv);
    if (count > 8) count = 8;
    for (uint32_t i = 0; i < count; i++) {
        JSValue o = JS_GetPropertyUint32(ctx, list, i);
        JSValue t = JS_GetPropertyStr(ctx, o, "thumbnailOverlayTimeStatusRenderer");
        int done = JS_IsObject(t) && b_plain_field(b, ctx, t, "text");
        JS_FreeValue(ctx, t); JS_FreeValue(ctx, o);
        if (done) break;
    }
    JS_FreeValue(ctx, list);
}

static void youtube_video(build_t *b, JSContext *ctx, JSValueConst video, int *count)
{
    char id[40];
    if (!json_string(ctx, video, "videoId", id, sizeof id) || !id[0]) {
        JSValue nav = JS_GetPropertyStr(ctx, video, "navigationEndpoint");
        JSValue we = JS_GetPropertyStr(ctx, nav, "watchEndpoint");
        if (JS_IsObject(we)) json_string(ctx, we, "videoId", id, sizeof id);
        JS_FreeValue(ctx, we); JS_FreeValue(ctx, nav);
    }
    if (!id[0] || s_len(id) > 15) return;
    for (int i = 0; id[i]; i++) if (id[i] == '\t' || id[i] == '\n') return;
    static const char *const k_title[2] = { "title", "headline" };
    static const char *const k_chan[3] = { "ownerText", "longBylineText", "shortBylineText" };
    static const char *const k_views[2] = { "shortViewCountText", "viewCountText" };
    b_cat(b, "V\t"); b_cat(b, id); b_ch(b, '\t');
    u32 t0 = b->n; b_first_field(b, ctx, video, k_title, 2); if (b->n == t0) b_cat(b, "YouTube video");
    b_ch(b, '\t'); b_first_field(b, ctx, video, k_chan, 3);
    b_ch(b, '\t'); b_first_field(b, ctx, video, k_views, 2);
    b_ch(b, '\t'); b_plain_field(b, ctx, video, "publishedTimeText");
    b_ch(b, '\t'); if (!b_plain_field(b, ctx, video, "lengthText")) b_overlay_length(b, ctx, video);
    b_ch(b, '\n');
    (*count)++;
}

static void youtube_walk(build_t *b, JSContext *ctx, JSValueConst value,
                         int depth, int *count)
{
    if (depth > 64 || *count >= SITE_MAX_RESULTS || b->overflow || !JS_IsObject(value)) return;
    static const char *const kinds[3] = { "videoRenderer", "videoWithContextRenderer", "compactVideoRenderer" };
    for (int k = 0; k < 3; k++) {
        JSValue video = JS_GetPropertyStr(ctx, value, kinds[k]);
        if (JS_IsObject(video)) {
            youtube_video(b, ctx, video, count);
            JS_FreeValue(ctx, video);
            return;
        }
        JS_FreeValue(ctx, video);
    }
    JSPropertyEnum *tab = NULL; uint32_t len = 0;
    if (JS_GetOwnPropertyNames(ctx, &tab, &len, value, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY)) return;
    for (uint32_t i = 0; i < len && *count < SITE_MAX_RESULTS && !b->overflow; i++) {
        JSValue child = JS_GetProperty(ctx, value, tab[i].atom);
        youtube_walk(b, ctx, child, depth + 1, count);
        JS_FreeValue(ctx, child);
    }
    JS_FreePropertyEnum(ctx, tab, len);
}

/* url may be NULL for a bare JSON response (youtubei/v1/next) */
static int youtube_view(const char *url, const char *input, u32 len,
                        build_t *b, int *result_count)
{
    b_cat(b, "PYT1\n");
    if (url) {
        char query[256]; query_param(url, "search_query", query, sizeof query);
        if (query[0]) { b_cat(b, "Q\t"); b_plain(b, query, s_len(query)); b_ch(b, '\n'); }
    }
    const char *open = NULL, *close = NULL;
    const char *marker = find_mem(input, input + len, "ytInitialData");
    if (marker) {
        open = marker;
        while (open < input + len && *open != '{') open++;
    } else {
        open = input;
        while (open < input + len && (*open == ' ' || *open == '\n' || *open == '\r' || *open == '\t')) open++;
        if (open >= input + len || *open != '{') open = NULL;
    }
    int count = 0;
    if (open && open < input + len) {
        int depth = 0, string = 0, escape = 0; const char *p = open;
        for (; p < input + len; p++) {
            char c = *p;
            if (string) {
                if (escape) escape = 0;
                else if (c == '\\') escape = 1;
                else if (c == '"') string = 0;
                continue;
            }
            if (c == '"') { string = 1; continue; }
            if (c == '{') depth++;
            else if (c == '}' && --depth == 0) { close = p + 1; break; }
        }
    }
    if (open && !close) return -1;
    if (close) {
        JSRuntime *rt = JS_NewRuntime();
        if (!rt) return -1;
        JS_SetMemoryLimit(rt, 24u * 1024u * 1024u);
        JS_SetMaxStackSize(rt, 12u * 1024u);
        JSContext *ctx = JS_NewContext(rt);
        if (!ctx) { JS_FreeRuntime(rt); return -1; }
        size_t json_len = (size_t)(close - open);
        char *json = (char *)malloc(json_len + 1);
        if (!json) { JS_FreeContext(ctx); JS_FreeRuntime(rt); return -1; }
        memcpy(json, open, json_len); json[json_len] = 0;
        JSValue root = JS_ParseJSON(ctx, json, json_len, "youtube.json");
        free(json);
        if (JS_IsException(root)) { JS_FreeContext(ctx); JS_FreeRuntime(rt); return -1; }
        youtube_walk(b, ctx, root, 0, &count);
        JS_FreeValue(ctx, root); JS_FreeContext(ctx); JS_FreeRuntime(rt);
    }
    *result_count = count;
    return b->overflow ? -1 : 1;
}

int browser_youtube_records(const char *input, u32 input_len, char *output, u32 output_cap,
                            u32 *output_len, int *result_count)
{
    build_t b; b.p = output; b.cap = output_cap; b.n = 0; b.overflow = 0;
    if (output_cap) output[0] = 0;
    int count = 0;
    int rc = youtube_view(NULL, input, input_len, &b, &count);
    if (output_len) *output_len = b.n;
    if (result_count) *result_count = count;
    return rc;
}

int browser_site_transform(const char *url, const char *input, u32 input_len,
                           char *output, u32 output_cap, u32 *output_len,
                           int *result_count)
{
    build_t b; b.p = output; b.cap = output_cap; b.n = 0; b.overflow = 0;
    if (output_cap) output[0] = 0;
    if (result_count) *result_count = 0;
    int rc = 0, count = 0;
    if (browser_site_is_youtube(url)) rc = youtube_view(url, input, input_len, &b, &count);
    else if (browser_site_is_duckduckgo(url)) rc = ddg_view(url, input, input_len, &b, &count);
    else if (browser_site_is_bing(url)) rc = bing_view(url, input, input_len, &b, &count);
    else return 0;
    if (rc < 0) { if (output_cap) output[0] = 0; return -1; }
    if (output_len) *output_len = b.n;
    if (result_count) *result_count = count;
    return rc;
}
