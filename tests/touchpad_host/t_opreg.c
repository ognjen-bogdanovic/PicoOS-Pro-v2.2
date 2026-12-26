/* A DSDT that starts with OperationRegion(SANV, SystemMemory, <a NAME>, 0x1000) -- the
 * offset is the name of a variable, as in the real laptop's DSDT -- and only then has
 * the devices. The scanner used to give up at that region and see nothing. */
#include "pico.h"
#include <assert.h>
#include <stdlib.h>
const void *acpi_table_nth(const char *sig, int n, u32 *len){ (void)sig;(void)n;(void)len; return 0; }
static void utoa(u32 v, char *b, int base){ const char *h="0123456789abcdef"; char t[34]; int n=0; if(!v) t[n++]='0'; while(v){ t[n++]=h[v%(u32)base]; v/=(u32)base; } int k=0; while(n) b[k++]=t[--n]; b[k]=0; }
#include "../../kernel/aml.c"
int main(void)
{
    u8 t[256]; memset(t, 0, sizeof t);
    memcpy(t, "DSDT", 4);
    int o = 36;
    /* OperationRegion (SANV, SystemMemory, SAAB, 0x1000) */
    t[o++] = 0x5B; t[o++] = 0x80; memcpy(t + o, "SANV", 4); o += 4; t[o++] = 0x00;
    memcpy(t + o, "SAAB", 4); o += 4;                    /* offset given as a name */
    t[o++] = 0x0B; t[o++] = 0x00; t[o++] = 0x10;         /* length: WordConst 0x1000 */
    /* a NoOp, which some BIOSes pad with */
    t[o++] = 0xA3;
    /* Scope (\_SB) { Device (I2C0) { Name (_HID, "INTC1055") } } */
    int sc = o; t[o++] = 0x10; int sc_len = o++; t[o++] = 0x5C; memcpy(t + o, "_SB_", 4); o += 4;
    t[o++] = 0x5B; t[o++] = 0x82; int dv = o++; memcpy(t + o, "I2C0", 4); o += 4;
    t[o++] = 0x08; memcpy(t + o, "_HID", 4); o += 4; t[o++] = 0x0D; memcpy(t + o, "INTC1055", 8); o += 8; t[o++] = 0x00;
    t[dv] = (u8)(o - dv);                                /* Device PkgLength: counted from its length byte */
    t[sc_len] = (u8)(o - sc_len);
    u32 len = (u32)o;
    t[4] = (u8)len;

    aml_dev_t d[AML_MAXDEV]; int n = 0;
    aml_parse(t, len, d, &n, AML_MAXDEV);
    printf("devices found: %d\n", n);
    int found = 0;
    for (int i = 0; i < n; i++) { printf("  %s %s\n", d[i].path, d[i].hid); if (!strcmp(d[i].hid, "INTC1055")) found = 1; }
    assert(found);
    printf("OperationRegion tests passed\n");
    return 0;
}
