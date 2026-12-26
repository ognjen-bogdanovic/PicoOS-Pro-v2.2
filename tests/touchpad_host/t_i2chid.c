/* Whole-chain test of the I2C-HID path against a model of the hardware:
 * ACPI tables -> controller -> bring-up -> input-mode switch -> reports ->
 * gesture engine -> pointer events. Run with no argument (ACPI path) or
 * "blind" (no ACPI tables, controller on PCI: the old probing path). */
#include "pico.h"
static int blind;
static u32 fake_ms;
static u32 timer_ms(void){ return fake_ms; }
static void sleep_ms(u32 ms){ fake_ms += ms; }
static void io_wait(void){}
static void serial_write(const char*s){ if(getenv("V")) fputs(s,stdout); }
static u32 apic_tsc_khz(void){ return 0; }
static void itoa(int v,char*b,int base){(void)base;sprintf(b,"%d",v);}
static void utoa(u32 v,char*b,int base){sprintf(b,base==16?"%x":"%u",v);}
typedef struct { int dx,dy,wh,b; } ev_t; static ev_t ev[8192]; static int nev;
static void mouse_feed(int dx,int dy,int wh,int b){ if(nev<8192) ev[nev++]=(ev_t){dx,dy,wh,b}; }
static void mouse_feed_raw(int dx,int dy,int wh,int b){ if(nev<8192) ev[nev++]=(ev_t){dx,dy,wh,b}; }
static int attached; static void mouse_ptr_attach(int d){ attached+=d; }
/* PCI: in blind mode one controller (class 0x0C80) with BAR0 = 0xFEDC3000 */
static void pci_scan(void){}
static int pci_find_class(int c,int s,int p,int i,pci_dev_t*d){ (void)p; if(blind && c==0x0C && s==0x80 && i==0){ *d=(pci_dev_t){0,0x15,1,0x8086}; return 1;} return 0; }
static u32 pci_read32(int a,int b,int c,int d){(void)a;(void)b;(void)c;(void)d;return 0;}
static u16 pci_read16(int a,int b,int c,int d){(void)a;(void)b;(void)c;(void)d;return 0;}
static void pci_write16(int a,int b,int c,int d,u16 v){(void)a;(void)b;(void)c;(void)d;(void)v;}
static u32 pci_bar(pci_dev_t*d,int n){(void)d;(void)n;return 0xFEDC3000u;}
static u64 pci_bar64(pci_dev_t*d,int n){(void)d;(void)n;return 0xFEDC3000u;}
static void pci_last_sizing(u32*l,u32*h,u64*s,u64*e,u64*w){*l=0;*h=0;*s=0;*e=0;*w=0;}
static u64 pci_place_bar64(pci_dev_t*d,int n,int a,u32*s){(void)d;(void)n;(void)a;(void)s;return 0;}
static volatile u8 *hmmio_map(u64 p,u32 l){(void)l;return (volatile u8*)(uintptr_t)p;}
static void hmmio_unmap(volatile u8 *p){(void)p;}

/* ACPI tables for the AML scanner */
static u8 tbl[3][1<<16]; static u32 tlen[3];
static const void *acpi_table_nth(const char *sig,int n,u32 *len){
  if(blind) return NULL;
  if(!strcmp(sig,"DSDT")&&n==0){*len=tlen[0];return tbl[0];}
  if(!strcmp(sig,"SSDT")&&n<2){*len=tlen[1+n];return tbl[1+n];}
  return NULL; }

/* ---- a DesignWare controller model; the touchpad sits behind controller B ---- */
#define MMIO_R32(p) model_r32((uintptr_t)(p))
#define MMIO_W32(p,v) model_w32((uintptr_t)(p),(v))
static u32 model_r32(uintptr_t a); static void model_w32(uintptr_t a,u32 v);
#include "../../include/touchpad.h"
#include "../../include/aml.h"
#include "../../kernel/aml.c"
#include "../../kernel/touchpad.c"
#include "../../kernel/i2chid.c"

#define DEVADDR 0x2C
static u32 enable,tar,abrt; static u8 wb[64]; static int nwb; static int wcmd_stop;
static u8 rxq[4096]; static int rxh,rxt; static u32 cur_ctl;
static u8 rdesc_m[1024]; static int rdlen;
static u8 inq[64][40]; static int inq_n, inq_h;
static u8 setrep[16][48]; static int setrep_len[16]; static int nset;
static int tar_log[64], ntar;
static void feed(const u8 *p,int n){ for(int i=0;i<n;i++) rxq[rxt++&4095]=p[i]; }
static u32 model_r32(uintptr_t a){
  u32 ctl=(u32)(a&~0xFFFu), o=(u32)(a&0xFFF);
  if(ctl!=0xFEDC2000u && ctl!=0xFEDC3000u) return 0xFFFFFFFFu;
  switch(o){
  case 0x9C: return enable&1; case 0x6C: return enable;
  case 0x70: return 0x02|0x04|((rxt!=rxh)?0x08:0);
  case 0x34: return abrt?0x40:0;
  case 0x10: return rxq[rxh++&4095];
  case 0x54: case 0x40: abrt=0; return 0;
  case 0xFC: return 0x44570140u; case 0xF8: return 0x3231302Au;
  default: return 0; } }
static void model_w32(uintptr_t a,u32 v){
  u32 ctl=(u32)(a&~0xFFFu), o=(u32)(a&0xFFF);
  if(o==0x6C){ enable=v; if(!v){ nwb=0; rxh=rxt=0; } cur_ctl=ctl; }
  else if(o==0x04){ tar=v; if(ntar<64) tar_log[ntar++]=(int)(ctl&0xF000)|(int)v; }
  else if(o==0x54) abrt=0;
  else if(o==0x10){
    if(ctl!=0xFEDC3000u || tar!=DEVADDR){ abrt=1; return; }          /* NACK: wrong controller or address */
    if(v&0x100){
      if(rxh==rxt){
        u8 z[64]; memset(z,0,sizeof z);
        if(nwb==2 && wb[0]==0x20 && wb[1]==0x00){                    /* HID descriptor at register 0x20 */
          u8 d[30]={0x1E,0,0,1,(u8)rdlen,(u8)(rdlen>>8),0x21,0,0x22,0,32,0,0x23,0,0,0,0x24,0,0x25,0,0xCB,0x06,0x34,0x12,1,0,0,0,0,0};
          feed(d,30);
        } else if(nwb==2 && wb[0]==0x21 && wb[1]==0x00) feed(rdesc_m,rdlen);
        else if(nwb==0){ if(inq_h<inq_n) memcpy(z,inq[inq_h++],40); feed(z,64); }
        else feed(z,64); }
    } else { if(nwb<64) wb[nwb++]=v&0xFF; if(v&0x200){ if(nwb>=4 && wb[0]==0x24 && wb[3]==0x03 && nset<16){ memcpy(setrep[nset],wb,(size_t)nwb); setrep_len[nset++]=nwb; } nwb=0; } }
  } }

static int fails;
#define CHECK(c) do{ if(!(c)){printf("FAIL line %d: %s\n",__LINE__,#c);fails++;} }while(0)

/* a Windows Precision Touchpad descriptor: mouse collection (id 1), 5 fingers (id 4), configuration (ids 3 and 5) */
static const u8 PTPD_MOUSE[] = {0x05,0x01,0x09,0x02,0xA1,0x01,0x85,0x01,0x09,0x01,0xA1,0x00,0x05,0x09,0x19,0x01,0x29,0x02,0x15,0x00,0x25,0x01,0x95,0x02,0x75,0x01,0x81,0x02,0x95,0x06,0x81,0x03,0x05,0x01,0x09,0x30,0x09,0x31,0x15,0x81,0x25,0x7F,0x75,0x08,0x95,0x02,0x81,0x06,0xC0,0xC0};
static const u8 PTPD_FINGER[] = {0x05,0x0D,0x09,0x22,0xA1,0x02,0x15,0x00,0x25,0x01,0x09,0x47,0x75,0x01,0x95,0x01,0x81,0x02,0x09,0x42,0x81,0x02,0x75,0x04,0x25,0x0F,0x09,0x51,0x81,0x02,0x75,0x02,0x81,0x03,
  0x05,0x01,0x15,0x00,0x26,0xFF,0x0F,0x75,0x0C,0x55,0x0E,0x65,0x11,0x35,0x00,0x46,0x1A,0x04,0x09,0x30,0x81,0x02,0x26,0xFF,0x0F,0x46,0x58,0x02,0x09,0x31,0x81,0x02,0xC0};
static const u8 PTPD_TAIL[] = {0x05,0x0D,0x75,0x10,0x95,0x01,0x15,0x00,0x27,0xFF,0xFF,0x00,0x00,0x09,0x56,0x81,0x02,0x09,0x54,0x25,0x7F,0x75,0x08,0x95,0x01,0x81,0x02,0x05,0x09,0x09,0x01,0x25,0x01,0x75,0x01,0x95,0x01,0x81,0x02,0x95,0x07,0x81,0x03,0xC0,
  0x05,0x0D,0x09,0x0E,0xA1,0x01,0x85,0x03,0x09,0x22,0xA1,0x02,0x09,0x52,0x15,0x00,0x25,0x0A,0x75,0x08,0x95,0x01,0xB1,0x02,0xC0,0x09,0x22,0xA1,0x00,0x85,0x05,0x09,0x57,0x09,0x58,0x75,0x01,0x95,0x02,0x25,0x01,0xB1,0x02,0x95,0x06,0xB1,0x03,0xC0,0xC0};
static void build_desc(void){
  int n=0; memcpy(rdesc_m+n,PTPD_MOUSE,sizeof PTPD_MOUSE); n+=sizeof PTPD_MOUSE;
  static const u8 head[]={0x05,0x0D,0x09,0x05,0xA1,0x01,0x85,0x04}; memcpy(rdesc_m+n,head,sizeof head); n+=sizeof head;
  for(int i=0;i<5;i++){ memcpy(rdesc_m+n,PTPD_FINGER,sizeof PTPD_FINGER); n+=sizeof PTPD_FINGER; }
  memcpy(rdesc_m+n,PTPD_TAIL,sizeof PTPD_TAIL); n+=sizeof PTPD_TAIL; rdlen=n; }

typedef struct { int id, tip, conf, x, y; } fin_t;
static void put(u8 *d,int bitpos,int size,u32 v){ for(int i=0;i<size;i++){ int b=bitpos+i; if(v>>i&1) d[b>>3]|=(u8)(1<<(b&7)); } }
static void ptp(int slots,const fin_t *f,int ccount,int btn){
  u8 *q=inq[inq_n]; memset(q,0,40); u8 *d=q+3; q[0]=27; q[1]=0; q[2]=4;
  for(int k=0;k<slots;k++){ int o=k*32; put(d,o,1,(u32)f[k].conf); put(d,o+1,1,(u32)f[k].tip); put(d,o+2,4,(u32)f[k].id); put(d,o+8,12,(u32)f[k].x); put(d,o+20,12,(u32)f[k].y); }
  put(d,5*32+16,8,(u32)ccount); put(d,5*32+24,1,(u32)btn);
  inq_n++; }
static void run(int polls){ for(int i=0;i<polls*2;i++){ fake_ms+=10; i2chid_tick(); } }
static int sumdx(void){int s=0;for(int i=0;i<nev;i++)s+=ev[i].dx;return s;}
static int sumwh(void){int s=0;for(int i=0;i<nev;i++)s+=ev[i].wh;return s;}
static int maxb(void){int s=0;for(int i=0;i<nev;i++)s|=ev[i].b;return s;}
static void clear(void){ nev=0; }

static void show(const char *l){ if(getenv("V")) printf("   | %s\n",l); }
int main(int argc,char**argv){
  blind = argc>1 && !strcmp(argv[1],"blind");
  FILE *fp; const char *nm[3]={"dsdt.bin","ssdt.bin","ssdt2.bin"};
  for(int i=0;i<3;i++){ fp=fopen(nm[i],"rb"); if(!fp){perror(nm[i]);return 2;} tlen[i]=(u32)fread(tbl[i],1,sizeof tbl[i],fp); fclose(fp); }
  build_desc();
  i2chid_init();
  if(getenv("V")) i2chid_report(show);
  printf("  [%s] status: %s\n", blind?"blind probe":"ACPI", i2chid_status());

  CHECK(nhid==1); CHECK(hid[0].addr==DEVADDR);
  CHECK(hid[0].have_abs && hid[0].nslots==5 && hid[0].is_pad);
  CHECK(hid[0].w_mm==105 && hid[0].h_mm==60);          /* from the HID physical range: 1050 x 0.01 cm */
  CHECK(hid[0].xmax==4095);
  CHECK(hid[0].has_rid==1);
  CHECK(hid[0].mode_ptp==1);
  CHECK(attached==1);
  /* the input-mode switch: feature report 3 (mode = 3) and 5 (surface+button switch) */
  CHECK(nset==2);
  if(nset==2){
    static const u8 e3[]={0x24,0,0x33,0x03,0x25,0,4,0,3,3};   /* cmd reg, (feature|id 3), SET_REPORT, data reg, size, id, value */
    static const u8 e5[]={0x24,0,0x35,0x03,0x25,0,4,0,5,3};
    CHECK(setrep_len[0]==10 && !memcmp(setrep[0],e3,10));
    CHECK(setrep_len[1]==10 && !memcmp(setrep[1],e5,10));
  }
  if(!blind){ /* ACPI told the address: no blind probing, and the register came from the _DSM */
    int to15=0; for(int i=0;i<ntar;i++) if((tar_log[i]&0xFF)==0x15) to15++;
    CHECK(to15>0);                       /* TPD0 (0x15 behind a PCI controller) was tried and did not answer */
  } else { CHECK(strstr(i2chid_status(),"multi-touch")!=NULL); }

  /* ---- a swipe of ~35 mm to the right ---- */
  fin_t f[5]; memset(f,0,sizeof f);
  clear();
  for(int i=0;i<12;i++){ f[0]=(fin_t){1,1,1,1000+i*120,1000,}; ptp(5,f,1,0); }          /* 120 units = 3.1 mm per report */
  f[0].tip=0; ptp(5,f,1,0);                       /* lift report */
  run(30);
  CHECK(sumdx()>200 && sumdx()<450); printf("  swipe: %d px, %u frames\n",sumdx(),hid[0].n_frames);
  CHECK(maxb()==0);

  /* ---- tap = click ---- */
  clear(); fake_ms+=500;
  f[0]=(fin_t){2,1,1,2000,1000}; ptp(5,f,1,0); ptp(5,f,1,0);
  f[0].tip=0; ptp(5,f,1,0);
  run(8);
  CHECK(maxb()==1);
  run(20); CHECK(ev[nev-1].b==0);

  /* ---- two-finger scroll ---- */
  clear(); fake_ms+=500;
  for(int i=0;i<10;i++){ f[0]=(fin_t){3,1,1,1500,800+i*200}; f[1]=(fin_t){4,1,1,2200,800+i*200}; ptp(5,f,2,0); }
  memset(f,0,sizeof f); ptp(5,f,0,0);
  run(30);
  CHECK(sumwh()>=3); CHECK(sumdx()==0); printf("  scroll: %d wheel clicks\n",sumwh());

  /* ---- clickpad press in the bottom-right corner = right button ---- */
  clear(); fake_ms+=500;
  f[0]=(fin_t){5,1,1,3600,3900}; if(getenv("V")){ for(int i=0;i<TP_MAXTRACK;i++) if(hid[0].tp.tr[i].active) printf("   stale track id=%d x=%d y=%d palm=%d edge=%d\n",hid[0].tp.tr[i].id,hid[0].tp.tr[i].x,hid[0].tp.tr[i].y,hid[0].tp.tr[i].palm,hid[0].tp.tr[i].edge); printf("   w16=%d h16=%d xmax=%d ymax=%d clickpad=%d\n",hid[0].tp.w16,hid[0].tp.h16,hid[0].tp.xmax,hid[0].tp.ymax,hid[0].tp.clickpad);} ptp(5,f,1,1); ptp(5,f,1,1); ptp(5,f,1,0);
  run(10); if(getenv("V")) for(int i=0;i<nev;i++) printf("   ev %d: dx=%d dy=%d b=%d\n",i,ev[i].dx,ev[i].dy,ev[i].b); CHECK(maxb()==2);

  /* ---- palm (confidence 0) never moves the pointer ---- */
  clear(); fake_ms+=500; memset(f,0,sizeof f);
  for(int i=0;i<10;i++){ f[0]=(fin_t){6,1,0,1000+i*60,1000}; ptp(5,f,1,0); }
  memset(f,0,sizeof f); ptp(5,f,0,0); run(20);
  CHECK(sumdx()==0 && maxb()==0);

  /* ---- more fingers than one report holds: two reports, one frame ---- */
  clear(); fake_ms+=500; { u32 before=hid[0].n_frames; memset(f,0,sizeof f);
    for(int k=0;k<5;k++) f[k]=(fin_t){10+k,1,1,300+k*600,500};
    ptp(5,f,7,0);                                   /* count 7, five slots here */
    fin_t g[5]; memset(g,0,sizeof g); g[0]=(fin_t){7,1,1,900,1500}; g[1]=(fin_t){8,1,1,1500,1500};
    ptp(5,g,0,0);                                   /* continuation: count 0, the remaining two */
    run(4); CHECK(hid[0].n_frames==before+1); }
  memset(f,0,sizeof f); ptp(5,f,0,0); run(6);

  /* ---- the pad's own mouse-mode report still works (report id 1) ---- */
  clear(); { u8 *q=inq[inq_n]; memset(q,0,40); q[0]=6; q[1]=0; q[2]=1; q[3]=0x01; q[4]=(u8)5; q[5]=(u8)-3; inq_n++; }
  run(2); CHECK(nev>=1 && ev[0].dx==5 && ev[0].dy==-3 && ev[0].b==1);

  /* ---- shell commands switch the mode back and forth ---- */
  int before=nset; CHECK(i2chid_command("mouse")==1); CHECK(nset==before+2 && hid[0].mode_ptp==0 && setrep[before][9]==0);
  CHECK(i2chid_command("ptp")==1 && hid[0].mode_ptp==1);
  CHECK(i2chid_command("natural")==1 && hid[0].tp.natural==1);
  CHECK(i2chid_command("tap off")==1 && hid[0].tp.tap_enabled==0);
  CHECK(i2chid_command("bogus")==0);

  /* ---- multi-touch mode that yields nothing falls back to mouse mode ---- */
  hid[0].mode_ptp=1; hid[0].n_reports=150; hid[0].n_frames=0; hid[0].n_mouse=0; before=nset;
  { u8 *q=inq[inq_n]; memset(q,0,40); q[0]=27; q[1]=0; q[2]=9; inq_n++; }   /* a report id the descriptor does not know */
  run(2); CHECK(hid[0].mode_ptp==0 && nset>before);

  /* ---- malformed reports never crash ---- */
  srand(3); for(int r=0;r<3000;r++){ u8 b[100]; for(int i=0;i<100;i++) b[i]=(u8)rand(); if(r&1){ b[0]=27; b[1]=0; b[2]=(u8)(r%2?4:1);} deliver(&hid[0],b,27+(r%70)); }
  /* descriptor fuzz: parser must never overrun */
  for(int r=0;r<3000;r++){ u8 b[300]; int L=1+rand()%300; for(int i=0;i<L;i++) b[i]=(u8)rand(); hid_t tmp; memset(&tmp,0,sizeof tmp); i2chid_parse(&tmp,b,L); }

  printf(fails?"FAILED (%d)\n":"I2C-HID chain tests passed\n",fails); return fails!=0; }
