/* Host checks for the real browser_sites.c. No emulator or network involved.
 * Optional real-response check: sites_host URL input.html output.html */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "browser_sites.h"

static void require(int ok, const char *msg)
{
    if (!ok) { fprintf(stderr, "FAIL: %s\n", msg); exit(1); }
}
static char *read_file(const char *name, unsigned *len)
{
    FILE *f = fopen(name, "rb"); if (!f) { perror(name); exit(2); }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *p = malloc((size_t)n + 1); if (!p) exit(2);
    require(fread(p, 1, (size_t)n, f) == (size_t)n, "input read");
    p[n] = 0; fclose(f); *len = (unsigned)n; return p;
}
static long rss_kib(void)
{
    FILE *f = fopen("/proc/self/status", "r"); if (!f) return -1;
    char line[256]; long value = -1;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "VmRSS: %ld kB", &value) == 1) break;
    fclose(f); return value;
}

int main(int argc, char **argv)
{
    unsigned cap = 512 * 1024, out_len = 0, in_len = 0;
    char *out = malloc(cap); if (!out) return 2;
    if (argc == 4) {
        char *in = read_file(argv[2], &in_len); int count = -1;
        int rc = browser_site_transform(argv[1], in, in_len, out, cap, &out_len, &count);
        printf("transform=%d input=%u output=%u results=%d\n", rc, in_len, out_len, count);
        if (rc >= 0) {
            FILE *f = fopen(argv[3], "wb"); if (!f) { perror(argv[3]); return 2; }
            fwrite(out, 1, out_len, f); fclose(f);
        }
        free(in); free(out); return rc < 0 ? 1 : 0;
    }

    char rewritten[512];
    require(browser_site_rewrite("https://duckduckgo.com/?q=PicoOS+Pro", rewritten, sizeof rewritten) == 1,
            "main DDG query rewrites to static HTML");
    require(!strcmp(rewritten, "https://html.duckduckgo.com/html?q=PicoOS+Pro"),
            "DDG query is preserved");
    require(!browser_site_rewrite("https://example.com/?q=x", rewritten, sizeof rewritten),
            "unrelated URL is not rewritten");
    require(browser_site_rewrite("https://html.duckduckgo.com/html/?q=PicoOS", rewritten, sizeof rewritten) == 1 &&
            !strcmp(rewritten, "https://html.duckduckgo.com/html?q=PicoOS"),
            "legacy slash HTML endpoint normalizes to working static route");

    const char yt[] =
        "<html><script>var ytInitialData = {\"root\":[{\"videoRenderer\":{"
        "\"videoId\":\"abc123XYZ09\",\"title\":{\"runs\":[{\"text\":\"Real \"},{\"text\":\"title \\u0026 more\"}]},"
        "\"thumbnail\":{\"thumbnails\":[{\"url\":\"https://i.ytimg.com/vi/abc123XYZ09/mqdefault.jpg\",\"width\":320,\"height\":180}]},"
        "\"ownerText\":{\"simpleText\":\"Real channel\"},\"publishedTimeText\":{\"simpleText\":\"2 days ago\"},"
        "\"viewCountText\":{\"simpleText\":\"1,234 views\"},\"lengthText\":{\"simpleText\":\"3:21\"},"
        "\"descriptionSnippet\":{\"runs\":[{\"text\":\"A real description\"}]}}},"
        "{\"nested\":{\"videoRenderer\":{\"videoId\":\"secondId001\",\"title\":{\"simpleText\":\"Second title\"},"
        "\"thumbnail\":{\"thumbnails\":[{\"url\":\"javascript:alert(1)\"}]},"
        "\"longBylineText\":{\"simpleText\":\"Other channel\"}}}}]};</script></html>";
    int count = 0;
    int rc = browser_site_transform("https://www.youtube.com/results?search_query=Real+test",
                                    yt, (unsigned)strlen(yt), out, cap, &out_len, &count);
    if (rc != 1 || count != 2) fprintf(stderr, "youtube rc=%d count=%d len=%u output=%s\n", rc, count, out_len, out);
    require(rc == 1 && count == 2, "nested YouTube videoRenderer objects extracted");
    require(strstr(out, "watch?v=abc123XYZ09") && strstr(out, "watch?v=secondId001"),
            "real video IDs become watch links");
    require(strstr(out, "<a href=\"https://www.youtube.com/watch?v=abc123XYZ09\"><img width=320 height=180") &&
            strstr(out, "src=\"https://i.ytimg.com/vi/abc123XYZ09/mqdefault.jpg\""),
            "real thumbnail and title share the same watch URL");
    require(!strstr(out, "javascript:") && !strstr(out, "secondId001/mqdefault"),
            "missing or unsafe thumbnails do not get fabricated image URLs");
    require(strstr(out, "Real title &amp; more") && strstr(out, "Real channel"),
            "YouTube JSON strings and entities decoded");
    require(strstr(out, "2 days ago | 1,234 views | 3:21") != NULL, "video metadata preserved");
    require(strstr(out, "name=search_query") && strstr(out, "Real test"), "YouTube search form preserved");

    const char ddg[] =
        "<html><div class=result><h2><a class=\"result__a\" href=\"//duckduckgo.com/l/?uddg=https%3A%2F%2Fexample.com%2Fa%3Fx%3D1%26y%3D2&amp;rut=x\">"
        "A &amp; B <b>result</b></a></h2><a class=\"result__snippet\">A useful &quot;snippet&quot;.</a></div></html>";
    rc = browser_site_transform("https://html.duckduckgo.com/html?q=A%20test", ddg,
                                (unsigned)strlen(ddg), out, cap, &out_len, &count);
    require(rc == 1 && count == 1, "DDG static result extracted");
    require(strstr(out, "https://example.com/a?x=1&amp;y=2") != NULL, "DDG redirect decoded to destination");
    require(strstr(out, "A &amp; B result") && strstr(out, "&quot;snippet&quot;"),
            "DDG text strips markup and escapes entities");
    require(!strstr(out, "<b>result</b>"), "source formatting does not leak into generated card");

    rc = browser_site_transform("https://www.youtube.com/", "<script>ytInitialData={broken</script>",
                                40, out, cap, &out_len, &count);
    require(rc == -1, "malformed YouTube data fails honestly");

    const char *stress_env = getenv("SITES_STRESS");
    int stress = stress_env ? atoi(stress_env) : 0;
    if (stress > 0) {
        for (int i = 0; i < 5; i++)
            require(browser_site_transform("https://www.youtube.com/results?search_query=Real+test",
                                           yt, (unsigned)strlen(yt), out, cap, &out_len, &count) == 1 && count == 2,
                    "YouTube stress warm-up");
        long before = rss_kib();
        clock_t started = clock();
        for (int i = 0; i < stress; i++)
            require(browser_site_transform("https://www.youtube.com/results?search_query=Real+test",
                                           yt, (unsigned)strlen(yt), out, cap, &out_len, &count) == 1 && count == 2,
                    "repeated YouTube parse/transform/free");
        double seconds = (double)(clock() - started) / CLOCKS_PER_SEC;
        long after = rss_kib();
        printf("SITES_STRESS iterations=%d cpu=%.3fs rss=%ld->%ld KiB\n", stress, seconds, before, after);
        require(before < 0 || after <= before + 1024, "YouTube iterations do not grow process RSS beyond 1 MiB");
    }
    free(out);
    puts("SITES_HOST rewrite/youtube/duckduckgo/malformed: PASS");
    return 0;
}
