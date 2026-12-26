#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "browser_dom.h"

static int checks;
#define T(c) do { checks++; if (!(c)) { fprintf(stderr, "DOM check %d failed at line %d\n", checks, __LINE__); exit(1); } } while (0)

int main(void)
{
    const char *html = "<!doctype html><html><head><title>A &amp; B</title>"
        "<style>.x{display:none}</style><script>if (a < b) { x = '&amp;'; }</script></head>"
        "<body><div id=msg class='box x' data-v=7>Hello &lt;b&gt;</div>"
        "<form><input id=q name=q value='a&amp;b'><button id=go>Go</button></form>"
        "<a id=link href='/next?a=1&amp;b=2'>Next</a></body></html>";
    dom_doc *d = dom_parse(html, strlen(html));
    T(d && d->root && d->body && d->title);
    dom_node *msg = dom_find_id(d->root, "msg");
    T(msg && dom_tag_is(msg, "div"));
    T(!strcmp(dom_attr_get(msg, "data-v"), "7"));
    char *s = dom_text_content(msg);
    T(s && !strcmp(s, "Hello <b>"));
    free(s);
    s = dom_text_content(d->title);
    T(s && !strcmp(s, "A & B"));
    free(s);
    T(dom_query(d->root, ".box") == msg);
    dom_node *script = dom_find_tag(d->root, "script");
    s = dom_text_content(script);
    T(s && strstr(s, "a < b") && strstr(s, "'&amp;'"));
    free(s);

    dom_set_text(msg, "Updated <safely> & visibly");
    s = dom_inner_html(msg);
    T(s && !strcmp(s, "Updated &lt;safely&gt; &amp; visibly"));
    free(s);
    T(dom_set_html(msg, "<span id=inner>One</span><b>Two</b>") == 0);
    T(dom_find_id(msg, "inner") != NULL);
    dom_node *inner = dom_find_id(msg, "inner");
    dom_remove(inner);
    T(dom_find_id(msg, "inner") == NULL);
    dom_set_text(inner, "detached nodes stay valid");
    s = dom_text_content(inner);
    T(s && !strcmp(s, "detached nodes stay valid"));
    free(s);

    dom_node *made = dom_new_element(d, "section");
    dom_attr_set(made, "id", "new");
    dom_append(d->body, made);
    dom_node *text = dom_new_text(d, "A & B < C");
    dom_append(made, text);
    T(dom_find_id(d->root, "new") == made);
    dom_attr_set(made, "title", "x\"y&z");
    size_t outlen = 0;
    s = dom_serialize(d, &outlen);
    T(s && outlen == strlen(s));
    T(strstr(s, "<script>if (a < b) { x = '&amp;'; }</script>") != NULL);
    T(strstr(s, "A &amp; B &lt; C") != NULL);
    T(strstr(s, "title=\"x&quot;y&amp;z\"") != NULL);
    free(s);
    T(d->dirty && d->mutations > 10);
    dom_free(d);

    /* Far deeper than a real page: parsing must not create an unbounded
     * parent chain for the later recursive query/layout/serialization walks. */
    size_t cap = 16384, at = 0;
    char *deep = (char *)malloc(cap);
    T(deep != NULL);
    for (int i = 0; i < 400; i++) at += (size_t)sprintf(deep + at, "<div>");
    for (int i = 0; i < 400; i++) at += (size_t)sprintf(deep + at, "</div>");
    d = dom_parse(deep, at);
    free(deep);
    T(d != NULL);
    int max_depth = 0;
    for (dom_node *n = d->all; n; n = n->all_next) {
        int depth = 0;
        for (dom_node *p = n; p && p != d->root; p = p->parent) depth++;
        if (depth > max_depth) max_depth = depth;
    }
    T(max_depth <= 96);
    T(dom_query(d->root, "div") != NULL);
    s = dom_text_content(d->root);
    T(s != NULL); free(s);
    s = dom_serialize(d, &outlen);
    T(s && outlen == strlen(s)); free(s);
    dom_free(d);
    printf("DOM HOST CHECKS PASSED (%d checks, deep nesting capped at %d)\n", checks, max_depth);
    return 0;
}
