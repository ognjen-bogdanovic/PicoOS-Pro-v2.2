/* Executes with the same i386 freestanding objects as the PicoOS browser.
 * The only host-specific part is qjs32_shim.c (Linux syscalls). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <sys/time.h>
#include "browser_js.h"

static int checks, module_loads;
static char last_status[256];
#define T(c) do { checks++; if (!(c)) { fprintf(stderr, "i386 runtime check %d failed at line %d: %s\n", checks, __LINE__, last_status); exit(1); } } while (0)
static void status(const char *s) { snprintf(last_status, sizeof last_status, "%s", s ? s : ""); }
static u32 now(void) { return 1000; }
static char *load(const char *url, size_t *len)
{
    T(!strcmp(url, "/math-module.js"));
    module_loads++;
    const char *code = "export const value = 6 * 7;";
    *len = strlen(code); char *out = (char *)malloc(*len + 1); memcpy(out, code, *len + 1); return out;
}
static int close_enough(double a, double b) { double d = a - b; return d < 1e-12 && d > -1e-12; }
static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

int main(void)
{
    char b[128];
    snprintf(b, sizeof b, "%s %lld %llu %08x %zu", "fmt", -9223372036854775807LL, 18446744073709551615ULL, 0x2au, (size_t)300);
    T(!strcmp(b, "fmt -9223372036854775807 18446744073709551615 0000002a 300"));
    snprintf(b, 8, "abcdefgh"); T(!strcmp(b, "abcdefg"));
    T(strtoull("ffffffffffffffff", NULL, 16) == 18446744073709551615ULL);
    int values[97]; unsigned x = 1;
    for (int i = 0; i < 97; i++) { x = x * 1103515245u + 12345u; values[i] = (int)(x % 1000u); }
    qsort(values, 97, sizeof values[0], cmp_int);
    for (int i = 1; i < 97; i++) T(values[i - 1] <= values[i]);
    T(lrint(2.5) == 2 && lrint(3.5) == 4 && lrint(-2.5) == -2);
    T(sqrtl(9.0L) == 3.0L);
    T(close_enough(sin(1.0), 0.8414709848078965));
    T(close_enough(cos(1.0), 0.5403023058681398));
    T(close_enough(exp(1.0), 2.718281828459045));
    T(close_enough(log(2.718281828459045), 1.0));
    T(close_enough(pow(2.0, 10.0), 1024.0));
    T(close_enough(cbrt(27.0), 3.0));
    T(close_enough(hypot(3.0, 4.0), 5.0));
    struct timeval tv; T(gettimeofday(&tv, NULL) == 0);
    struct tm tm; T(gmtime_r(&tv.tv_sec, &tm) == &tm);
    T(tm.tm_year == 126 && tm.tm_mon == 9 && tm.tm_mday == 24);
    T(tm.tm_hour == 12 && tm.tm_min == 34 && tm.tm_sec == 56);
    T(mktime(&tm) == tv.tv_sec);

    const char *html =
        "<html><body><p id=out>pending</p><script>"
        "function near(a,b){if(Math.abs(a-b)>1e-12)throw new Error('math '+a+' != '+b);}"
        "near(Math.sqrt(81),9);near(Math.pow(2,10),1024);"
        "near(Math.sin(Math.PI/2),1);near(Math.cos(0),1);near(Math.tan(0),0);"
        "near(Math.asin(1),Math.PI/2);near(Math.acos(1),0);near(Math.atan(1),Math.PI/4);"
        "near(Math.sinh(0),0);near(Math.cosh(0),1);near(Math.tanh(0),0);"
        "near(Math.acosh(1),0);near(Math.asinh(0),0);near(Math.atanh(0),0);"
        "near(Math.cbrt(27),3);near(Math.hypot(3,4),5);near(Math.log2(8),3);"
        "near(Math.log10(1000),3);near(Math.log1p(0),0);near(Math.expm1(0),0);"
        "if((0.1+0.2).toString()!=='0.30000000000000004')throw new Error('dtoa');"
        "if((1234567890123456789n/3n).toString()!=='411522630041152263')throw new Error('bigint');"
        "if(new Date(0).toISOString()!=='1970-01-01T00:00:00.000Z')throw new Error('date');"
        "if(new Date(Date.UTC(2026,9,24)).toISOString()!=='2026-10-24T00:00:00.000Z')throw new Error('UTC');"
        "let a=[5,1,4,2,3];a.sort((x,y)=>x-y);if(a.join(',')!=='1,2,3,4,5')throw new Error('sort');"
        "</script><script type=module>import {value} from '/math-module.js';"
        "if(value!==42)throw new Error('module');document.getElementById('out').textContent='I386_RUNTIME_OK';</script>"
        "</body></html>";
    dom_doc *doc = dom_parse(html, strlen(html)); T(doc != NULL);
    browser_js_host_t h = { status, now, load };
    T(browser_js_init(&h) == 0); T(browser_js_reset(doc, "https://runtime.test/") == 0);
    T(browser_js_run_scripts() >= 2); T(browser_js_error_count() == 0); T(module_loads == 1);
    char *out = dom_text_content(dom_find_id(doc->root, "out"));
    T(out && !strcmp(out, "I386_RUNTIME_OK")); free(out);
    browser_js_shutdown(); dom_free(doc);
    fprintf(stderr, "I386 FREESTANDING RUNTIME CHECKS PASSED (%d checks, QuickJS math/module/date/dtoa/BigInt/sort)\n", checks);
    return 0;
}
