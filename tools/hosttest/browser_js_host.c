#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "browser_js.h"

static int checks;
#define T(c) do { checks++; if (!(c)) { fprintf(stderr, "Browser JS check %d failed at line %d: %s\n", checks, __LINE__, browser_js_error()); exit(1); } } while (0)
static char last_status[256];
static u32 now;
static int external_loads;

static void host_status(const char *s)
{
    snprintf(last_status, sizeof last_status, "%s", s ? s : "");
}
static u32 host_now(void) { return now; }
static char *host_load(const char *url, size_t *len)
{
    T(!strcmp(url, "/external.js"));
    external_loads++;
    const char *code = "document.getElementById('external').textContent = 'External module ' + (6 * 7);";
    *len = strlen(code);
    char *out = (char *)malloc(*len + 1);
    memcpy(out, code, *len + 1);
    return out;
}
static void expect_text(dom_node *node, const char *wanted)
{
    char *s = dom_text_content(node);
    T(s && !strcmp(s, wanted));
    free(s);
}

int main(void)
{
    const char *html =
        "<html><head><title>Before</title></head><body>"
        "<div id=msg>Before</div><div id=external>Waiting</div><div id=timer>Waiting</div>"
        "<div id=promise>Waiting</div><a id=link href='/should-not-open'>Link</a>"
        "<a id=inline href='/fallback'>Inline</a><input id=q value=start>"
        "<script>"
        "class Paint { constructor() { this.parts = []; } add(x) { this.parts.push(x); return this; } }"
        "const p = new Paint(); p.add('Real').add('JavaScript');"
        "const msg = document.getElementById('msg');"
        "msg.textContent = p.parts.join(' ') + ' ' + [2,3,4].map(x=>x*x).join(',');"
        "msg.style.display = 'none'; msg.style.backgroundColor = '#ffffff';"
        "document.title = 'QuickJS DOM works';"
        "const made = document.createElement('section'); made.id = 'created';"
        "made.appendChild(document.createTextNode('Created & safe'));"
        "document.body.appendChild(made);"
        "document.getElementById('q').value = 'changed';"
        "document.getElementById('inline').onclick = function(event) {"
        "  document.getElementById('timer').textContent = 'Inline handler';"
        "  event.preventDefault();"
        "};"
        "document.getElementById('link').addEventListener('click', function(event) {"
        "  document.getElementById('msg').textContent = 'Click ran'; event.preventDefault();"
        "});"
        "Promise.resolve(41).then(x => { document.getElementById('promise').textContent = 'Promise ' + (x + 1); });"
        "setTimeout(function() { document.getElementById('timer').textContent = 'Timer ran'; }, 30);"
        "document.write('<span id=written>Written</span>');"
        "</script>"
        "<script type=module src='/external.js'></script>"
        "</body></html>";

    dom_doc *doc = dom_parse(html, strlen(html));
    T(doc != NULL);
    browser_js_host_t h = { host_status, host_now, host_load };
    T(browser_js_init(&h) == 0);
    T(browser_js_reset(doc, "https://test.local/start") == 0);
    T(browser_js_run_scripts() >= 2);
    T(browser_js_error_count() == 0);
    T(external_loads == 1);
    expect_text(dom_find_id(doc->root, "msg"), "Real JavaScript 4,9,16");
    expect_text(dom_find_id(doc->root, "external"), "External module 42");
    expect_text(dom_find_id(doc->root, "promise"), "Promise 42");
    expect_text(dom_find_id(doc->root, "created"), "Created & safe");
    expect_text(dom_find_id(doc->root, "written"), "Written");
    expect_text(doc->title, "QuickJS DOM works");
    T(!strcmp(dom_attr_get(dom_find_id(doc->root, "q"), "value"), "changed"));
    const char *style = dom_attr_get(dom_find_id(doc->root, "msg"), "style");
    T(style && strstr(style, "display:none") && strstr(style, "background-color:#ffffff"));
    T(browser_js_take_dirty() == 1);
    T(browser_js_take_dirty() == 0);

    now = 10;
    browser_js_poll();
    expect_text(dom_find_id(doc->root, "timer"), "Waiting");
    now = 31;
    browser_js_poll();
    expect_text(dom_find_id(doc->root, "timer"), "Timer ran");

    T(browser_js_event(dom_find_id(doc->root, "link"), "click") == 0);
    expect_text(dom_find_id(doc->root, "msg"), "Click ran");
    char nav[300];
    T(browser_js_take_navigation(nav, sizeof nav) == 0);
    T(browser_js_event(dom_find_id(doc->root, "inline"), "click") == 0);
    expect_text(dom_find_id(doc->root, "timer"), "Inline handler");

    T(browser_js_reset(doc, "https://test.local/second") == 0);
    browser_js_poll();
    browser_js_shutdown();
    dom_free(doc);

    const char *bad = "<body><script>while (true) {}</script><script>this is not valid javascript</script></body>";
    doc = dom_parse(bad, strlen(bad));
    T(doc && browser_js_reset(doc, "about:error") == 0);
    browser_js_run_scripts();
    T(browser_js_error_count() >= 2);
    T(strstr(browser_js_error(), "SyntaxError") != NULL);
    browser_js_shutdown();
    dom_free(doc);
    printf("BROWSER QUICKJS/DOM HOST CHECKS PASSED (%d checks, including runaway-script interruption)\n", checks);
    return 0;
}
