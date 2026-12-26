/* store_drivers.inc -- the Store's "Drivers" page (included by store.c).
 *
 * 1. lists this PC's hardware (api->hw_info: every PCI function + the CPU)
 *    and which driver runs each part;
 * 2. downloads the signed driver catalog (same ed25519 key as the Store);
 * 3. marks the drivers that fit this PC;
 * 4. INSTALL: download the .pdrv, check its sha256 against the signed
 *    catalog, save it as Drivers/<id>.pdrv on the stick and start it right
 *    away with api->drv_load.  At every boot the kernel loads Drivers/
 *    again by itself.
 */
#define DRVCAT "1FkHbp-oqILmfqGny4lURLEAcY_oUUIJu"
#define DMAX 24
#define HMAX 40
static struct drow { char id[24], name[40], cat[10], match[200], desc[160], did[56], hash[65]; u32 bytes; } drow[DMAX];
static int dn, dfocus, dloaded, dcat_ok;
static struct hrow { char loc[8], ven[5], dev[5], cls[7], drv[24]; int builtin; } hrow[HMAX];
static int hn;
static char cpu_vendor[13], cpu_brand[49];
static int dbtn_y[DMAX];                     /* last drawn y of each INSTALL button */
static int dlist_y;                          /* last drawn y of the first driver card */

static int seq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int hex4(const char *s) { int v = 0; for (int i = 0; i < 4; i++) { int h = hexval(s[i]); if (h < 0) return -1; v = v * 16 + h; } return v; }

static void cpu_names(void)
{
    u32 a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
    ((u32 *)cpu_vendor)[0] = b; ((u32 *)cpu_vendor)[1] = d; ((u32 *)cpu_vendor)[2] = c; cpu_vendor[12] = 0;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000u), "c"(0));
    cpu_brand[0] = 0;
    if (a >= 0x80000004u) {
        u32 *o = (u32 *)cpu_brand;
        for (u32 l = 0; l < 3; l++) {
            __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000002u + l), "c"(0));
            o[l * 4] = a; o[l * 4 + 1] = b; o[l * 4 + 2] = c; o[l * 4 + 3] = d;
        }
        cpu_brand[48] = 0;
        int s = 0; while (cpu_brand[s] == ' ') s++;
        if (s) { int i = 0; while (cpu_brand[s + i]) { cpu_brand[i] = cpu_brand[s + i]; i++; } cpu_brand[i] = 0; }
    }
    if (!cpu_brand[0]) copy(cpu_brand, cpu_vendor, sizeof cpu_brand);
}

static void hw_scan(void)
{
    char line[96];
    hn = 0;
    for (int i = 0; hn < HMAX && api->hw_info(i, line, sizeof line); i++) {
        struct hrow *h = &hrow[hn];
        char *p = line, *f[6]; int k = 0;
        f[k++] = p;
        while (*p && k < 6) { if (*p == '|') { *p = 0; f[k++] = p + 1; } p++; }
        if (k < 6) continue;
        if (f[3][0] == '0' && f[3][1] == '6') continue;          /* bridges: not interesting */
        copy(h->loc, f[0], sizeof h->loc); copy(h->ven, f[1], sizeof h->ven); copy(h->dev, f[2], sizeof h->dev);
        copy(h->cls, f[3], sizeof h->cls); copy(h->drv, f[4], sizeof h->drv); h->builtin = f[5][0] == '1';
        hn++;
    }
}

static const char *cls_name(const char *c)
{
    static const char *t[][2] = {
        {"0200", "Network"}, {"0280", "Wi-Fi / wireless"}, {"0300", "Graphics card"}, {"0302", "Graphics card"}, {"0380", "Graphics"},
        {"0401", "Sound card"}, {"0403", "Sound (HD Audio)"}, {"0400", "Video capture"}, {"0101", "IDE disks"}, {"0106", "SATA disks"},
        {"0108", "NVMe SSD"}, {"0107", "SAS disks"}, {"0104", "RAID"}, {"0c03", "USB"}, {"0c05", "SMBus"}, {"0c80", "Serial bus"},
        {"0d11", "Bluetooth"}, {"0780", "Communication"}, {"0880", "System device"}, {"1180", "Thermal / signal"}, {"0805", "SD card reader"},
        {"0c00", "FireWire"}, {"0c09", "USB4 / Thunderbolt"}, {"0700", "Serial port"}, {"0b40", "Coprocessor"}, {"1200", "Accelerator"} };
    for (u32 i = 0; i < sizeof t / sizeof t[0]; i++) if (c[0] == t[i][0][0] && c[1] == t[i][0][1] && c[2] == t[i][0][2] && c[3] == t[i][0][3]) return t[i][1];
    return "Device";
}
static const char *ven_name(const char *v)
{
    static const char *t[][2] = {
        {"8086", "Intel"}, {"10de", "NVIDIA"}, {"1002", "AMD"}, {"1022", "AMD"}, {"10ec", "Realtek"}, {"14e4", "Broadcom"},
        {"168c", "Qualcomm Atheros"}, {"17cb", "Qualcomm"}, {"1af4", "VirtIO"}, {"1234", "QEMU"}, {"1b36", "QEMU"}, {"1274", "Ensoniq"},
        {"144d", "Samsung"}, {"15b7", "WD / SanDisk"}, {"1987", "Phison"}, {"1b4b", "Marvell"}, {"1106", "VIA"}, {"1912", "Renesas"},
        {"1b21", "ASMedia"}, {"80ee", "VirtualBox"}, {"15ad", "VMware"}, {"1179", "Kioxia"}, {"1e0f", "Kioxia"}, {"126f", "Silicon Motion"},
        {"1c5c", "SK hynix"}, {"2646", "Kingston"}, {"c0a9", "Crucial"}, {"1344", "Micron"}, {"1217", "O2 Micro"}, {"1180", "Ricoh"},
        {"14c3", "MediaTek"}, {"1814", "Ralink"}, {"1969", "Atheros"}, {"11ab", "Marvell"}, {"1d6a", "Aquantia"}, {"1102", "Creative"} };
    for (u32 i = 0; i < sizeof t / sizeof t[0]; i++) if (seq(v, t[i][0])) return t[i][1];
    return v;
}

/* does catalog row d fit this PC?  match = "vvvv:dddd,vvvv:*,class:CC.SS,cpu:intel" */
static int fits(const struct drow *d)
{
    const char *m = d->match;
    while (*m) {
        char tok[24]; int n = 0;
        while (*m && *m != ',' && n < 23) tok[n++] = *m++;
        tok[n] = 0;
        if (*m == ',') m++;
        if (starts(tok, "cpu:")) {
            if ((seq(tok + 4, "intel") && seq(cpu_vendor, "GenuineIntel")) || (seq(tok + 4, "amd") && seq(cpu_vendor, "AuthenticAMD"))) return 1;
            continue;
        }
        for (int i = 0; i < hn; i++) {
            const struct hrow *h = &hrow[i];
            if (starts(tok, "class:")) {
                if (tok[6] == h->cls[0] && tok[7] == h->cls[1] && tok[9] == h->cls[2] && tok[10] == h->cls[3]) return 1;
            } else if (n >= 6 && tok[4] == ':') {
                if (hex4(tok) == hex4(h->ven) && (tok[5] == '*' || hex4(tok + 5) == hex4(h->dev))) return 1;
            }
        }
    }
    return 0;
}

/* 2 = running, 1 = installed but found nothing / failed, 0 = not installed */
static int drv_state(const char *id, char *status, int max)
{
    char line[200];
    for (int i = 0; api->drv_info(i, line, sizeof line); i++) {
        char *p = line, *f[7]; int k = 0;
        f[k++] = p;
        while (*p && k < 7) { if (*p == '|') { *p = 0; f[k++] = p + 1; } p++; }
        if (k < 7 || !seq(f[0], id)) continue;
        if (status) copy(status, f[5], max);
        return f[4][0] != '-' && f[4][0] != '0' ? 2 : 1;
    }
    return 0;
}

static int dparse(char *p)
{
    const char hdr[] = "PICO-DRIVERS-1\n";
    for (int i = 0; hdr[i]; i++) if (*p++ != hdr[i]) return 0;
    dn = 0;
    while (*p && dn < DMAX) {
        struct drow *d = &drow[dn];
        char size[12];
        if (!field(&p, d->id, sizeof d->id, 0) || !field(&p, d->name, sizeof d->name, 0) || !field(&p, d->cat, sizeof d->cat, 0) ||
            !field(&p, d->match, sizeof d->match, 0) || !field(&p, d->desc, sizeof d->desc, 0) || !field(&p, size, sizeof size, 0) ||
            !field(&p, d->did, sizeof d->did, 0) || !field(&p, d->hash, sizeof d->hash, 1)) return 0;
        d->bytes = 0;
        for (int i = 0; size[i]; i++) { if (size[i] < '0' || size[i] > '9') return 0; d->bytes = d->bytes * 10 + (u32)(size[i] - '0'); }
        if (!starts(d->did, "app:") && (!valid_id(d->did) || len(d->hash) != 64 || !d->bytes || d->bytes > 1048576)) return 0;
        dn++;
    }
    /* drivers that fit this PC first, the signed order otherwise */
    for (int i = 1; i < dn; i++)
        for (int j = i; j > 0 && fits(&drow[j]) && !fits(&drow[j - 1]); j--) { struct drow t = drow[j]; drow[j] = drow[j - 1]; drow[j - 1] = t; }
    return 1;
}

static void drv_open(void)
{
    scroll = 0; dfocus = 0;
    if (api->version < 35 || !api->drv_load) { msg("This PicoOS is too old for drivers. Install the new PicoOS first."); return; }
    if (!dloaded) { cpu_names(); dloaded = 1; }
    hw_scan();
    if (dcat_ok) { msg("Drivers  |  made for PicoOS from scratch, signed and checked"); return; }
    msg("Loading the driver catalog...");
    draw();
    u32 n = 0;
    if (!ensure_data(SMALDL)) { msg("Not enough memory."); return; }
    if (fetch(DRVCAT, 16000, &n) < 0 || n < 86 || n >= 16000) { msg("Could not load the driver catalog. Check network and retry (R)."); return; }
    if (data[0] != 'P' || data[1] != 'C' || data[2] != 'A' || data[3] != 'T' || data[4] != '1' || data[5] != '\n' ||
        !ed25519_verify(data + 6, data + 70, n - 70, store_public_key)) { msg("Driver catalog signature invalid. Nothing can be installed."); return; }
    data[n] = 0;
    if (!dparse((char *)data + 70)) { dn = 0; msg("Driver catalog format invalid."); return; }
    dcat_ok = 1;
    msg("Drivers  |  made for PicoOS from scratch, signed and checked");
}

static void drv_install(int i)
{
    if (i < 0 || i >= dn) return;
    struct drow *d = &drow[i];
    char st[128];
    if (starts(d->did, "app:")) {                         /* a Store app (NVHost) */
        for (int k = 0; k < count; k++)
            if (seq(item[k].name, d->did + 4)) { category = 0; filter_items(); selected = k; scroll = 0; previews(); return; }
        msg("Open the Store home page to get this app."); return;
    }
    if (drv_state(d->id, 0, 0) == 2) { msg("This driver is already running."); return; }
    if (!api->persistence || api->persistence(st, sizeof st) <= 0) { msg("No PicoOS USB storage found. Drivers are saved on the PicoOS stick."); return; }
    if (!ensure_data(d->bytes + 16)) { msg("Not enough memory."); return; }
    busy = 1; msg("Downloading driver..."); draw();
    u32 n = 0;
    if (fetch(d->did, d->bytes + 16, &n) < 0 || n != d->bytes || !checkhash(data, n, d->hash)) { busy = 0; msg("Download failed or checksum mismatch. Nothing installed."); return; }
    if (data[0] != 'P' || data[1] != 'D' || data[2] != 'R' || data[3] != 'V' || data[4] != '1') { busy = 0; msg("This is not a PicoOS driver."); return; }
    char path[48];
    copy(path, "Drivers/", sizeof path); copy(path + 8, d->id, sizeof path - 8); copy(path + len(path), ".pdrv", sizeof path - len(path));
    if (api->fs_write(path, (const char *)data, n) != (int)n) { busy = 0; msg("Could not save the driver on the USB stick."); return; }
    msg("Starting driver..."); draw();
    char res[96];
    int r = api->drv_load(path, res, sizeof res);
    busy = 0;
    hw_scan();
    copy(st, r > 0 ? "Installed and running: " : r == 0 ? "Installed. No matching hardware: " : "Installed, but it failed: ", sizeof st);
    copy(st + len(st), res, sizeof st - len(st));
    msg(st);
}

static int drv_maxscroll(void) { int n = (dlist_y ? dlist_y : 250 + hn * 22) + dn * 96 - (H - 25) + 16; return n > 0 ? n : 0; }

static void drv_draw(int x, int cw)
{
    int y = 68 - scroll;
    rect(x, y, cw, 64, 42); rect(x, y, 5, 64, 95);
    txt(x + 18, y + 12, "DRIVERS FOR THIS PC", 15);
    txt(x + 18, y + 36, "Written for PicoOS from scratch. Signed, checked, read-only where it matters.", 15);
    y += 84;
    txt(x, y, "Your hardware", 35); y += 26;
    char line[120];
    copy(line, "Processor      ", sizeof line); copy(line + 15, cpu_brand, sizeof line - 15);
    if (y > 52 && y < H - 40) { txt(x + 8, y, line, 36); txt(x + cw - 200, y, "built-in CPU driver", 35); }
    y += 22;
    for (int i = 0; i < hn; i++, y += 22) {
        if (y < 52 || y > H - 40) continue;
        struct hrow *h = &hrow[i];
        copy(line, cls_name(h->cls), sizeof line);
        int l = len(line); while (l < 15) line[l++] = ' '; line[l] = 0;
        copy(line + l, ven_name(h->ven), sizeof line - l); l = len(line);
        line[l++] = ' '; line[l++] = '('; copy(line + l, h->ven, 5); l = len(line); line[l++] = ':'; copy(line + l, h->dev, 5); l = len(line); line[l++] = ')'; line[l] = 0;
        if (cw < 560 && l > (cw - 210) / 8) line[(cw - 210) / 8] = 0;
        txt(x + 8, y, line, 36);
        if (h->drv[0]) { char t[40]; copy(t, h->drv, 26); if (!h->builtin) copy(t + len(t), " (download)", 14); txt(x + cw - 200, y, t, h->builtin ? 35 : 95); }
        else txt(x + cw - 200, y, "no driver yet", 44);
    }
    y += 18;
    txt(x, y, dcat_ok ? "Available drivers" : "Available drivers (catalog not loaded, press R)", 35); y += 30;
    dlist_y = y + scroll;
    for (int i = 0; i < dn; i++, y += 96) {
        dbtn_y[i] = -1000;
        if (y + 86 < 52 || y >= H - 25) continue;
        struct drow *d = &drow[i];
        int ok = fits(d); char st[64]; st[0] = 0;
        int s = starts(d->did, "app:") ? 0 : drv_state(d->id, st, sizeof st);
        box(x, y, cw, 86, i == dfocus ? 40 : 38, i == dfocus ? 95 : 34);
        txt(x + 16, y + 10, d->name, 35);
        char c[16]; copy(c, d->cat, sizeof c); for (int k = 0; c[k]; k++) if (c[k] >= 'a' && c[k] <= 'z') c[k] = (char)(c[k] - 32);
        txt(x + cw - 16 - len(c) * 8, y + 10, c, 36);
        char ds[160]; copy(ds, d->desc, sizeof ds); int mx = (cw - 180) / 8; if (mx > 0 && mx < (int)sizeof ds) ds[mx] = 0;
        txt(x + 16, y + 32, ds, 36);
        const char *tag = s == 2 ? "Running" : s == 1 ? "Installed - no matching hardware" : ok ? "Fits your PC" : "For other hardware";
        if (s == 2 && st[0]) { char t[96]; copy(t, "Running: ", sizeof t); copy(t + 9, st, sizeof t - 9); int mm = (cw - 180) / 8; if (mm > 0 && mm < 95) t[mm] = 0; txt(x + 16, y + 58, t, 95); }
        else txt(x + 16, y + 58, tag, s == 2 ? 95 : ok ? 95 : 36);
        if (s != 2) {
            const char *b = starts(d->did, "app:") ? "OPEN APP" : "INSTALL";
            button(x + cw - 136, y + 46, 120, 30, b);
            dbtn_y[i] = y + 46;
        }
    }
    if (dcat_ok && !dn) txt(x, y, "No drivers in the catalog yet.", 36);
}

static int drv_click(int mx, int my, int x, int cw)
{
    for (int i = 0; i < dn; i++) {
        if (dbtn_y[i] > -1000 && hit(mx, my, x + cw - 136, dbtn_y[i], 120, 30)) { dfocus = i; drv_install(i); return 1; }
        int cy = dlist_y + i * 96 - scroll;
        if (my >= 52 && my < H - 25 && hit(mx, my, x, cy, cw, 86)) { dfocus = i; dirty = 1; return 1; }
    }
    return 0;
}

static int drv_key(int k)
{
    if (k == 27 || k == KEY_F4) { choose_category(0); return 1; }
    if (k == KEY_DOWN || k == KEY_UP) {
        if (dn) {
            dfocus += k == KEY_DOWN ? 1 : -1;
            if (dfocus < 0) dfocus = 0;
            if (dfocus >= dn) dfocus = dn - 1;
            int top = dlist_y + dfocus * 96;
            if (top + 86 - scroll > H - 25) scroll = top + 86 - (H - 25);
            if (top - scroll < 52) scroll = top - 52;
            if (dfocus == 0 && k == KEY_UP) scroll = 0;
        }
        clamp_scroll(); dirty = 1; return 1;
    }
    if (k == '\r' || k == '\n' || k == 'i' || k == 'I') { drv_install(dfocus); return 1; }
    if (k == 'r' || k == 'R') { dcat_ok = 0; drv_open(); return 1; }
    return 0;
}
