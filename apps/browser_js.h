#ifndef BROWSER_JS_H
#define BROWSER_JS_H

#include <stddef.h>
#include "browser_dom.h"
#include "picoapp.h"

typedef struct {
    void (*status)(const char *text);
    u32 (*now_ms)(void);
    /* Fetch an external script. The returned buffer is malloc-owned. */
    char *(*load)(const char *url, size_t *len_out);
} browser_js_host_t;

int browser_js_init(const browser_js_host_t *host);
int browser_js_reset(dom_doc *doc, const char *base_url);
void browser_js_shutdown(void);
int browser_js_run_scripts(void);
int browser_js_eval(const char *code);
int browser_js_event(dom_node *node, const char *event_name);
void browser_js_poll(void);
int browser_js_take_dirty(void);
int browser_js_take_navigation(char *out, size_t max);
const char *browser_js_error(void);
int browser_js_error_count(void);

#endif
