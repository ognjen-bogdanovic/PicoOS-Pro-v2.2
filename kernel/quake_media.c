/* Read-only Quake payload appended after both persistence slots. Never writes
 * to the device. Contents are mounted only after size and CRC checks. */
#include "pico.h"
#include "block.h"
#include "pstore.h"
#define Q_LBA (PSTORE_LBA + PSTORE_TOTAL_SECTORS)
static u32 rd(const u8 *p) {return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);}
static u32 crc32(const u8 *p,u32 n) {
    u32 c=0xffffffffu;
    while(n--) { c^=*p++; for(int i=0;i<8;i++) c=(c>>1)^(0xedb88320u & (0u-(c&1))); }
    return c^0xffffffffu;
}
int quake_media_init(void) {
    const char *selected=pstore_device_name();
    if(!pstore_available() || !selected || fs_find("quake.pico") || fs_find("pak0.pak")) return 0;
    for(int i=0;i<block_count();i++) {
        block_dev_t *d=block_at(i); u8 h[512];
        if(!d || d->sector_size!=512 || strcmp(d->name,selected) || d->sector_count<=Q_LBA) continue;
        if(block_read(d,Q_LBA,1,h)<0 || memcmp(h,"PICOQK1\0",8)) continue;
        u32 app=rd(h+8), pak=rd(h+12), appcrc=rd(h+16), pakcrc=rd(h+20);
        if(app<40 || app>2*1024*1024 || pak<12 || pak>24*1024*1024) return 0;
        u32 appsec=(app+511)/512,paksec=(pak+511)/512;
        if(appsec+paksec>d->sector_count-Q_LBA-1) return 0;
        u8 *buf=kmalloc((appsec+paksec)*512); if(!buf) return 0;
        int failed=0; u32 total=appsec+paksec;
        for(u32 at=0;at<total;) {u32 n=total-at;if(n>32)n=32;
            if(block_read(d,Q_LBA+1+at,n,buf+at*512)<0){failed=1;break;} at+=n; }
        if(failed || crc32(buf,app)!=appcrc || crc32(buf+appsec*512,pak)!=pakcrc || memcmp(buf+appsec*512,"PACK",4)) {kfree(buf);return 0;}
        if(!fs_create("quake.pico")) { kfree(buf); return 0; }
        if(!fs_create("pak0.pak")) {fs_delete("quake.pico");kfree(buf);return 0;}
        fs_mount("quake.pico",(char*)buf,app);
        fs_mount("pak0.pak",(char*)buf+appsec*512,pak);
        return 1;
    }
    return 0;
}
