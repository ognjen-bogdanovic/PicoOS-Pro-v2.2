/* browser_host.c -- run the real browser.c on the host with a fake screen.
 * Checks CSS/layout, GET forms, cache hits and reload behaviour, then writes
 * PPM screenshots for visual inspection. No emulator or physical network. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "picoapp.h"

#define SW 1000
#define SH 700
static u32 screen32[SW * SH];
static u8 pal[768];
static int tick_n;
static u32 last_sleep_ms;
extern const u8 font8x16[256][16];

static const char PAGE_ONE[] =
    "<html><head><title>Styled technology page</title><style>"
    "body{background:#eef3f8;color:#152238}"
    "#centre{text-align:center;font-size:24px;color:#173f82}"
    ".notice{background:#ffffff;border:1px solid #6688bb}"
    ".secret{display:none}"
    "a{color:#0055cc}"
    "</style></head><body>"
    "<h1 id=centre>A real styled page</h1>"
    "<div class=notice><h2>RTL8168 networking is online</h2>"
    "<p>This card has a <b>coloured background</b>, a border, headings, "
    "a <a href=\"/two\">clickable second page</a> and a working form.</p>"
    "<form action=\"/search\" method=get>"
    "<input type=hidden name=lang value=en>"
    "<input type=text name=q value=\"\">"
    "<button>Search</button></form></div>"
    "<p class=secret>HIDDEN TEXT MUST NOT BE RENDERED</p>"
    "<h2>Readable without JavaScript</h2>"
    "<ul><li>CSS is a bounded subset.</li><li>GET forms build ordinary URLs.</li>"
    "<li>Back and Forward use cached pages.</li></ul>"
    "<p><a href=\"/two\"><img src=\"/flag.png?x=1&amp;y=2\" width=125 height=83 alt=\"Dutch flag\"></a></p>"
    "<p><img src=\"/thumb.jpg\" width=320 height=180 alt=\"Real video thumbnail\"></p>"
    "<p><img src=\"/truncated.png\" width=125 height=83 alt=\"Truncated image placeholder\"></p>"
    "</body></html>";

static const char PAGE_TWO[] =
    "<html><head><title>Second page</title></head><body>"
    "<h1>Second page</h1><p>This page exists to test history and caching.</p>"
    "<p><a href=\"/one\">Return to the styled page</a></p></body></html>";

static const char DYNAMIC_PAGE[] =
    "<html><head><title>Dynamic JavaScript page</title></head><body>"
    "<h1 id=status>Waiting</h1>"
    "<p><a id=change href=\"/should-not-load\" onclick=\"document.getElementById('status').textContent+='+CLICK';event.preventDefault()\">DOM click</a></p>"
    "<p><a id=nav href=\"/two\" onclick=\"event.preventDefault();location.assign('/two')\">JavaScript navigation</a></p>"
    "<script>document.getElementById('status').textContent='INLINE';</script>"
    "<script src=\"/dynamic.js\"></script>"
    "<script type=module>import {label} from '/module.js';document.getElementById('status').textContent+=label;</script>"
    "<script>setTimeout(()=>{document.getElementById('status').textContent+='+TIMER';},45);</script>"
    "</body></html>";

static const char RESULTS[] =
    "<html><head><title>Search results</title><style>"
    "body{background:#f7f7f7}.result{background:#ffffff;border:1px solid #999999}"
    "</style></head><body><h1>Search results</h1>"
    "<div class=result><h2>PicoOS Pro</h2>"
    "<p>The form submitted its fields as a normal URL query.</p>"
    "<a href=\"https://example.com/\">Example result</a></div>"
    "</body></html>";

static int fetch_count, image_fetch_count;
static char last_url[300], last_image_url[300];

static void fail(const char *msg)
{
    fprintf(stderr, "FAIL: %s (tick %d)\n", msg, tick_n);
    exit(1);
}
static void require(int cond, const char *msg) { if (!cond) fail(msg); }

static void dump(const char *name)
{
    FILE *f = fopen(name, "wb");
    if (!f) fail("cannot write screenshot");
    fprintf(f, "P6\n%d %d\n255\n", SW, SH);
    for (int i = 0; i < SW * SH; i++) {
        fputc((int)(screen32[i] >> 16), f);
        fputc((int)((screen32[i] >> 8) & 255), f);
        fputc((int)(screen32[i] & 255), f);
    }
    fclose(f);
    fprintf(stderr, "wrote %s (tick %d)\n", name, tick_n);
}

static int f_gfx_mode(int on) { (void)on; return 1; }
static int f_gfx_size(int *w, int *h) { *w = SW; *h = SH; return 1; }
static void *f_malloc(size_t n) { return malloc(n); }
static void f_free(void *p) { free(p); }
static u32 f_ms(void) { return (u32)tick_n * 15; }
static int f_poll(void) { return 0; }
static int f_mouse_px(int *x, int *y, int *b) { (void)x; (void)y; (void)b; return 0; }
static int f_wheel(void) { return 0; }
static void f_setpal(const u8 *p) { memcpy(pal, p, 768); }
static const u8 *f_glyph(int c) { return font8x16[(u8)c]; }
static void f_puts(const char *s) { fputs(s, stderr); }
static const char *f_tls_error(void) { return "no error"; }

static int f_blit(const u8 *fr, int fw, int fh, int x, int y, int w, int h)
{
    (void)fh;
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) {
            const u8 *c = pal + fr[j * fw + i] * 3;
            screen32[j * SW + i] = (u32)c[0] << 16 | (u32)c[1] << 8 | c[2];
        }
    return 1;
}

static int download_mode, persistence_available = 1, installer_requests, install_steps, delete_count;
static char dl_name[4][32];
static unsigned char dl_data[4][64];
static u32 dl_size[4];
static int dl_find(const char *name)
{
    for (int i = 0; i < 4; i++) if (dl_size[i] && !strcmp(dl_name[i], name)) return i;
    return -1;
}
static int f_fs_read(const char *name, char *buf, u32 max)
{
    int i = dl_find(name); if (i < 0) return -1;
    u32 n = dl_size[i] < max ? dl_size[i] : max; memcpy(buf, dl_data[i], n); return (int)n;
}
static int f_fs_write(const char *name, const char *buf, u32 len)
{
    if (len > sizeof dl_data[0]) return -1;
    int i = dl_find(name);
    if (i < 0) for (int k = 0; k < 4; k++) if (!dl_size[k]) { i = k; break; }
    if (i < 0) return -1;
    strcpy(dl_name[i], name); memcpy(dl_data[i], buf, len); dl_size[i] = len; return (int)len;
}
static int f_fs_delete(const char *name)
{
    int i = dl_find(name); if (i < 0) return -1;
    dl_size[i] = 0; dl_name[i][0] = 0; delete_count++; return 0;
}
static int f_persistence(char *status, int max)
{
    if (status && max > 0) { strncpy(status, persistence_available ? "verified test USB" : "none", (unsigned)max - 1); status[max - 1] = 0; }
    return persistence_available;
}
static int f_pki_open(const char *name, pki_info_t *out)
{
    int i = dl_find(name);
    if (i < 0 || dl_size[i] < 4 || memcmp(dl_data[i], "PKI1", 4)) return -1;
    memset(out, 0, sizeof *out); strcpy(out->title, "Test <Package>"); return 0;
}
static void f_pki_close(void) {}
static const char *f_pki_error(void) { return "host invalid-package fixture"; }
static int f_pki_step(int icon, int *percent) { (void)icon; (void)percent; install_steps++; return -1; }
static const char *f_win_launch(const char *name)
{
    if (name && !strcmp(name, "installer.pico")) installer_requests++;
    return name;
}

static int image_reply(const char *url, const char *name, int truncate,
                       char *buf, u32 max, u32 *got, char *st, int sm)
{
    char path[160]; strcpy(path, "../../../tests/web/"); strncat(path, name, sizeof path - strlen(path) - 1);
    FILE *f = fopen(path, "rb"); if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
    if (truncate) n /= 2;
    if (n <= 0 || (u32)n > max) { fclose(f); return -20; }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); return -21; }
    fclose(f); *got = (u32)n; strncpy(st, "HTTP/1.1 200 OK", (unsigned)sm - 1); st[sm - 1] = 0;
    image_fetch_count++; strncpy(last_image_url, url, sizeof last_image_url - 1);
    return 0;
}

static int f_net_get(const char *url, char *buf, u32 max, u32 *got, char *st, int sm)
{
    const char *body = PAGE_ONE;
    (void)sm;
    if (strlen(url) >= sizeof last_url) fail("test URL overflow");
    strcpy(last_url, url);
#ifdef WIKIPEDIA_HOST_TEST
    if (strstr(url, "en.wikipedia.org/wiki/Netherlands"))
        return image_reply(url, "wikipedia-netherlands.html", 0, buf, max, got, st, sm);
    if (strstr(url, "Flag_of_the_Netherlands"))
        return image_reply(url, "wikipedia-netherlands-flag.png", 0, buf, max, got, st, sm);
    if (strstr(url, "modules=site.styles"))
        return image_reply(url, "wikipedia-vector-1.css", 0, buf, max, got, st, sm);
    if (strstr(url, "/w/load.php"))
        return image_reply(url, "wikipedia-vector-0.css", 0, buf, max, got, st, sm);
    return -3;
#endif
    if (strstr(url, "/flag.png")) return image_reply(url, "wikipedia-netherlands-flag.png", 0, buf, max, got, st, sm);
    if (strstr(url, "/thumb.jpg")) return image_reply(url, "youtube-me-at-the-zoo.jpg", 0, buf, max, got, st, sm);
    if (strstr(url, "/truncated.png")) return image_reply(url, "wikipedia-netherlands-flag.png", 1, buf, max, got, st, sm);
    fetch_count++;
    if (strstr(url, "/large-ok") || strstr(url, "/large-too-big")) {
        static const char pre[] = "<html><head><title>Large bounded page</title></head><body><h1>Large page loaded</h1><!--";
        static const char post[] = "--></body></html>";
        u32 wanted = strstr(url, "/large-too-big") ? max : 2u * 1024u * 1024u + 512u * 1024u;
        u32 a = (u32)sizeof(pre) - 1, z = (u32)sizeof(post) - 1;
        require(wanted <= max && wanted > a + z, "large-response fixture exceeds its supplied buffer");
        memcpy(buf, pre, a); memset(buf + a, 'A', wanted - a - z); memcpy(buf + wanted - z, post, z);
        buf[wanted] = 0; *got = wanted; strcpy(st, "HTTP/1.1 200 OK"); return 0;
    }
    if (strstr(url, ".pki")) {
        body = download_mode == 2 ? "not a package" : "PKI1-host-download-workflow";
    }
    else if (strstr(url, "/dynamic.js")) body = "document.getElementById('status').textContent+='+EXTERNAL';";
    else if (strstr(url, "/module.js")) body = "export const label='+MODULE';";
    else if (strstr(url, "/dynamic")) body = DYNAMIC_PAGE;
    else if (strstr(url, "/two")) body = PAGE_TWO;
    else if (strstr(url, "/search?") || strstr(url, "duckduckgo")) body = RESULTS;
    u32 n = (u32)strlen(body);
    if (n > max) n = max;
    memcpy(buf, body, n);
    buf[n] = 0;
    *got = n;
    strcpy(st, "HTTP/1.1 200 OK");
    return 0;
}

static picoapi_t fake;
picoapi_t *api = &fake;

#include "../../apps/browser.c"

static int has_item_flag(u16 flag)
{
    for (int i = 0; i < nitems; i++) if (items[i].flags & flag) return 1;
    return 0;
}

static int visible_text(const char *s)
{
    int n = (int)strlen(s);
    for (int i = 0; i < nitems; i++) {
        if (items[i].flags & (F_BOX | F_RULE | F_BULLET)) continue;
        for (int k = 0; k + n <= items[i].len; k++)
            if (!memcmp(pool + items[i].off + k, s, (size_t)n)) return 1;
    }
    return 0;
}

static int find_link_href(const char *href)
{
    for (int i = 1; i <= nlinks; i++) if (str_eq(pool + link_off[i], href)) return i;
    return 0;
}

static void check_images(void)
{
    fprintf(stderr, "images: fetches=%d slots=%d bytes=%u states=%d,%d,%d scroll=%d content=%d\n",
            image_fetch_count, web_image_count, web_image_bytes,
            web_image_count > 0 ? web_images[0].state : 99,
            web_image_count > 1 ? web_images[1].state : 99,
            web_image_count > 2 ? web_images[2].state : 99, scroll, content_h);
    require(image_fetch_count == 3, "visible PNG/JPEG/truncated images were not fetched once each");
    require(web_image_count == 3, "three real image slots were not laid out");
    require(web_images[0].state == 1 && web_images[1].state == 1 && web_images[2].state == -1,
            "decoded/failed image states are wrong");
    require(web_image_bytes == 125 * 83 + 320 * 180, "decoded image cache accounting is wrong");
    require(str_eq(web_images[0].src, "/flag.png?x=1&y=2"), "image attribute entity was not decoded");
    unsigned used[256] = {0}; int colours = 0;
    for (u32 i = 0; i < web_images[1].bytes; i++) used[web_images[1].pixels[i]] = 1;
    for (int i = 0; i < 256; i++) if (used[i]) colours++;
    require(colours > 16, "real JPEG became a flat/monochrome placeholder");
    int found = 0;
    for (int i = 0; i < nitems; i++) if (items[i].image == 1) {
        int id = items[i].link;
        require(id > 0 && str_eq(pool + link_off[id], "/two"), "image link destination missing");
        require(link_at(items[i].x + 4, TOOL_H + items[i].y + items[i].h - 2) == id,
                "bottom of image link is not clickable"); found = 1;
    }
    require(found, "laid out image link missing");
}

static void check_styled_page(void)
{
    require(ncss >= 5, "style rules were not parsed");
    require(nforms == 1 && nctrls == 3, "hidden/text/submit controls missing");
    require(has_item_flag(F_BOX), "CSS background/border box missing");
    require(has_item_flag(F_COLOR), "CSS text colour missing");
    require(has_item_flag(F_INPUT) && has_item_flag(F_BUTTON), "form controls not laid out");
    require(!visible_text("HIDDEN"), "display:none content became visible");
    require(visible_text("coloured"), "ordinary styled text missing");
}

static void check_css_float_regressions(void)
{
    require(css_font_pixels("88%", 3) == 14 && css_font_pixels("125%", 4) == 20 &&
            css_font_pixels("0.875rem", 8) == 14 && css_font_pixels("24px", 4) == 24,
            "CSS font units are not converted to real pixels");

    const char *bad = "<html><head><style>.x:not(.y) > :is(p,table,thead + tbody){display:none}</style></head>"
                      "<body><video><track src=x></video><table><tr><td>AfterTrack</td></tr></table></body></html>";
    free(external_css); external_css = NULL; external_css_len = 0;
    layout(bad, (int)strlen(bad), 0);
    for (int i = 0; i < ncss; i++) require(strcmp(css[i].sel, "table") || !(css[i].st.set & S_HIDE),
            ":is() comma became a global table display:none rule");
    require(style_sp == 0 && visible_text("AfterTrack"), "void track corrupted the style stack");

    const char *external = ".mark{color:#ff0000}";
    external_css = (char *)malloc(strlen(external) + 1); require(external_css != NULL, "external CSS test allocation");
    strcpy(external_css, external); external_css_len = (int)strlen(external);
    const char *ordered = "<html><head><style>.mark{color:#0000ff}</style></head><body><p class=mark>Marker</p></body></html>";
    layout(ordered, (int)strlen(ordered), 0);
    require(ncss == 2 && !strcmp(css[0].sel, ".mark") && !strcmp(css[1].sel, ".mark") &&
            css[1].st.fg == palette_rgb(0, 0, 255), "external/inline CSS document order was not preserved");
    free(external_css); external_css = NULL; external_css_len = 0;

    const char *floats = "<html><head><style>.infobox{float:right}</style></head><body>"
        "<table class=infobox><tr><td>FIRSTFLOAT</td></tr></table>"
        "<p>one</p><p>two</p><p>three</p><p>four</p><p>five</p><p>six</p>"
        "<table class=infobox><tr><td>SECONDFLOAT</td></tr></table></body></html>";
    layout(floats, (int)strlen(floats), 0);
    int first = 0, second = 0;
    for (int i = 0; i < nitems; i++) {
        if (items[i].len == 10 && !memcmp(pool + items[i].off, "FIRSTFLOAT", 10) && items[i].x > 500) first = 1;
        if (items[i].len == 11 && !memcmp(pool + items[i].off, "SECONDFLOAT", 11) && items[i].x > 500) second = 1;
    }
    require(first && second, "first or second right float did not reflow into the right column");
    require(!float_active && float_bottom > 0 && content_h >= float_bottom,
            "second float stayed open or its bottom was lost from content height");
    fprintf(stderr, "CSS/float regressions passed (units, :is, track, cascade, two-float height=%d bottom=%d)\n",
            content_h, float_bottom);
}

static void script(void)
{
#ifdef WIKIPEDIA_HOST_TEST
    if (tick_n == 2) {
        navigate("https://en.wikipedia.org/wiki/Netherlands", 1);
        int elements = 0, tables = 0, images = 0, headings = 0;
        if (page_dom) for (dom_node *n = page_dom->all; n; n = n->all_next) if (n->type == 1) {
            elements++;
            if (dom_tag_is(n, "table")) tables++;
            if (dom_tag_is(n, "img")) images++;
            if (n->tag && n->tag[0] == 'h' && n->tag[1] >= '1' && n->tag[1] <= '6' && !n->tag[2]) headings++;
        }
        fprintf(stderr, "Wikipedia: title=%s elements=%d tables=%d images=%d headings=%d items=%d links=%d content=%d main=%d scroll=%d css=%d cssbytes=%d cssskipped=%d status=%s\n",
                title, elements, tables, images, headings, nitems, nlinks, content_h, main_y, scroll, ncss,
                external_css_len, external_css_skipped, status);
        require(page_dom && elements > 10000 && tables >= 20 && images >= 100 && headings > 10,
                "real Wikipedia DOM structure was not preserved");
        require(nitems > 1000 && nlinks > 100, "real Wikipedia layout is unexpectedly empty");
        require(external_css_len > 6000 && external_css_skipped >= 1 && ncss > 5,
                "small real external stylesheet was not applied with the large one skipped");
        int float_rule = 0;
        for (int i = 0; i < ncss; i++) if (!strcmp(css[i].sel, ".infobox") &&
            (css[i].st.set & S_FLOAT) && css[i].st.floating == 1) float_rule = 1;
        fprintf(stderr, "float: rule=%d bottom=%d active=%d wrap=%d\n", float_rule, float_bottom, float_active, float_wrap);
        require(float_rule && float_bottom > 0, "real infobox float:right rule was not parsed and laid out");
        require(layout_unordered, "float layout did not mark out-of-order hit/draw scanning");
        require(visible_text("Netherlands"), "real Wikipedia article title is not rendered");
        require(main_y > 0 && scroll == main_y, "semantic main content did not set the initial reading position");
        draw(); present();
        int main_word = 0, main_ink = 0;
        for (int i = 0; i < nitems; i++) if (items[i].x < 600 && items[i].len == 3 &&
            !memcmp(pool + items[i].off, "The", 3) && items[i].y > scroll + 100 && items[i].y < scroll + 300) {
            main_word = 1;
            int sy = TOOL_H + items[i].y - scroll;
            for (int yy = sy; yy < sy + items[i].h && yy < SH; yy++)
                for (int xx = items[i].x; xx < items[i].x + items[i].w; xx++)
                    if (yy >= TOOL_H && screen32[yy * SW + xx] < 0x808080) main_ink++;
            break;
        }
        require(main_word && main_ink > 5, "first Wikipedia paragraph was laid out but not painted");
        dump("wikipedia-netherlands-initial.ppm");
        for (int i = 0; i < 8; i++) if (!service_images()) break;
        int loaded_near = 0;
        for (int i = 0; i < web_image_count; i++) if (web_images[i].state == 1 && image_near_viewport(i)) loaded_near++;
        require(loaded_near > 0, "real visible Wikimedia PNG was not decoded into the article");
        draw(); present(); dump("wikipedia-netherlands-images.ppm");
        int anchor = find_link_href("#bodyContent");
        require(anchor > 0, "real Wikipedia Jump to content link missing");
        int fetches_before = image_fetch_count;
        click_link(anchor);
        require(image_fetch_count == fetches_before && has_prefix(status, "Jumped"),
                "local section anchor caused a fetch or did not scroll");
        draw(); present(); dump("wikipedia-netherlands-bodycontent.ppm");
        fprintf(stderr, "REAL WIKIPEDIA HOST RENDER CHECKS PASSED (main + local anchor; no Chrome claim)\n");
        exit(0);
    }
#endif
    if (tick_n == 1) require(last_sleep_ms == 1, "browser input loop is not using 1 ms polling");
    if (tick_n == 2) {
        require(nforms == 1 && nctrls == 2, "start-page search form missing");
        require(has_item_flag(F_BOX), "start-page CSS card missing");
        require(visible_text("JS_DOM_OK"), "start-page inline JavaScript did not update the DOM");
        dump("browser-v7-home.ppm");
    }
    if (tick_n == 3) {
        int id = find_link_href("javascript:void(0)");
        require(id != 0, "start-page JavaScript demo link missing");
        click_link(id);
        service_js();
        require(visible_text("JS_CLICK_OK"), "browser click handler did not mutate rendered DOM");
        require(fetch_count == 0, "prevented JavaScript demo link caused navigation");
        scroll = content_h - view_h(); if (scroll < 0) scroll = 0;
        draw();
        dump("browser-v8-javascript.ppm");
    }
    if (tick_n == 4) {
        s_cpy(ctrls[0].value, "pico os", sizeof ctrls[0].value);
        submit_form(2);
        require(fetch_count == 1, "start form did not fetch results");
        require(strstr(last_url, "?q=pico+os") != NULL, "start form query encoding wrong");
    }
    if (tick_n == 6) dump("browser-v7-form-results.ppm");
    if (tick_n == 8) {
        navigate("https://test.local/one", 1);
        require(fetch_count == 2, "styled page fetch count wrong");
        check_styled_page();
    }
    if (tick_n == 10) dump("browser-v7-styled-page.ppm");
    if (tick_n == 11) {
        check_images();
        input_focus = 2;
        const char *typed = "rtl8168";
        for (int i = 0; typed[i]; i++) handle_key(typed[i]);
        require(str_eq(ctrls[1].value, typed), "keyboard input did not reach the text field");
        need_draw = 1;
    }
    if (tick_n == 12) {
        dump("browser-v7-form-filled.ppm");
        handle_key('\n');
        require(fetch_count == 3, "styled form did not fetch");
        require(str_eq(last_url, "https://test.local/search?lang=en&q=rtl8168"),
                "hidden and text form fields were not submitted correctly");
    }
    if (tick_n == 14) {
        navigate("https://test.local/two", 1);
        require(fetch_count == 4, "second page fetch count wrong");
    }
    if (tick_n == 16) {
        go_back();
        require(fetch_count == 4, "Back fetched search results instead of using cache");
        require(cache_hits == 1, "first cache hit not recorded");
    }
    if (tick_n == 18) {
        go_back();
        require(fetch_count == 4, "Back fetched styled page instead of using cache");
        require(cache_hits == 2, "second cache hit not recorded");
        check_styled_page();
        require(has_prefix(status, "Cached"), "cached status not visible");
    }
    if (tick_n == 19) dump("browser-v7-cached-page.ppm");
    if (tick_n == 20) {
        reload();
        require(fetch_count == 5, "Reload incorrectly used cache");
        check_styled_page();
    }
    if (tick_n == 22) {
        navigate("about:home", 1);
        require(fetch_count == 5, "Home should not use the network");
        require(nforms == 1 && nctrls == 2, "Home did not rebuild start page");
    }
    if (tick_n == 24) {
        navigate("https://test.local/dynamic", 1);
        fprintf(stderr, "dynamic page: fetches=%d last=%s status=%s\n", fetch_count, last_url, status);
        require(fetch_count == 8, "inline/external/module page fetch count wrong");
        require(visible_text("INLINE+EXTERNAL+MODULE"), "browser did not execute inline, external and module scripts");
    }
    if (tick_n == 28) {
        require(visible_text("INLINE+EXTERNAL+MODULE+TIMER"), "browser timer did not update rendered DOM");
        dump("browser-v8-dynamic-page.ppm");
    }
    if (tick_n == 29) {
        int id = find_link_href("/should-not-load");
        require(id != 0, "dynamic click link missing");
        click_link(id);
        service_js();
        require(visible_text("+CLICK"), "real browser click event did not update DOM");
        require(fetch_count == 8, "preventDefault did not suppress dynamic link navigation");
    }
    if (tick_n == 30) {
        int id = find_link_href("/two");
        require(id != 0, "JavaScript navigation link missing");
        click_link(id);
        fprintf(stderr, "after JS navigation click: fetches=%d error=%s\n", fetch_count, browser_js_error());
        service_js();
        fprintf(stderr, "after JS navigation service: fetches=%d title=%s last=%s\n", fetch_count, title, last_url);
        require(fetch_count == 8, "cached location.assign unexpectedly used the network");
        require(cache_hits == 3, "JavaScript navigation did not use the existing page cache");
        require(str_eq(title, "Second page"), "JavaScript navigation loaded the wrong page");
    }
    if (tick_n == 32) {
        download_mode = 1;
        navigate("https://packages.test/TinyTownDeluxe.pki", 1);
        require(dl_find("TinyTownDeluxe.pki") >= 0, "valid package was not saved");
        require(strstr(page, "Nothing has been installed yet.") && visible_text("Nothing"),
                "download success did not state/render no installation");
        require(strstr(page, "Test &lt;Package&gt;") && visible_text("Test"),
                "package title was not safely escaped/rendered");
        require(find_link_href("pki:TinyTownDeluxe.pki") != 0, "explicit Open installer link missing");
        require(installer_requests == 0 && install_steps == 0, "download auto-launched or installed the package");
        draw(); present(); dump("browser-package-download.ppm");
    }
    if (tick_n == 34) {
        int id = find_link_href("pki:TinyTownDeluxe.pki");
        require(id != 0, "installer link disappeared");
        click_link(id);
        require(installer_requests == 1 && install_steps == 0, "installer link did not preserve explicit workflow");
        require(dl_find("TinyTownDeluxe.pki") >= 0, "installer link deleted the downloaded package");
    }
    if (tick_n == 36) {
        download_mode = 2;
        navigate("https://packages.test/bad.pki", 1);
        require(dl_find("bad.pki") < 0 && delete_count == 1, "invalid package was not removed");
        require(strstr(page, "not a valid PKI package") && visible_text("valid"),
                "invalid package did not show/render an honest error");
        require(installer_requests == 1 && install_steps == 0, "invalid package launched or installed something");
    }
    if (tick_n == 38) {
        int before = fetch_count;
        persistence_available = 0; download_mode = 1;
        navigate("https://packages.test/no-usb.pki", 1);
        require(fetch_count == before, "package downloaded without verified persistence");
        require(dl_find("no-usb.pki") < 0, "no-USB package was saved");
        require(strstr(page, "Verified USB persistence is required") && visible_text("Verified"),
                "no-USB error not visible");
        require(install_steps == 0, "no-USB path installed something");
    }
    if (tick_n == 39) {
        int before = fetch_count;
        page_release();  /* simulate navigation after the media lifetime */
        require(!page, "media page-buffer release did not clear the pointer");
        navigate("https://test.local/large-ok", 1);
        require(fetch_count == before + 1 && page && s_len(page) > 2u * 1024u * 1024u &&
                visible_text("Large"), "2.5 MiB response did not reload after media buffer release");
        navigate("https://test.local/large-too-big", 1);
        require(fetch_count == before + 2 && has_prefix(status, "Response too large") &&
                strstr(page, "bounded 8 MiB page buffer") && visible_text("bounded"),
                "8 MiB overflow was not rejected with the honest bounded-response error");
        fprintf(stderr, "LARGE RESPONSE HOST CHECKS PASSED (2.5 MiB accepted after media release; overflow rejected)\n");
    }
    if (tick_n == 40) {
        int before = fetch_count;
        navigate("https://test.local/one#bodyContent", 1);
        require(fetch_count == before + 1, "direct fragment URL did not load its document");
        require(str_eq(last_url, "https://test.local/one"),
                "URI fragment leaked into the HTTP request URL");
        require(str_eq(cur_url, "https://test.local/one#bodyContent"),
                "request filtering discarded client-side fragment state");
        check_css_float_regressions();
        fprintf(stderr, "ALL BROWSER HOST CHECKS PASSED (fetches=%d, cache hits=%d, JS + explicit PKI download/invalid/no-USB)\n",
                fetch_count, cache_hits);
        exit(0);
    }
}

static void f_sleep(u32 ms)
{
    last_sleep_ms = ms;
    tick_n++;
    script();
}

int main(void)
{
    fake.gfx_mode = f_gfx_mode;
    fake.gfx_size = f_gfx_size;
    fake.malloc = f_malloc;
    fake.free = f_free;
    fake.ms = f_ms;
    fake.poll = f_poll;
    fake.mouse_px = f_mouse_px;
    fake.mouse_wheel = f_wheel;
    fake.setpal = f_setpal;
    fake.glyph_rows = f_glyph;
    fake.puts = f_puts;
    fake.tls_error = f_tls_error;
    fake.blit_rect = f_blit;
    fake.net_get = f_net_get;
    fake.fs_read = f_fs_read; fake.fs_write = f_fs_write; fake.fs_delete = f_fs_delete;
    fake.persistence = f_persistence;
    fake.pki_open = f_pki_open; fake.pki_close = f_pki_close; fake.pki_error = f_pki_error;
    fake.pki_step = f_pki_step; fake.win_launch = f_win_launch;
    fake.sleep = f_sleep;
    {
        char json[] = "{ \n \"playabilityStatus\": { \"status\": \"OK\" }, "
                      "\"streamingData\": { \"formats\": [ { \"itag\": 18, "
                      "\"url\": \"https:\\/\\/example.test\\/v?a=1\\u0026note=hello world\" } ] } }";
        char decoded[160];
        json_compact(json);
        const char *play = s_find(json, "\"playabilityStatus\"");
        const char *itag = s_find(json, "\"itag\":18");
        require(play && s_find(play, "\"status\":\"OK\""), "pretty JSON playability was not normalized");
        require(itag && json_string_after(itag, "url", decoded, sizeof decoded), "pretty JSON media URL was not parsed");
        require(str_eq(decoded, "https://example.test/v?a=1&note=hello world"),
                "JSON whitespace normalization changed string content or escapes");
    }
    {
        char local[URLMAX];
        typed_to_url("file:My Photo.JPEG", local, sizeof local);
        require(str_eq(local, "file:My Photo.JPEG"),
                "Files argv/local image URL was rewritten as a web address");
        typed_to_url("file:flag.png", local, sizeof local);
        require(str_eq(local, "file:flag.png"), "explicit file: URL was not preserved");
    }
    return app_main(0, NULL);
}
