/* Real PKI + FS + pstore + block code, with the mock USB disk from pstore_host. */
#define main persistence_reference_main
#include "pstore_host.c"
#undef main

typedef struct {
    char title[32];
    char executable[32];
    u32 files;
    u32 bytes;
} pki_info_t;
#define PICO_OK 0
int pico_check(const char *name)
{
    file_t *f = fs_find(name);
    return f && f->size >= 4 && !memcmp(f->data, "PICO", 4) ? PICO_OK : -1;
}
#include "../../kernel/pki.c"

static u8 *package;
static u32 package_size;
static u8 *large_package;
static u32 large_package_size;

static void host_wr32(u8 *p, u32 v)
{ p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }

static void make_large_package(void)
{
    const u32 app_size = 1400000, data_size = 1600000, hs = 64 + 2 * 48;
    large_package_size = hs + app_size + data_size;
    large_package = (u8 *)calloc(1, large_package_size);
    require(large_package != NULL, "large PKI host allocation");
    memcpy(large_package, "PKI1", 4);
    host_wr32(large_package + 4, 1); host_wr32(large_package + 8, hs);
    host_wr32(large_package + 12, 2); host_wr32(large_package + 16, app_size + data_size);
    memcpy(large_package + 32, "Large Drive Test", 17);
    u8 *app = large_package + hs, *data = app + app_size;
    for (u32 i = 0; i < app_size; i++) app[i] = (u8)(i * 19 + 5);
    for (u32 i = 0; i < data_size; i++) data[i] = (u8)(i * 23 + 11);
    memcpy(app, "PICO", 4);
    host_wr32(large_package + 20, pki_crc32(app, app_size + data_size));
    u8 *e = large_package + 64;
    memcpy(e, "LargeDrive.pico", 16); host_wr32(e + 32, 0);
    host_wr32(e + 36, app_size); host_wr32(e + 40, pki_crc32(app, app_size)); host_wr32(e + 44, 1);
    e += 48;
    memcpy(e, "LargeDrive.dat", 15); host_wr32(e + 32, app_size);
    host_wr32(e + 36, data_size); host_wr32(e + 40, pki_crc32(data, data_size)); host_wr32(e + 44, 0);
    host_wr32(large_package + 28, 0);
    host_wr32(large_package + 28, pki_crc32(large_package, hs));
}

static void load_package_file(void)
{
    FILE *f = fopen("TinyTownDeluxe.pki", "rb");
    if (!f) { perror("TinyTownDeluxe.pki"); exit(2); }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 1024 * 1024) exit(2);
    package = (u8 *)malloc((size_t)n);
    if (!package || fread(package, 1, (size_t)n, f) != (size_t)n) exit(2);
    fclose(f); package_size = (u32)n;
}

static void install_steps(int icon, const char *what)
{
    int percent = 0, previous = -1, guard = 0;
    while (percent < 100 && guard++ < 20) {
        require(pki_step(icon, &percent) == 0, "PKI installation step succeeds");
        require(percent > previous && percent <= 100, "PKI progress advances monotonically");
        previous = percent;
    }
    require(percent == 100 && guard <= 20, what);
}

int main(void)
{
    load_package_file();
    make_large_package();
    disk = (u8 *)calloc((size_t)DISK_SECTORS, 512);
    if (!disk) return 2;
    fs_init(); block_init();

    require(fs_write("TinyTownDeluxe.pki", (const char *)package, package_size) == (int)package_size,
            "long PKI package name is retained in RAMFS");
    pki_info_t info;
    require(pki_open("TinyTownDeluxe.pki", &info) == 0, "real TinyTown PKI validates");
    require(!strcmp(info.title, "TinyTown Deluxe") && !strcmp(info.executable, "TinyTown.pico") &&
            info.files == 2 && info.bytes == 9175, "PKI metadata and executable are correct");
    int percent = 0;
    require(pki_step(1, &percent) < 0 && percent != 100, "installation without USB cannot succeed");
    require(!fs_find("TinyTown.pico"), "no executable is written before USB is available");
    pki_close();

    /* Deliberately corrupt the real package, not a reimplementation of it. */
    file_t *pf = fs_find("TinyTownDeluxe.pki");
    require(pf != NULL, "package remains available for corruption test");
    pf->data[package_size - 1] ^= 1;
    require(pki_open("TinyTownDeluxe.pki", &info) < 0, "payload corruption rejects the package");
    pf->data[package_size - 1] ^= 1;

    block_dev_t *d = mock_device();
    require(pstore_format(d) == 0, "USB persistence formatted for PKI test");
    pstore_init();
    require(pstore_available(), "USB persistence available before installation");

    require(pki_open("TinyTownDeluxe.pki", &info) == 0, "package reopens for fault injection");
    fail_lba = (int)slot_lba(1 - active_slot);
    percent = 0;
    int fault_guard = 0;
    while (percent < 95 && fault_guard++ < 20)
        require(pki_step(1, &percent) == 0, "deferred package stages make real progress without a durable commit");
    require(percent == 95 && pki_step(1, &percent) < 0 && percent != 100,
            "failed final USB header commit prevents atomic installation success");
    fail_lba = -1;
    pki_close();
    reboot();
    require(!fs_find("TinyTown.pico"), "failed installation does not survive as an installed app");

    /* Keep the package itself persistent in this host scenario. In the real
     * image it is mounted from PAPP; either way it is not an installed app. */
    require(fs_write("TinyTownDeluxe.pki", (const char *)package, package_size) == (int)package_size,
            "package can be stored persistently for reinstall testing");
    require(pki_open("TinyTownDeluxe.pki", &info) == 0, "package opens after injected fault");
    u32 install_generation = pstore_generation();
    install_steps(1, "TinyTown installation reaches 100 percent only after verified steps");
    require(pstore_generation() == install_generation + 1,
            "all package files and icon use exactly one durable installation commit");
    require(!strcmp(pki_error(), "") || pki_error() != NULL, "PKI error interface remains readable");
    require(fs_find("TinyTown.pico") && fs_find("TinyTown.txt") && fs_find("TinyTown.icon"),
            "program, documentation and selected desktop icon exist");
    require(pico_check("TinyTown.pico") == PICO_OK, "installed executable passes validation");
    reboot();
    file_equals("TinyTown.pico", package + 64 + 2 * 48 + 0, 8176,
                "installed TinyTown survives reboot byte-for-byte");
    require(fs_find("TinyTown.txt") && fs_find("TinyTown.icon"),
            "documentation and desktop selection survive reboot");

    pki_close();  /* the real installer closes its session before another one */
    require(pki_open("TinyTownDeluxe.pki", &info) == 0, "installed package can be reinstalled");
    install_generation = pstore_generation();
    fail_lba = (int)slot_lba(1 - active_slot);
    percent = 0; fault_guard = 0;
    while (percent < 95 && fault_guard++ < 20)
        require(pki_step(1, &percent) == 0, "reinstall stages retain rollback snapshots");
    require(percent == 95 && pki_step(1, &percent) < 0,
            "failed reinstall commit is rejected");
    fail_lba = -1;
    file_equals("TinyTown.pico", package + 64 + 2 * 48 + 0, 8176,
                "failed reinstall rolls RAM back to the previous executable");
    require(pstore_generation() == install_generation,
            "failed reinstall leaves the durable generation untouched");
    pki_close();
    reboot();
    file_equals("TinyTown.pico", package + 64 + 2 * 48 + 0, 8176,
                "failed reinstall preserves the previous executable after reboot");

    require(pki_open("TinyTownDeluxe.pki", &info) == 0, "package opens for desktop opt-out reinstall");
    install_steps(0, "desktop opt-out reinstall also reaches 100 percent");
    require(!fs_find("TinyTown.icon"), "desktop opt-out removes the marker");
    reboot();
    require(fs_find("TinyTown.pico") && !fs_find("TinyTown.icon"),
            "desktop opt-out and application both survive reboot");

    pki_close();
    require(fs_write("LargeDrive.pki", (const char *)large_package, large_package_size) == (int)large_package_size,
            "3 MiB package fits the enlarged durable slot");
    require(pki_open("LargeDrive.pki", &info) == 0 && info.bytes == 3000000,
            "large two-file game package validates");
    install_generation = pstore_generation();
    install_steps(1, "large game installs through the same atomic wizard stages");
    require(pstore_generation() == install_generation + 1 && pstore_used_bytes() > 6000000,
            "package plus extracted large game exceed the old 2 MiB capacity in one commit");
    reboot();
    file_equals("LargeDrive.pico", large_package + 64 + 2 * 48, 1400000,
                "1.4 MiB large-game executable survives power cycle byte-for-byte");
    file_equals("LargeDrive.dat", large_package + 64 + 2 * 48 + 1400000, 1600000,
                "1.6 MiB large-game data survives power cycle byte-for-byte");
    file_equals("LargeDrive.icon", (const u8 *)"PKI1\n", 5,
                "large-game desktop marker survives power cycle");

    printf("ALL PKI/PERSISTENCE HOST CHECKS PASSED (%d checks)\n", checks);
    pki_close();
    release_ramfs();
    free(package);
    free(large_package);
    free(disk);
    return 0;
}
