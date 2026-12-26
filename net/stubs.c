/* stubs.c -- the corners of net.h that have no hardware behind them yet. */
#include "pico.h"
#include "net.h"

int  pcnet_init(void) { return 0; }
int  ne2000_init(u32 io) { (void)io; return -1; }

int  wifi_ser_probe(void) { return 0; }
int  wifi_ser_joined(void) { return 0; }
const char *wifi_ser_ssid(void) { return ""; }
int  wifi_ser_join(const char *s, const char *p) { (void)s; (void)p; return -1; }
int  wifi_ser_get(const char *u, u8 *o, u32 m, u32 *g, char *s, int sm)
{ (void)u; (void)o; (void)m; (void)g; if (s && sm > 0) s[0] = 0; return -1; }
