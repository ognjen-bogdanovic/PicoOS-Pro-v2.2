/* QuickJS-backed browser JavaScript and DOM bindings.  No JavaScript-looking
 * regular expressions or canned substitutions: every script is compiled and
 * executed by the real ECMAScript engine in apps/quickjs. */
#include "browser_js.h"
#include "quickjs.h"
#include <stdlib.h>
#include <string.h>

static browser_js_host_t host;
static JSRuntime *rt;
static JSContext *ctx;
static dom_doc *document;
static JSClassID node_class, style_class;
static char last_error[256];
static int error_count;
static char base_url[300];
static char pending_navigation[300];
static unsigned long interrupt_counter;
static u32 interrupt_started;
static unsigned rendered_mutations;
static int event_depth;
static int event_prevented;

typedef struct js_listener {
    dom_node *node;
    char *event;
    JSValue fn;
    struct js_listener *next;
} js_listener;
static js_listener *listeners;

typedef struct js_timer {
    int id, interval;
    u32 due;
    JSValue fn;
    struct js_timer *next;
} js_timer;
static js_timer *timers;
static int next_timer_id = 1;

static JSValue eval_code(const char *code, size_t len, const char *name, int module);
static void drain_jobs(void);

static int str_eq(const char *a, const char *b) { return a && b && !strcmp(a, b); }
static int str_ieq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b) {
        int x = (unsigned char)*a++, y = (unsigned char)*b++;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return *a == *b;
}
static void copy_string(char *dst, size_t cap, const char *src)
{
    if (!cap) return;
    size_t i = 0;
    while (src && src[i] && i + 1 < cap) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}
static char *js_string(JSContext *c, JSValueConst v)
{
    const char *s = JS_ToCString(c, v);
    if (!s) return NULL;
    char *out = (char *)malloc(strlen(s) + 1);
    if (out) strcpy(out, s);
    JS_FreeCString(c, s);
    return out;
}
static void report_text(const char *s)
{
    copy_string(last_error, sizeof last_error, s ? s : "JavaScript error");
    error_count++;
    if (host.status) host.status(last_error);
}
static void report_exception(void)
{
    if (!ctx) return;
    JSValue e = JS_GetException(ctx);
    const char *s = JS_ToCString(ctx, e);
    report_text(s ? s : "JavaScript exception");
    if (s) JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, e);
}
static int interrupt_handler(JSRuntime *r, void *opaque)
{
    (void)r; (void)opaque;
    /* The host test clock is deliberately virtual, so use a callback budget
     * as well as wall time.  A page cannot freeze PicoOS. */
    unsigned long count = ++interrupt_counter;
    if (count > 100000ul) return 1;
    if (host.now_ms && !(count & 255ul) && (u32)(host.now_ms() - interrupt_started) > 1500u) return 1;
    return 0;
}
static void interrupt_arm(void)
{
    interrupt_counter = 0;
    interrupt_started = host.now_ms ? host.now_ms() : 0;
}

static JSValue make_node(JSContext *c, dom_node *node)
{
    if (!node) return JS_NULL;
    JSValue obj = JS_NewObjectClass(c, node_class);
    if (!JS_IsException(obj)) JS_SetOpaque(obj, node);
    return obj;
}
static dom_node *this_node(JSContext *c, JSValueConst value)
{
    return (dom_node *)JS_GetOpaque2(c, value, node_class);
}
static JSValue throw_node(JSContext *c)
{
    return JS_ThrowTypeError(c, "expected a PicoOS DOM node");
}

/* ------------------------------------------------------------- listeners -- */
static void listener_free_all(void)
{
    js_listener *l = listeners;
    while (l) {
        js_listener *next = l->next;
        if (ctx) JS_FreeValue(ctx, l->fn);
        free(l->event);
        free(l);
        l = next;
    }
    listeners = NULL;
}
static int same_function(JSValueConst a, JSValueConst b)
{
    if (JS_VALUE_GET_TAG(a) != JS_VALUE_GET_TAG(b)) return 0;
    if (JS_IsObject(a)) return JS_VALUE_GET_PTR(a) == JS_VALUE_GET_PTR(b);
    return 0;
}
static JSValue js_add_event(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    if (argc < 2 || !JS_IsFunction(c, argv[1])) return JS_ThrowTypeError(c, "addEventListener needs a function");
    char *event = js_string(c, argv[0]);
    if (!event) return JS_EXCEPTION;
    js_listener *l = (js_listener *)calloc(1, sizeof(*l));
    if (!l) { free(event); return JS_ThrowInternalError(c, "out of memory"); }
    l->node = node;
    l->event = event;
    l->fn = JS_DupValue(c, argv[1]);
    l->next = listeners;
    listeners = l;
    return JS_UNDEFINED;
}
static JSValue js_remove_event(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    char *event = argc ? js_string(c, argv[0]) : NULL;
    if (argc && !event) return JS_EXCEPTION;
    js_listener **at = &listeners;
    while (*at) {
        js_listener *l = *at;
        if (l->node == node && str_eq(l->event, event) && argc > 1 && same_function(l->fn, argv[1])) {
            *at = l->next;
            JS_FreeValue(c, l->fn);
            free(l->event); free(l);
            break;
        }
        at = &l->next;
    }
    free(event);
    return JS_UNDEFINED;
}

/* ---------------------------------------------------------------- styles -- */
static const char *style_property_name(int magic)
{
    switch (magic) {
    case 0: return "display";
    case 1: return "color";
    case 2: return "background";
    case 3: return "background-color";
    case 4: return "visibility";
    case 5: return "font-weight";
    case 6: return "font-size";
    case 7: return "text-align";
    case 8: return "border";
    default: return "";
    }
}
static char *style_get(dom_node *node, const char *property)
{
    const char *style = dom_attr_get(node, "style");
    if (!style) return NULL;
    size_t want = strlen(property);
    const char *p = style;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ';') p++;
        const char *name = p;
        while (*p && *p != ':' && *p != ';') p++;
        const char *ne = p;
        while (ne > name && (ne[-1] == ' ' || ne[-1] == '\t')) ne--;
        if (*p != ':') { if (*p) p++; continue; }
        p++;
        const char *value = p;
        while (*p && *p != ';') p++;
        const char *ve = p;
        while (ve > value && (ve[-1] == ' ' || ve[-1] == '\t')) ve--;
        if ((size_t)(ne - name) == want && !memcmp(name, property, want)) {
            char *out = (char *)malloc((size_t)(ve - value) + 1);
            if (out) { memcpy(out, value, (size_t)(ve - value)); out[ve - value] = 0; }
            return out;
        }
        if (*p) p++;
    }
    return NULL;
}
static void style_set(dom_node *node, const char *property, const char *value)
{
    const char *old = dom_attr_get(node, "style");
    size_t cap = (old ? strlen(old) : 0) + strlen(property) + strlen(value) + 8;
    char *out = (char *)malloc(cap);
    if (!out) return;
    out[0] = 0;
    size_t want = strlen(property);
    const char *p = old;
    while (p && *p) {
        while (*p == ' ' || *p == '\t' || *p == ';') p++;
        const char *start = p;
        while (*p && *p != ';') p++;
        const char *end = p;
        const char *colon = start;
        while (colon < end && *colon != ':') colon++;
        const char *ne = colon;
        while (ne > start && (ne[-1] == ' ' || ne[-1] == '\t')) ne--;
        size_t keep = (size_t)(end - start);
        if (keep && !((size_t)(ne - start) == want && !memcmp(start, property, want))) {
            size_t have = strlen(out);
            if (have + keep + 2 < cap) {
                memcpy(out + have, start, keep); out[have + keep] = 0;
                strcat(out, ";");
            }
        }
        if (*p) p++;
    }
    if (*value) {
        strcat(out, property); strcat(out, ":"); strcat(out, value); strcat(out, ";");
    }
    dom_attr_set(node, "style", out);
    free(out);
}
static JSValue js_style_get(JSContext *c, JSValueConst this_val, int magic)
{
    dom_node *node = (dom_node *)JS_GetOpaque2(c, this_val, style_class);
    if (!node) return throw_node(c);
    char *v = style_get(node, style_property_name(magic));
    JSValue out = JS_NewString(c, v ? v : "");
    free(v);
    return out;
}
static JSValue js_style_set(JSContext *c, JSValueConst this_val, JSValueConst value, int magic)
{
    dom_node *node = (dom_node *)JS_GetOpaque2(c, this_val, style_class);
    if (!node) return throw_node(c);
    char *v = js_string(c, value);
    if (!v) return JS_EXCEPTION;
    style_set(node, style_property_name(magic), v);
    free(v);
    return JS_UNDEFINED;
}
static JSValue js_element_style(JSContext *c, JSValueConst this_val)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    JSValue obj = JS_NewObjectClass(c, style_class);
    if (!JS_IsException(obj)) JS_SetOpaque(obj, node);
    return obj;
}

/* --------------------------------------------------------------- elements -- */
static JSValue js_text_get(JSContext *c, JSValueConst this_val)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    char *s = dom_text_content(node);
    JSValue out = JS_NewString(c, s ? s : "");
    free(s);
    return out;
}
static JSValue js_text_set(JSContext *c, JSValueConst this_val, JSValueConst value)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    char *s = js_string(c, value);
    if (!s) return JS_EXCEPTION;
    dom_set_text(node, s);
    free(s);
    return JS_UNDEFINED;
}
static JSValue js_html_get(JSContext *c, JSValueConst this_val)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    char *s = dom_inner_html(node);
    JSValue out = JS_NewString(c, s ? s : "");
    free(s);
    return out;
}
static JSValue js_html_set(JSContext *c, JSValueConst this_val, JSValueConst value)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    char *s = js_string(c, value);
    if (!s) return JS_EXCEPTION;
    dom_set_html(node, s);
    free(s);
    return JS_UNDEFINED;
}

enum { ATTR_ID, ATTR_CLASS, ATTR_VALUE, ATTR_HREF, ATTR_SRC, ATTR_TITLE };
static const char *attr_name(int magic)
{
    static const char *const names[] = { "id", "class", "value", "href", "src", "title" };
    return magic >= 0 && magic <= ATTR_TITLE ? names[magic] : "";
}
static JSValue js_attr_get(JSContext *c, JSValueConst this_val, int magic)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    const char *v = dom_attr_get(node, attr_name(magic));
    return JS_NewString(c, v ? v : "");
}
static JSValue js_attr_set(JSContext *c, JSValueConst this_val, JSValueConst value, int magic)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    char *v = js_string(c, value);
    if (!v) return JS_EXCEPTION;
    dom_attr_set(node, attr_name(magic), v);
    free(v);
    return JS_UNDEFINED;
}
static JSValue js_tag_name(JSContext *c, JSValueConst this_val)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    if (node->type == 0) return JS_NewString(c, "#text");
    char tmp[64];
    copy_string(tmp, sizeof tmp, node->tag ? node->tag : "");
    for (char *p = tmp; *p; p++) if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
    return JS_NewString(c, tmp);
}
static JSValue js_hidden_get(JSContext *c, JSValueConst this_val)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    return JS_NewBool(c, dom_attr_get(node, "hidden") != NULL);
}
static JSValue js_hidden_set(JSContext *c, JSValueConst this_val, JSValueConst value)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    int hide = JS_ToBool(c, value);
    if (hide < 0) return JS_EXCEPTION;
    if (hide) dom_attr_set(node, "hidden", "");
    else dom_attr_remove(node, "hidden");
    return JS_UNDEFINED;
}
static JSValue js_related_node(JSContext *c, JSValueConst this_val, int magic)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    return make_node(c, magic == 0 ? node->parent : node->first);
}
static JSValue js_get_attribute(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    char *name = argc ? js_string(c, argv[0]) : NULL;
    if (argc && !name) return JS_EXCEPTION;
    const char *v = name ? dom_attr_get(node, name) : NULL;
    JSValue out = v ? JS_NewString(c, v) : JS_NULL;
    free(name);
    return out;
}
static JSValue js_set_attribute(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    if (argc < 2) return JS_UNDEFINED;
    char *name = js_string(c, argv[0]), *value = js_string(c, argv[1]);
    if (!name || !value) { free(name); free(value); return JS_EXCEPTION; }
    dom_attr_set(node, name, value);
    free(name); free(value);
    return JS_UNDEFINED;
}
static JSValue js_remove_attribute(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    char *name = argc ? js_string(c, argv[0]) : NULL;
    if (argc && !name) return JS_EXCEPTION;
    if (name) dom_attr_remove(node, name);
    free(name);
    return JS_UNDEFINED;
}
static JSValue js_append_child(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    dom_node *parent = this_node(c, this_val);
    if (!parent) return throw_node(c);
    if (!argc) return JS_ThrowTypeError(c, "appendChild needs a node");
    dom_node *child = this_node(c, argv[0]);
    if (!child) return throw_node(c);
    dom_append(parent, child);
    return make_node(c, child);
}
static JSValue js_remove_node(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)argc; (void)argv;
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    dom_remove(node);
    return JS_UNDEFINED;
}
static JSValue js_query_node(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    char *selector = argc ? js_string(c, argv[0]) : NULL;
    if (argc && !selector) return JS_EXCEPTION;
    dom_node *hit = selector ? dom_query(node, selector) : NULL;
    free(selector);
    return make_node(c, hit);
}

/* --------------------------------------------------------------- document -- */
static JSValue js_doc_get_id(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    char *id = argc ? js_string(c, argv[0]) : NULL;
    if (argc && !id) return JS_EXCEPTION;
    dom_node *hit = document && id ? dom_find_id(document->root, id) : NULL;
    free(id);
    return make_node(c, hit);
}
static JSValue js_doc_query(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    char *selector = argc ? js_string(c, argv[0]) : NULL;
    if (argc && !selector) return JS_EXCEPTION;
    dom_node *hit = document && selector ? dom_query(document->root, selector) : NULL;
    free(selector);
    return make_node(c, hit);
}
static JSValue js_doc_create_element(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    char *tag = argc ? js_string(c, argv[0]) : NULL;
    if (argc && !tag) return JS_EXCEPTION;
    dom_node *node = document && tag ? dom_new_element(document, tag) : NULL;
    free(tag);
    return make_node(c, node);
}
static JSValue js_doc_create_text(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    char *text = argc ? js_string(c, argv[0]) : NULL;
    if (argc && !text) return JS_EXCEPTION;
    dom_node *node = document ? dom_new_text(document, text ? text : "") : NULL;
    free(text);
    return make_node(c, node);
}
static JSValue js_doc_body(JSContext *c, JSValueConst this_val)
{
    (void)this_val;
    return make_node(c, document ? document->body : NULL);
}
static JSValue js_doc_element(JSContext *c, JSValueConst this_val)
{
    (void)this_val;
    dom_node *n = document ? dom_find_tag(document->root, "html") : NULL;
    if (!n && document) n = document->root;
    return make_node(c, n);
}
static JSValue js_doc_title_get(JSContext *c, JSValueConst this_val)
{
    (void)this_val;
    char *s = document && document->title ? dom_text_content(document->title) : NULL;
    JSValue out = JS_NewString(c, s ? s : "");
    free(s);
    return out;
}
static JSValue js_doc_title_set(JSContext *c, JSValueConst this_val, JSValueConst value)
{
    (void)this_val;
    char *s = js_string(c, value);
    if (!s) return JS_EXCEPTION;
    if (document) {
        if (!document->title) {
            dom_node *head = dom_find_tag(document->root, "head");
            if (!head) head = document->root;
            document->title = dom_new_element(document, "title");
            if (document->title) dom_append(head, document->title);
        }
        if (document->title) dom_set_text(document->title, s);
    }
    free(s);
    return JS_UNDEFINED;
}
static void collect_tag(JSContext *c, JSValue array, dom_node *node, const char *tag, int *index)
{
    if (node->type == 1 && (!strcmp(tag, "*") || !strcmp(node->tag, tag)))
        JS_SetPropertyUint32(c, array, (*index)++, make_node(c, node));
    for (dom_node *n = node->first; n; n = n->next) collect_tag(c, array, n, tag, index);
}
static JSValue js_doc_by_tag(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    char *tag = argc ? js_string(c, argv[0]) : NULL;
    if (argc && !tag) return JS_EXCEPTION;
    JSValue array = JS_NewArray(c);
    int index = 0;
    if (document && tag) collect_tag(c, array, document->root, tag, &index);
    free(tag);
    return array;
}
static JSValue js_doc_write(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    if (!document) return JS_UNDEFINED;
    dom_node *fragment = dom_new_element(document, "div");
    if (!fragment) return JS_ThrowInternalError(c, "out of memory");
    for (int i = 0; i < argc; i++) {
        char *s = js_string(c, argv[i]);
        if (!s) return JS_EXCEPTION;
        dom_set_html(fragment, s);
        free(s);
        while (fragment->first) {
            dom_node *n = fragment->first;
            dom_remove(n);
            dom_append(document->body, n);
        }
    }
    return JS_UNDEFINED;
}

/* -------------------------------------------------------- window & timers -- */
static JSValue js_status_message(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    size_t cap = 256;
    char *msg = (char *)malloc(cap);
    if (!msg) return JS_ThrowInternalError(c, "out of memory");
    msg[0] = 0;
    for (int i = 0; i < argc; i++) {
        char *s = js_string(c, argv[i]);
        if (!s) { free(msg); return JS_EXCEPTION; }
        if (strlen(msg) + strlen(s) + 2 < cap) {
            if (i) strcat(msg, " ");
            strcat(msg, s);
        }
        free(s);
    }
    if (host.status) host.status(msg);
    free(msg);
    return JS_UNDEFINED;
}
static void request_navigation(const char *url) { copy_string(pending_navigation, sizeof pending_navigation, url); }
static JSValue js_location_get(JSContext *c, JSValueConst this_val)
{
    (void)this_val;
    return JS_NewString(c, base_url);
}
static JSValue js_location_set(JSContext *c, JSValueConst this_val, JSValueConst value)
{
    (void)this_val;
    char *url = js_string(c, value);
    if (!url) return JS_EXCEPTION;
    request_navigation(url);
    free(url);
    return JS_UNDEFINED;
}
static JSValue js_location_assign(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    if (argc) {
        char *url = js_string(c, argv[0]);
        if (!url) return JS_EXCEPTION;
        request_navigation(url);
        free(url);
    }
    return JS_UNDEFINED;
}
static JSValue js_location_reload(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)c; (void)this_val; (void)argc; (void)argv;
    request_navigation(base_url);
    return JS_UNDEFINED;
}
static JSValue js_set_timer(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv, int magic)
{
    (void)this_val;
    if (!argc || !JS_IsFunction(c, argv[0])) return JS_ThrowTypeError(c, "timer needs a function");
    int32_t delay = 0;
    if (argc > 1 && JS_ToInt32(c, &delay, argv[1])) return JS_EXCEPTION;
    if (delay < 0) delay = 0;
    js_timer *t = (js_timer *)calloc(1, sizeof(*t));
    if (!t) return JS_ThrowInternalError(c, "out of memory");
    t->id = next_timer_id++;
    t->interval = magic ? delay : 0;
    t->due = (host.now_ms ? host.now_ms() : 0) + (u32)delay;
    t->fn = JS_DupValue(c, argv[0]);
    t->next = timers;
    timers = t;
    return JS_NewInt32(c, t->id);
}
static JSValue js_clear_timer(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    int32_t id = 0;
    if (argc && JS_ToInt32(c, &id, argv[0])) return JS_EXCEPTION;
    js_timer **at = &timers;
    while (*at) {
        js_timer *t = *at;
        if (t->id == id) {
            *at = t->next;
            JS_FreeValue(c, t->fn);
            free(t);
            break;
        }
        at = &t->next;
    }
    return JS_UNDEFINED;
}
static JSValue js_prevent_default(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)argc; (void)argv;
    event_prevented = 1;
    JS_SetPropertyStr(c, this_val, "defaultPrevented", JS_NewBool(c, 1));
    return JS_UNDEFINED;
}

static JSValue js_onclick_get(JSContext *c, JSValueConst this_val)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    for (js_listener *l = listeners; l; l = l->next)
        if (l->node == node && str_eq(l->event, "click")) return JS_DupValue(c, l->fn);
    return JS_NULL;
}
static JSValue js_onclick_set(JSContext *c, JSValueConst this_val, JSValueConst value)
{
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    js_listener **at = &listeners;
    while (*at) {
        js_listener *l = *at;
        if (l->node == node && str_eq(l->event, "click")) {
            *at = l->next;
            JS_FreeValue(c, l->fn); free(l->event); free(l);
        } else at = &l->next;
    }
    if (!JS_IsNull(value) && !JS_IsUndefined(value)) {
        if (!JS_IsFunction(c, value)) return JS_ThrowTypeError(c, "onclick must be a function or null");
        js_listener *l = (js_listener *)calloc(1, sizeof(*l));
        if (!l) return JS_ThrowInternalError(c, "out of memory");
        l->node = node;
        l->event = (char *)malloc(6);
        if (!l->event) { free(l); return JS_ThrowInternalError(c, "out of memory"); }
        strcpy(l->event, "click");
        l->fn = JS_DupValue(c, value);
        l->next = listeners;
        listeners = l;
    }
    return JS_UNDEFINED;
}
static JSValue js_click(JSContext *c, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)argc; (void)argv;
    dom_node *node = this_node(c, this_val);
    if (!node) return throw_node(c);
    int follow = browser_js_event(node, "click");
    const char *href = dom_tag_is(node, "a") ? dom_attr_get(node, "href") : NULL;
    if (follow && href && !strncmp(href, "javascript:", 11)) {
        JSValue v = eval_code(href + 11, strlen(href + 11), "<javascript-url>", 0);
        JS_FreeValue(c, v);
        drain_jobs();
    } else if (follow && href && *href) request_navigation(href);
    return JS_UNDEFINED;
}

/* --------------------------------------------------------------- function lists -- */
static const JSCFunctionListEntry style_props[] = {
    JS_CGETSET_MAGIC_DEF("display", js_style_get, js_style_set, 0),
    JS_CGETSET_MAGIC_DEF("color", js_style_get, js_style_set, 1),
    JS_CGETSET_MAGIC_DEF("background", js_style_get, js_style_set, 2),
    JS_CGETSET_MAGIC_DEF("backgroundColor", js_style_get, js_style_set, 3),
    JS_CGETSET_MAGIC_DEF("visibility", js_style_get, js_style_set, 4),
    JS_CGETSET_MAGIC_DEF("fontWeight", js_style_get, js_style_set, 5),
    JS_CGETSET_MAGIC_DEF("fontSize", js_style_get, js_style_set, 6),
    JS_CGETSET_MAGIC_DEF("textAlign", js_style_get, js_style_set, 7),
    JS_CGETSET_MAGIC_DEF("border", js_style_get, js_style_set, 8),
};
static const JSCFunctionListEntry node_props[] = {
    JS_CGETSET_DEF("textContent", js_text_get, js_text_set),
    JS_CGETSET_DEF("innerText", js_text_get, js_text_set),
    JS_CGETSET_DEF("innerHTML", js_html_get, js_html_set),
    JS_CGETSET_DEF("style", js_element_style, NULL),
    JS_CGETSET_MAGIC_DEF("id", js_attr_get, js_attr_set, ATTR_ID),
    JS_CGETSET_MAGIC_DEF("className", js_attr_get, js_attr_set, ATTR_CLASS),
    JS_CGETSET_MAGIC_DEF("value", js_attr_get, js_attr_set, ATTR_VALUE),
    JS_CGETSET_MAGIC_DEF("href", js_attr_get, js_attr_set, ATTR_HREF),
    JS_CGETSET_MAGIC_DEF("src", js_attr_get, js_attr_set, ATTR_SRC),
    JS_CGETSET_MAGIC_DEF("title", js_attr_get, js_attr_set, ATTR_TITLE),
    JS_CGETSET_DEF("hidden", js_hidden_get, js_hidden_set),
    JS_CGETSET_DEF("onclick", js_onclick_get, js_onclick_set),
    JS_CGETSET_DEF("tagName", js_tag_name, NULL),
    JS_CGETSET_MAGIC_DEF("parentNode", js_related_node, NULL, 0),
    JS_CGETSET_MAGIC_DEF("firstChild", js_related_node, NULL, 1),
    JS_CFUNC_DEF("getAttribute", 1, js_get_attribute),
    JS_CFUNC_DEF("setAttribute", 2, js_set_attribute),
    JS_CFUNC_DEF("removeAttribute", 1, js_remove_attribute),
    JS_CFUNC_DEF("addEventListener", 2, js_add_event),
    JS_CFUNC_DEF("removeEventListener", 2, js_remove_event),
    JS_CFUNC_DEF("appendChild", 1, js_append_child),
    JS_CFUNC_DEF("remove", 0, js_remove_node),
    JS_CFUNC_DEF("click", 0, js_click),
    JS_CFUNC_DEF("querySelector", 1, js_query_node),
};
static const JSCFunctionListEntry document_props[] = {
    JS_CFUNC_DEF("getElementById", 1, js_doc_get_id),
    JS_CFUNC_DEF("querySelector", 1, js_doc_query),
    JS_CFUNC_DEF("createElement", 1, js_doc_create_element),
    JS_CFUNC_DEF("createTextNode", 1, js_doc_create_text),
    JS_CFUNC_DEF("getElementsByTagName", 1, js_doc_by_tag),
    JS_CFUNC_DEF("write", 1, js_doc_write),
    JS_CGETSET_DEF("body", js_doc_body, NULL),
    JS_CGETSET_DEF("documentElement", js_doc_element, NULL),
    JS_CGETSET_DEF("title", js_doc_title_get, js_doc_title_set),
};
static const JSCFunctionListEntry location_props[] = {
    JS_CGETSET_DEF("href", js_location_get, js_location_set),
    JS_CFUNC_DEF("assign", 1, js_location_assign),
    JS_CFUNC_DEF("replace", 1, js_location_assign),
    JS_CFUNC_DEF("reload", 0, js_location_reload),
};
static const JSCFunctionListEntry console_props[] = {
    JS_CFUNC_DEF("log", 1, js_status_message),
    JS_CFUNC_DEF("info", 1, js_status_message),
    JS_CFUNC_DEF("warn", 1, js_status_message),
    JS_CFUNC_DEF("error", 1, js_status_message),
};

static int install_class(JSContext *c, JSClassID id, const char *name,
                         const JSCFunctionListEntry *props, int count)
{
    JSClassDef def;
    memset(&def, 0, sizeof def);
    def.class_name = name;
    if (JS_NewClass(JS_GetRuntime(c), id, &def)) return -1;
    JSValue proto = JS_NewObject(c);
    if (JS_IsException(proto)) return -1;
    JS_SetPropertyFunctionList(c, proto, props, count);
    JS_SetClassProto(c, id, proto);
    return 0;
}
static void timer_free_all(void)
{
    js_timer *t = timers;
    while (t) {
        js_timer *next = t->next;
        if (ctx) JS_FreeValue(ctx, t->fn);
        free(t);
        t = next;
    }
    timers = NULL;
}
static void runtime_free(void)
{
    listener_free_all();
    timer_free_all();
    if (ctx) { JS_FreeContext(ctx); ctx = NULL; }
    if (rt) { JS_FreeRuntime(rt); rt = NULL; }
}

static JSModuleDef *browser_module_loader(JSContext *c, const char *name, void *opaque)
{
    (void)opaque;
    if (!host.load) {
        JS_ThrowReferenceError(c, "module loader is unavailable");
        return NULL;
    }
    size_t len = 0;
    char *code = host.load(name, &len);
    if (!code) {
        JS_ThrowReferenceError(c, "could not load module '%s'", name);
        return NULL;
    }
    JSValue value = JS_Eval(c, code, len, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    free(code);
    if (JS_IsException(value)) return NULL;
    JSModuleDef *module = (JSModuleDef *)JS_VALUE_GET_PTR(value);
    JS_FreeValue(c, value);
    return module;
}

int browser_js_init(const browser_js_host_t *h)
{
    if (h) host = *h;
    JS_NewClassID(&node_class);
    JS_NewClassID(&style_class);
    return 0;
}

int browser_js_reset(dom_doc *doc, const char *url)
{
    runtime_free();
    document = doc;
    error_count = 0;
    last_error[0] = 0;
    pending_navigation[0] = 0;
    rendered_mutations = doc ? doc->mutations : 0;
    copy_string(base_url, sizeof base_url, url ? url : "about:home");
    if (!doc) return 0;
    rt = JS_NewRuntime();
    if (!rt) { report_text("JavaScript could not allocate a runtime"); return -1; }
    JS_SetMemoryLimit(rt, 4u * 1024u * 1024u);
    JS_SetMaxStackSize(rt, 16u * 1024u);
    JS_SetInterruptHandler(rt, interrupt_handler, NULL);
    ctx = JS_NewContext(rt);
    if (!ctx) { runtime_free(); report_text("JavaScript could not allocate a context"); return -1; }
    JS_SetModuleLoaderFunc(rt, NULL, browser_module_loader, NULL);
    if (install_class(ctx, node_class, "PicoDOMNode", node_props, (int)(sizeof node_props / sizeof node_props[0])) ||
        install_class(ctx, style_class, "PicoDOMStyle", style_props, (int)(sizeof style_props / sizeof style_props[0]))) {
        runtime_free(); report_text("JavaScript DOM setup failed"); return -1;
    }
    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "window", JS_DupValue(ctx, global));
    JS_SetPropertyStr(ctx, global, "self", JS_DupValue(ctx, global));
    JSValue doc_obj = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, doc_obj, document_props, (int)(sizeof document_props / sizeof document_props[0]));
    JS_SetPropertyStr(ctx, global, "document", doc_obj);
    JSValue location = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, location, location_props, (int)(sizeof location_props / sizeof location_props[0]));
    JS_SetPropertyStr(ctx, global, "location", location);
    JSValue console = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, console, console_props, (int)(sizeof console_props / sizeof console_props[0]));
    JS_SetPropertyStr(ctx, global, "console", console);
    JSValue navigator = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, navigator, "userAgent", JS_NewString(ctx, "PicoOS-Web/2.3 QuickJS"));
    JS_SetPropertyStr(ctx, global, "navigator", navigator);
    JS_SetPropertyStr(ctx, global, "alert", JS_NewCFunction(ctx, js_status_message, "alert", 1));
    JS_SetPropertyStr(ctx, global, "setTimeout", JS_NewCFunctionMagic(ctx, js_set_timer, "setTimeout", 2, JS_CFUNC_generic, 0));
    JS_SetPropertyStr(ctx, global, "setInterval", JS_NewCFunctionMagic(ctx, js_set_timer, "setInterval", 2, JS_CFUNC_generic, 1));
    JS_SetPropertyStr(ctx, global, "clearTimeout", JS_NewCFunction(ctx, js_clear_timer, "clearTimeout", 1));
    JS_SetPropertyStr(ctx, global, "clearInterval", JS_NewCFunction(ctx, js_clear_timer, "clearInterval", 1));
    JS_FreeValue(ctx, global);
    return 0;
}

void browser_js_shutdown(void)
{
    runtime_free();
    document = NULL;
}

static JSValue eval_code(const char *code, size_t len, const char *name, int module)
{
    interrupt_arm();
    JSValue v = JS_Eval(ctx, code, len, name ? name : "<inline>",
                        module ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) report_exception();
    return v;
}
static void drain_jobs(void)
{
    if (!rt || !ctx) return;
    interrupt_arm();
    for (int guard = 0; guard < 64 && JS_IsJobPending(rt); guard++) {
        JSContext *used = NULL;
        int r = JS_ExecutePendingJob(rt, &used);
        if (r < 0) { report_exception(); break; }
    }
}
static int run_script_node(dom_node *node)
{
    const char *type = dom_attr_get(node, "type");
    int module = type && !strcmp(type, "module");
    if (type && *type && !module && !str_ieq(type, "text/javascript") &&
        !str_ieq(type, "application/javascript") && !str_ieq(type, "application/ecmascript") &&
        !str_ieq(type, "text/ecmascript")) return 0;
    node->executed = 1;
    char *code = NULL;
    size_t len = 0;
    const char *src = dom_attr_get(node, "src");
    if (src && *src) {
        if (!host.load) { report_text("External script loader is unavailable"); return -1; }
        code = host.load(src, &len);
        if (!code) { report_text("External script could not be loaded"); return -1; }
    } else {
        code = dom_text_content(node);
        len = code ? strlen(code) : 0;
    }
    if (!code) return -1;
    JSValue v = eval_code(code, len, src ? src : "<inline>", module);
    JS_FreeValue(ctx, v);
    free(code);
    drain_jobs();
    return 1;
}
static int run_tree(dom_node *node)
{
    int count = 0;
    if (dom_tag_is(node, "script") && !node->executed) count += run_script_node(node);
    for (dom_node *n = node->first; n; n = n->next) count += run_tree(n);
    return count;
}
int browser_js_run_scripts(void)
{
    if (!ctx || !document) return 0;
    return run_tree(document->root);
}
int browser_js_eval(const char *code)
{
    if (!ctx || !code) return -1;
    JSValue v = eval_code(code, strlen(code), "<javascript-url>", 0);
    int ok = !JS_IsException(v);
    JS_FreeValue(ctx, v);
    drain_jobs();
    return ok ? 0 : -1;
}

static JSValue make_event(dom_node *node, const char *name)
{
    JSValue event = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, event, "type", JS_NewString(ctx, name));
    JS_SetPropertyStr(ctx, event, "target", make_node(ctx, node));
    JS_SetPropertyStr(ctx, event, "currentTarget", make_node(ctx, node));
    JS_SetPropertyStr(ctx, event, "defaultPrevented", JS_NewBool(ctx, 0));
    JS_SetPropertyStr(ctx, event, "preventDefault", JS_NewCFunction(ctx, js_prevent_default, "preventDefault", 0));
    return event;
}
static void call_listener(js_listener *l, JSValue event)
{
    JSValue target = make_node(ctx, l->node);
    JSValue args[1] = { event };
    JSValue out = JS_Call(ctx, l->fn, target, 1, args);
    if (JS_IsException(out)) report_exception();
    JS_FreeValue(ctx, out);
    JS_FreeValue(ctx, target);
}
int browser_js_event(dom_node *node, const char *event_name)
{
    if (!ctx || !node || !event_name || event_depth >= 8) return 1;
    interrupt_arm();
    event_depth++;
    event_prevented = 0;
    JSValue event = make_event(node, event_name);
    char attr[40];
    copy_string(attr, sizeof attr, "on");
    size_t al = strlen(attr);
    copy_string(attr + al, sizeof attr - al, event_name);
    const char *inline_code = dom_attr_get(node, attr);
    if (inline_code && *inline_code) {
        size_t n = strlen(inline_code) + 32;
        char *code = (char *)malloc(n);
        if (code) {
            strcpy(code, "(function(event){");
            strcat(code, inline_code);
            strcat(code, "})");
            JSValue fn = eval_code(code, strlen(code), attr, 0);
            if (!JS_IsException(fn)) {
                JSValue target = make_node(ctx, node);
                JSValue args[1] = { event };
                JSValue out = JS_Call(ctx, fn, target, 1, args);
                if (JS_IsException(out)) report_exception();
                JS_FreeValue(ctx, out);
                JS_FreeValue(ctx, target);
            }
            JS_FreeValue(ctx, fn);
            free(code);
        }
    }
    js_listener *l = listeners;
    while (l) {
        js_listener *next = l->next;
        if (l->node == node && str_eq(l->event, event_name)) call_listener(l, event);
        l = next;
    }
    JS_FreeValue(ctx, event);
    drain_jobs();
    event_depth--;
    return !event_prevented;
}

void browser_js_poll(void)
{
    if (!ctx || !rt) return;
    drain_jobs();
    u32 now = host.now_ms ? host.now_ms() : 0;
    for (int guard = 0; guard < 8; guard++) {
        js_timer *chosen = NULL;
        for (js_timer *t = timers; t; t = t->next)
            if ((int)(now - t->due) >= 0 && (!chosen || (int)(t->due - chosen->due) < 0)) chosen = t;
        if (!chosen) break;
        JSValue fn = JS_DupValue(ctx, chosen->fn);
        int id = chosen->id;
        if (chosen->interval) chosen->due = now + (u32)chosen->interval;
        else {
            js_timer **at = &timers;
            while (*at) {
                if ((*at)->id == id) {
                    js_timer *dead = *at;
                    *at = dead->next;
                    JS_FreeValue(ctx, dead->fn);
                    free(dead);
                    break;
                }
                at = &(*at)->next;
            }
        }
        interrupt_arm();
        JSValue out = JS_Call(ctx, fn, JS_UNDEFINED, 0, NULL);
        if (JS_IsException(out)) report_exception();
        JS_FreeValue(ctx, out);
        JS_FreeValue(ctx, fn);
        drain_jobs();
    }
}

int browser_js_take_dirty(void)
{
    if (!document || document->mutations == rendered_mutations) return 0;
    rendered_mutations = document->mutations;
    return 1;
}
int browser_js_take_navigation(char *out, size_t max)
{
    if (!pending_navigation[0]) return 0;
    copy_string(out, max, pending_navigation);
    pending_navigation[0] = 0;
    return 1;
}
const char *browser_js_error(void) { return last_error; }
int browser_js_error_count(void) { return error_count; }
