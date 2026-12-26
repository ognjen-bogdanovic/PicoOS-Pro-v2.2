/* A small, real DOM for PicoOS Web.  It owns elements, attributes and text,
 * supports mutation and serialises back to the existing layout engine. */
#include "browser_dom.h"
#include <stdlib.h>
#include <string.h>

#define DOM_MAX_DEPTH 96

static int ascii_lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int ascii_space(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'; }
static int name_char(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_' || c == ':';
}
static int span_eq(const char *s, size_t n, const char *literal)
{
    size_t i = strlen(literal);
    if (i != n) return 0;
    for (i = 0; i < n; i++) if (ascii_lower((unsigned char)s[i]) != ascii_lower((unsigned char)literal[i])) return 0;
    return 1;
}
static char *copy_span(const char *s, size_t n, int lower)
{
    char *p = (char *)malloc(n + 1);
    if (!p) return NULL;
    for (size_t i = 0; i < n; i++) p[i] = lower ? (char)ascii_lower((unsigned char)s[i]) : s[i];
    p[n] = 0;
    return p;
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static size_t utf8_put(char *out, unsigned long cp)
{
    if (cp <= 0x7f) { out[0] = (char)cp; return 1; }
    if (cp <= 0x7ff) {
        out[0] = (char)(0xc0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 63)); return 2;
    }
    if (cp <= 0xffff && !(cp >= 0xd800 && cp <= 0xdfff)) {
        out[0] = (char)(0xe0 | (cp >> 12)); out[1] = (char)(0x80 | ((cp >> 6) & 63));
        out[2] = (char)(0x80 | (cp & 63)); return 3;
    }
    if (cp <= 0x10ffff) {
        out[0] = (char)(0xf0 | (cp >> 18)); out[1] = (char)(0x80 | ((cp >> 12) & 63));
        out[2] = (char)(0x80 | ((cp >> 6) & 63)); out[3] = (char)(0x80 | (cp & 63)); return 4;
    }
    out[0] = '?'; return 1;
}

/* Decode the named/numeric entities the layout engine already understands.
 * Script and style blocks bypass this function. */
static char *decode_span(const char *s, size_t n)
{
    char *out = (char *)malloc(n * 4 + 1);
    if (!out) return NULL;
    size_t o = 0;
    for (size_t i = 0; i < n;) {
        if (s[i] != '&') { out[o++] = s[i++]; continue; }
        size_t semi = i + 1;
        while (semi < n && semi - i <= 12 && s[semi] != ';' && s[semi] != '<' && !ascii_space((unsigned char)s[semi])) semi++;
        if (semi >= n || s[semi] != ';') { out[o++] = s[i++]; continue; }
        const char *e = s + i + 1;
        size_t en = semi - i - 1;
        unsigned long cp = 0;
        int known = 1;
        if (span_eq(e, en, "amp")) cp = '&';
        else if (span_eq(e, en, "lt")) cp = '<';
        else if (span_eq(e, en, "gt")) cp = '>';
        else if (span_eq(e, en, "quot")) cp = '"';
        else if (span_eq(e, en, "apos")) cp = '\'';
        else if (span_eq(e, en, "nbsp")) cp = 160;
        else if (en > 1 && e[0] == '#') {
            size_t p = 1;
            int base = 10;
            if (p < en && (e[p] == 'x' || e[p] == 'X')) { base = 16; p++; }
            if (p == en) known = 0;
            for (; known && p < en; p++) {
                int v = base == 16 ? hexval((unsigned char)e[p]) : (e[p] >= '0' && e[p] <= '9' ? e[p] - '0' : -1);
                if (v < 0 || v >= base) known = 0;
                else cp = cp * (unsigned)base + (unsigned)v;
            }
            if (cp > 0x10ffff) cp = 0xfffd;
        } else known = 0;
        if (!known) { out[o++] = s[i++]; continue; }
        o += utf8_put(out + o, cp);
        i = semi + 1;
    }
    out[o] = 0;
    return out;
}

static dom_node *node_new(dom_doc *doc, int type)
{
    dom_node *n = (dom_node *)calloc(1, sizeof(*n));
    if (!n) return NULL;
    n->doc = doc;
    n->type = type;
    n->all_next = doc->all;
    doc->all = n;
    return n;
}

dom_node *dom_new_element(dom_doc *doc, const char *tag)
{
    if (!doc || !tag) return NULL;
    dom_node *n = node_new(doc, 1);
    if (!n) return NULL;
    n->tag = copy_span(tag, strlen(tag), 1);
    if (!n->tag) return NULL;
    doc->dirty++;
    doc->mutations++;
    return n;
}

dom_node *dom_new_text(dom_doc *doc, const char *text)
{
    if (!doc) return NULL;
    dom_node *n = node_new(doc, 0);
    if (!n) return NULL;
    n->text = copy_span(text ? text : "", text ? strlen(text) : 0, 0);
    if (!n->text) return NULL;
    doc->dirty++;
    doc->mutations++;
    return n;
}

void dom_append(dom_node *parent, dom_node *child)
{
    if (!parent || !child || parent->doc != child->doc || child == parent) return;
    for (dom_node *p = parent; p; p = p->parent) if (p == child) return;
    if (child->parent) {
        dom_node *old = child->parent;
        if (old->first == child) old->first = child->next;
        if (old->last == child) {
            old->last = NULL;
            for (dom_node *n = old->first; n; n = n->next) if (!n->next) old->last = n;
        } else {
            for (dom_node *n = old->first; n && n->next; n = n->next)
                if (n->next == child) { n->next = child->next; break; }
        }
    }
    child->parent = parent;
    child->next = NULL;
    if (parent->last) parent->last->next = child;
    else parent->first = child;
    parent->last = child;
    parent->doc->dirty++;
    parent->doc->mutations++;
}

void dom_remove(dom_node *node)
{
    if (!node || !node->parent) return;
    dom_node *p = node->parent;
    if (p->first == node) p->first = node->next;
    else for (dom_node *n = p->first; n; n = n->next) if (n->next == node) { n->next = node->next; break; }
    if (p->last == node) {
        p->last = NULL;
        for (dom_node *n = p->first; n; n = n->next) if (!n->next) p->last = n;
    }
    node->parent = NULL;
    node->next = NULL;
    p->doc->dirty++;
    p->doc->mutations++;
}

void dom_clear(dom_node *node)
{
    if (!node) return;
    while (node->first) {
        dom_node *n = node->first;
        node->first = n->next;
        n->parent = NULL;
        n->next = NULL;
    }
    node->last = NULL;
    node->doc->dirty++;
    node->doc->mutations++;
}

const char *dom_attr_get(dom_node *node, const char *name)
{
    if (!node || !name) return NULL;
    for (dom_attr *a = node->attrs; a; a = a->next) if (!strcmp(a->name, name)) return a->value;
    return NULL;
}

void dom_attr_set(dom_node *node, const char *name, const char *value)
{
    if (!node || node->type != 1 || !name || !value) return;
    char *lname = copy_span(name, strlen(name), 1);
    char *v = copy_span(value, strlen(value), 0);
    if (!lname || !v) { free(lname); free(v); return; }
    for (dom_attr *a = node->attrs; a; a = a->next) {
        if (strcmp(a->name, lname)) continue;
        if (!strcmp(a->value, v)) { free(v); free(lname); return; }
        free(a->value);
        a->value = v;
        free(lname);
        node->doc->dirty++;
        node->doc->mutations++;
        return;
    }
    dom_attr *a = (dom_attr *)calloc(1, sizeof(*a));
    if (!a) { free(lname); free(v); return; }
    a->name = lname;
    a->value = v;
    a->next = node->attrs;
    node->attrs = a;
    node->doc->dirty++;
    node->doc->mutations++;
}

void dom_attr_remove(dom_node *node, const char *name)
{
    if (!node || !name) return;
    dom_attr **at = &node->attrs;
    while (*at) {
        dom_attr *a = *at;
        if (strcmp(a->name, name)) { at = &a->next; continue; }
        *at = a->next;
        free(a->name); free(a->value); free(a);
        node->doc->dirty++;
        node->doc->mutations++;
        return;
    }
}

int dom_tag_is(dom_node *node, const char *tag)
{
    return node && node->type == 1 && node->tag && !strcmp(node->tag, tag);
}

dom_node *dom_find_id(dom_node *root, const char *id)
{
    if (!root || !id) return NULL;
    if (root->type == 1) {
        const char *v = dom_attr_get(root, "id");
        if (v && !strcmp(v, id)) return root;
    }
    for (dom_node *n = root->first; n; n = n->next) {
        dom_node *hit = dom_find_id(n, id);
        if (hit) return hit;
    }
    return NULL;
}

dom_node *dom_find_tag(dom_node *root, const char *tag)
{
    if (!root || !tag) return NULL;
    if (dom_tag_is(root, tag)) return root;
    for (dom_node *n = root->first; n; n = n->next) {
        dom_node *hit = dom_find_tag(n, tag);
        if (hit) return hit;
    }
    return NULL;
}

static int class_has(dom_node *node, const char *name)
{
    const char *c = dom_attr_get(node, "class");
    if (!c) return 0;
    size_t want = strlen(name);
    while (*c) {
        while (ascii_space((unsigned char)*c)) c++;
        const char *start = c;
        while (*c && !ascii_space((unsigned char)*c)) c++;
        if ((size_t)(c - start) == want && !memcmp(start, name, want)) return 1;
    }
    return 0;
}

dom_node *dom_query(dom_node *root, const char *selector)
{
    if (!root || !selector || !*selector) return NULL;
    if (*selector == '#') return dom_find_id(root, selector + 1);
    if (root->type == 1 && root->tag) {
        if (*selector == '.' ? class_has(root, selector + 1) : !strcmp(root->tag, selector)) return root;
    }
    for (dom_node *n = root->first; n; n = n->next) {
        dom_node *hit = dom_query(n, selector);
        if (hit) return hit;
    }
    return NULL;
}

static void parse_attrs(dom_node *node, const char *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        while (i < n && (ascii_space((unsigned char)s[i]) || s[i] == '/')) i++;
        size_t ns = i;
        while (i < n && name_char((unsigned char)s[i])) i++;
        if (i == ns) { i++; continue; }
        char *name = copy_span(s + ns, i - ns, 1);
        while (i < n && ascii_space((unsigned char)s[i])) i++;
        const char *value = "";
        char *decoded = NULL;
        if (i < n && s[i] == '=') {
            i++;
            while (i < n && ascii_space((unsigned char)s[i])) i++;
            size_t vs, vn;
            if (i < n && (s[i] == '"' || s[i] == '\'')) {
                char q = s[i++];
                vs = i;
                while (i < n && s[i] != q) i++;
                vn = i - vs;
                if (i < n) i++;
            } else {
                vs = i;
                while (i < n && !ascii_space((unsigned char)s[i]) && s[i] != '>') i++;
                vn = i - vs;
            }
            decoded = decode_span(s + vs, vn);
            value = decoded ? decoded : "";
        }
        if (name) dom_attr_set(node, name, value);
        free(name);
        free(decoded);
    }
}

static int void_element(const char *tag)
{
    static const char *const names[] = {
        "area","base","br","col","embed","hr","img","input","link","meta",
        "param","source","track","wbr", NULL
    };
    for (int i = 0; names[i]; i++) if (!strcmp(tag, names[i])) return 1;
    return 0;
}

static void parse_into(dom_doc *doc, dom_node *container, const char *html, size_t len)
{
    dom_node *cur = container;
    size_t i = 0;
    while (i < len) {
        if (html[i] != '<') {
            size_t j = i + 1;
            while (j < len && html[j] != '<') j++;
            char *text = decode_span(html + i, j - i);
            if (text) {
                dom_node *n = dom_new_text(doc, text);
                if (n) dom_append(cur, n);
            }
            free(text);
            i = j;
            continue;
        }
        if (i + 3 < len && !memcmp(html + i, "<!--", 4)) {
            size_t j = i + 4;
            while (j + 2 < len && memcmp(html + j, "-->", 3)) j++;
            i = j + 2 < len ? j + 3 : len;
            continue;
        }
        if (i + 1 < len && (html[i + 1] == '!' || html[i + 1] == '?')) {
            i += 2;
            while (i < len && html[i] != '>') i++;
            if (i < len) i++;
            continue;
        }
        size_t j = i + 1;
        int closing = 0;
        if (j < len && html[j] == '/') { closing = 1; j++; }
        size_t ns = j;
        while (j < len && name_char((unsigned char)html[j])) j++;
        if (j == ns) {
            dom_node *n = dom_new_text(doc, "<");
            if (n) dom_append(cur, n);
            i++;
            continue;
        }
        char *tag = copy_span(html + ns, j - ns, 1);
        size_t k = j;
        char quote = 0;
        while (k < len) {
            char c = html[k];
            if (quote) { if (c == quote) quote = 0; }
            else if (c == '"' || c == '\'') quote = c;
            else if (c == '>') break;
            k++;
        }
        if (!tag) { i = k < len ? k + 1 : len; continue; }
        if (closing) {
            dom_node *p = cur;
            while (p != container && !dom_tag_is(p, tag)) p = p->parent;
            if (p != container && p) cur = p->parent ? p->parent : container;
            free(tag);
            i = k < len ? k + 1 : len;
            continue;
        }
        dom_node *el = dom_new_element(doc, tag);
        int depth = 0;
        for (dom_node *p = cur; p && p != container; p = p->parent) depth++;
        if (el && depth < DOM_MAX_DEPTH) {
            parse_attrs(el, html + j, k - j);
            dom_append(cur, el);
            if (!doc->body && !strcmp(tag, "body")) doc->body = el;
            if (!doc->title && !strcmp(tag, "title")) doc->title = el;
        }
        size_t last = k;
        while (last > j && ascii_space((unsigned char)html[last - 1])) last--;
        int self_close = last > j && html[last - 1] == '/';
        int raw = el && (!strcmp(tag, "script") || !strcmp(tag, "style"));
        if (raw) {
            size_t content = k < len ? k + 1 : len;
            size_t m = content, close_start = len;
            char close[24];
            size_t tl = strlen(tag);
            if (tl + 3 < sizeof(close)) {
                memcpy(close, "</", 2); memcpy(close + 2, tag, tl); close[tl + 2] = 0;
                for (; m + tl + 2 < len; m++) {
                    if (html[m] == '<' && html[m + 1] == '/' && span_eq(html + m + 2, tl, tag)) {
                        close_start = m; break;
                    }
                }
            }
            dom_node *txt = dom_new_text(doc, "");
            if (txt) {
                free(txt->text);
                txt->text = copy_span(html + content, close_start - content, 0);
                txt->raw_text = 1;
                dom_append(el, txt);
            }
            if (close_start < len) {
                m = close_start + 2 + tl;
                while (m < len && html[m] != '>') m++;
                i = m < len ? m + 1 : len;
            } else i = len;
        } else {
            /* Only descend into an element that was actually linked at the
             * bounded depth.  Deeper markup is read but not allowed to form
             * an unbounded parent chain for recursive consumers. */
            if (el && el->parent == cur && !void_element(tag) && !self_close) cur = el;
            i = k < len ? k + 1 : len;
        }
        free(tag);
    }
}

dom_doc *dom_parse(const char *html, size_t len)
{
    if (!html) return NULL;
    dom_doc *doc = (dom_doc *)calloc(1, sizeof(*doc));
    if (!doc) return NULL;
    doc->root = node_new(doc, 2);
    if (!doc->root) { free(doc); return NULL; }
    doc->root->tag = copy_span("#document", 9, 0);
    parse_into(doc, doc->root, html, len);
    if (!doc->body) doc->body = doc->root;
    if (!doc->title) doc->title = dom_find_tag(doc->root, "title");
    doc->dirty = 0;
    doc->mutations = 0;
    return doc;
}

void dom_free(dom_doc *doc)
{
    if (!doc) return;
    dom_node *n = doc->all;
    while (n) {
        dom_node *next = n->all_next;
        free(n->tag);
        free(n->text);
        dom_attr *a = n->attrs;
        while (a) {
            dom_attr *an = a->next;
            free(a->name); free(a->value); free(a);
            a = an;
        }
        free(n);
        n = next;
    }
    free(doc);
}

typedef struct { char *p; size_t n, cap; int failed; } strbuf;
static void sb_need(strbuf *b, size_t extra)
{
    if (b->failed || extra > (size_t)-1 - b->n - 1) { b->failed = 1; return; }
    size_t need = b->n + extra + 1;
    if (need <= b->cap) return;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < need && cap <= (size_t)-1 / 2) cap *= 2;
    char *p = (char *)realloc(b->p, cap);
    if (!p) { b->failed = 1; return; }
    b->p = p; b->cap = cap;
}
static void sb_mem(strbuf *b, const char *s, size_t n)
{
    sb_need(b, n);
    if (b->failed) return;
    memcpy(b->p + b->n, s, n); b->n += n; b->p[b->n] = 0;
}
static void sb_str(strbuf *b, const char *s) { if (s) sb_mem(b, s, strlen(s)); }
static void sb_char(strbuf *b, char c) { sb_mem(b, &c, 1); }
static char *sb_done(strbuf *b)
{
    if (b->failed) { free(b->p); return NULL; }
    if (!b->p) {
        b->p = (char *)malloc(1);
        if (!b->p) return NULL;
        b->p[0] = 0;
    }
    return b->p;
}
static void sb_escaped(strbuf *b, const char *s, int attribute)
{
    for (; s && *s; s++) {
        if (*s == '&') sb_str(b, "&amp;");
        else if (*s == '<') sb_str(b, "&lt;");
        else if (*s == '>') sb_str(b, "&gt;");
        else if (attribute && *s == '"') sb_str(b, "&quot;");
        else sb_char(b, *s);
    }
}

static void text_into(strbuf *b, dom_node *n)
{
    if (n->type == 0) { sb_str(b, n->text ? n->text : ""); return; }
    for (dom_node *c = n->first; c; c = c->next) text_into(b, c);
}
char *dom_text_content(dom_node *node)
{
    strbuf b = {0};
    if (node) text_into(&b, node);
    return sb_done(&b);
}

void dom_set_text(dom_node *node, const char *text)
{
    if (!node) return;
    dom_clear(node);
    dom_node *n = dom_new_text(node->doc, text ? text : "");
    if (n) dom_append(node, n);
}

static void html_into(strbuf *b, dom_node *n, int raw_parent)
{
    if (n->type == 0) {
        if (raw_parent || n->raw_text) sb_str(b, n->text ? n->text : "");
        else sb_escaped(b, n->text ? n->text : "", 0);
        return;
    }
    if (n->type != 1) {
        for (dom_node *c = n->first; c; c = c->next) html_into(b, c, raw_parent);
        return;
    }
    sb_char(b, '<'); sb_str(b, n->tag);
    for (dom_attr *a = n->attrs; a; a = a->next) {
        sb_char(b, ' '); sb_str(b, a->name); sb_str(b, "=\""); sb_escaped(b, a->value, 1); sb_char(b, '"');
    }
    sb_char(b, '>');
    if (void_element(n->tag)) return;
    int raw = !strcmp(n->tag, "script") || !strcmp(n->tag, "style");
    for (dom_node *c = n->first; c; c = c->next) html_into(b, c, raw);
    sb_str(b, "</"); sb_str(b, n->tag); sb_char(b, '>');
}

char *dom_inner_html(dom_node *node)
{
    strbuf b = {0};
    if (node) for (dom_node *c = node->first; c; c = c->next) html_into(&b, c, 0);
    return sb_done(&b);
}

int dom_set_html(dom_node *node, const char *html)
{
    if (!node || !html) return -1;
    dom_doc *doc = node->doc;
    dom_node *fragment = node_new(doc, 2);
    if (!fragment) return -1;
    parse_into(doc, fragment, html, strlen(html));
    dom_clear(node);
    while (fragment->first) {
        dom_node *c = fragment->first;
        fragment->first = c->next;
        c->parent = NULL; c->next = NULL;
        dom_append(node, c);
    }
    fragment->last = NULL;
    if (!doc->body || doc->body == doc->root) doc->body = dom_find_tag(doc->root, "body");
    if (!doc->body) doc->body = doc->root;
    doc->title = dom_find_tag(doc->root, "title");
    doc->dirty++;
    doc->mutations++;
    return 0;
}

char *dom_serialize(dom_doc *doc, size_t *len_out)
{
    strbuf b = {0};
    if (doc) for (dom_node *c = doc->root->first; c; c = c->next) html_into(&b, c, 0);
    char *out = sb_done(&b);
    if (len_out) *len_out = out ? b.n : 0;
    return out;
}
