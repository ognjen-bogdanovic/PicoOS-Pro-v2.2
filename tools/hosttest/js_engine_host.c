#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"

static int checks;
#define T(c) do { checks++; if (!(c)) { fprintf(stderr, "JS check %d failed at line %d\n", checks, __LINE__); exit(1); } } while (0)

static void eval_ok(JSContext *ctx, const char *code)
{
    JSValue v = JS_Eval(ctx, code, strlen(code), "<host-test>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        JSValue e = JS_GetException(ctx);
        const char *s = JS_ToCString(ctx, e);
        fprintf(stderr, "JS exception: %s\n", s ? s : "unknown");
        if (s) JS_FreeCString(ctx, s);
        JS_FreeValue(ctx, e);
        exit(1);
    }
    JS_FreeValue(ctx, v);
}

static void expect(JSContext *ctx, const char *expression, const char *wanted)
{
    JSValue v = JS_Eval(ctx, expression, strlen(expression), "<expect>", JS_EVAL_TYPE_GLOBAL);
    T(!JS_IsException(v));
    const char *s = JS_ToCString(ctx, v);
    T(s && !strcmp(s, wanted));
    if (s) JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, v);
}

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    T(rt != NULL);
    JSContext *ctx = JS_NewContext(rt);
    T(ctx != NULL);
    eval_ok(ctx,
        "class Counter { constructor(n) { this.n = n; } inc(x=1) { this.n += x; return this; } }\n"
        "const c = new Counter(40); c.inc(2);\n"
        "const arrow = (a, ...rest) => a + rest.reduce((x,y)=>x+y, 0);\n"
        "var answer = c.n + arrow(0, 1, 2, 3) - 6;\n"
        "var big = (12345678901234567890n % 100000000000n).toString();\n"
        "var re = /pico(os)?/gi.test('PICOOS');\n"
        "var json = JSON.stringify({ok:true, values:[1,2,3].map(x=>x*x)});\n"
        "var promised = 0; Promise.resolve(41).then(x => { promised = x + 1; });\n");
    expect(ctx, "answer", "42");
    expect(ctx, "big", "1234567890");
    expect(ctx, "re", "true");
    expect(ctx, "json", "{\"ok\":true,\"values\":[1,4,9]}");
    while (JS_IsJobPending(rt)) {
        int r = JS_ExecutePendingJob(rt, &ctx);
        T(r >= 0);
    }
    expect(ctx, "promised", "42");
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("QUICKJS ENGINE HOST CHECKS PASSED (%d checks, ES classes/arrow/BigInt/RegExp/JSON/Promise)\n", checks);
    return 0;
}
