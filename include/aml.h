#ifndef AML_H
#define AML_H
#include <pico.h>

/* A tiny, read-only walker over ACPI AML (the byte code in the DSDT and
 * SSDTs). It does not execute anything. It reads the namespace structure and
 * the constant data that describes where a laptop's I2C touchpad lives:
 *
 *   - which devices are HID-over-I2C (_HID/_CID PNP0C50 or ACPI0C50),
 *   - their I2cSerialBus resource: slave address, bus speed, controller path,
 *   - the controller: MMIO base (AMD, Intel Baytrail/Haswell) or _ADR
 *     (Intel PCI LPSS),
 *   - the SSCN/FMCN tables that give the controller's clock counts,
 *   - the HID descriptor register, when the _DSM states it as a constant.
 */
#define AML_MAXDEV 400

typedef struct {
    char path[44];          /* "\_SB.PCI0.I2C1", trailing '_' of every segment removed */
    char hid[10], cid[10];
    u32  adr;  u8 has_adr;
    u32  mem_base, mem_len;                 /* first fixed memory range in _CRS     */
    u8   has_i2c;  u16 i2c_addr;  u32 i2c_speed;  char i2c_src[44];
    u16  hid_reg;  u8 has_hid_reg;
    u16  ss[3], fm[3];  u8 has_ss, has_fm;  /* {HCNT, LCNT, SDA hold} */
    u8   is_i2chid;
} aml_dev_t;

/* Scan one table. Appends to out[*n]. For tests and for aml_scan(). */
void aml_parse(const u8 *tbl, u32 len, aml_dev_t *out, int *n, int max);

/* Scan the DSDT and every SSDT. Returns the devices (static storage). */
const aml_dev_t *aml_scan(int *n);
void aml_diag(void (*out)(const char *line));      /* what the scanner saw and where it gave up */

/* "\_SB_.PCI0" style compare: ignores the trailing '_' padding of segments */
int aml_path_eq(const char *a, const char *b);

#endif
