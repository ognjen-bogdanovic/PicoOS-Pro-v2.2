#include "pico.h"
static inline char *utoa(u32 v, char *b, int base){ const char *h="0123456789abcdef"; char t[34]; int n=0; if(!v) t[n++]='0'; while(v){ t[n++]=h[v%(u32)base]; v/=(u32)base; } int k=0; while(n) b[k++]=t[--n]; b[k]=0; return b; }

#include <stdlib.h>
static const u8 *g_t[3]; static u32 g_l[3];
const void *acpi_table_nth(const char *sig, int n, u32 *len){ if(!strcmp(sig,"DSDT")&&n==0){*len=g_l[0];return g_t[0];} if(!strcmp(sig,"SSDT")&&n<2){*len=g_l[n+1];return g_t[n+1];} return 0; }
static int dlines; static void dout(const char *l){ if(strlen(l)>=100){printf("diag line too long\n");exit(3);} printf("   | %s\n",l); dlines++; }
#include "../../kernel/aml.c"
static int fails;
#define CHECK(c) do{ if(!(c)){printf("FAIL line %d: %s\n",__LINE__,#c);fails++;} }while(0)
static u8 *load(const char *f, u32 *n){ FILE *fp=fopen(f,"rb"); if(!fp){perror(f);exit(2);} static u8 b[8][1<<16]; static int k; u8 *p=b[k++]; *n=(u32)fread(p,1,1<<16,fp); fclose(fp); return p; }
static const aml_dev_t *find(const aml_dev_t *d,int n,const char *path){ for(int i=0;i<n;i++) if(aml_path_eq(d[i].path,path)) return &d[i]; return NULL; }
int main(void){
  static aml_dev_t d[AML_MAXDEV]; int n=0; u32 l;
  const u8 *t=load("dsdt.bin",&l); g_t[0]=t; g_l[0]=l; aml_parse(t,l,d,&n,AML_MAXDEV);
  t=load("ssdt.bin",&l); g_t[1]=t; g_l[1]=l; aml_parse(t,l,d,&n,AML_MAXDEV);
  t=load("ssdt2.bin",&l); g_t[2]=t; g_l[2]=l; aml_parse(t,l,d,&n,AML_MAXDEV);
  printf("  %d namespace entries\n",n); for(int i=0;i<n;i++) if(d[i].hid[0]||d[i].has_adr||d[i].has_i2c||d[i].mem_base) printf("   %-22s hid=%-9s cid=%-8s adr=%08x i2c=%d@%02x src=%s mem=%08x\n",d[i].path,d[i].hid,d[i].cid,d[i].adr,d[i].has_i2c,d[i].i2c_addr,d[i].i2c_src,d[i].mem_base);
  const aml_dev_t *x;
  x=find(d,n,"\\_SB.PCI0.I2C1"); CHECK(x && x->has_adr && x->adr==0x00150001);
  CHECK(x && x->has_fm && x->fm[0]==0x101 && x->fm[1]==0x1AA && x->fm[2]==0x28);
  CHECK(x && x->has_ss && x->ss[0]==0x1F4);
  x=find(d,n,"\\_SB.PCI0"); CHECK(x && !strcmp(x->hid,"PNP0A08"));       /* EISA decode */
  x=find(d,n,"\\_SB.I2CA"); CHECK(x && !strcmp(x->hid,"AMDI0010") && x->mem_base==0xFEDC2000 && x->mem_len==0x1000);
  x=find(d,n,"\\_SB.I2CB"); CHECK(x && x->mem_base==0xFEDC3000);
  x=find(d,n,"\\_SB.PCI0.I2C1.TPD0");
  CHECK(x && x->is_i2chid && !strcmp(x->hid,"ELAN0678") && !strcmp(x->cid,"PNP0C50"));
  CHECK(x && x->has_i2c && x->i2c_addr==0x15 && x->i2c_speed==400000 && aml_path_eq(x->i2c_src,"\\_SB.PCI0.I2C1"));
  CHECK(x && x->has_hid_reg && x->hid_reg==0x20);
  x=find(d,n,"\\_SB.TPD1");
  CHECK(x && x->is_i2chid && !strcmp(x->hid,"PNP0C50") && x->i2c_addr==0x2C && aml_path_eq(x->i2c_src,"\\_SB.I2CB") && x->hid_reg==0x20);
  x=find(d,n,"\\_SB.TPD2");
  CHECK(x && x->is_i2chid && !strcmp(x->cid,"PNP0C50") && x->has_i2c && x->i2c_speed==100000);
  /* path compare */
  CHECK(aml_path_eq("\\_SB_.PCI0","\\_SB.PCI0")); CHECK(!aml_path_eq("\\_SB.PCI0","\\_SB.PCI1"));
  /* robustness: truncated and corrupted tables must not crash or hang */
  u32 L; t=load("ssdt.bin",&L);
  for(u32 cut=36; cut<L; cut++){ n=0; aml_parse(t,cut,d,&n,AML_MAXDEV); }
  srand(7); static u8 m[1<<16];
  for(int r=0;r<3000;r++){ memcpy(m,t,L); for(int k=0;k<6;k++) m[36+rand()%(L-36)]=(u8)rand(); n=0; aml_parse(m,L,d,&n,AML_MAXDEV); }
  for(int r=0;r<3000;r++){ for(u32 k=0;k<400;k++) m[k]=(u8)rand(); n=0; aml_parse(m,400,d,&n,AML_MAXDEV); }
  /* tiny max: must degrade, not overflow */
  n=0; t=load("dsdt.bin",&L); aml_parse(t,L,d,&n,3); CHECK(n<=3);
  /* the `touchpad acpi` report */
  dlines=0; aml_diag(dout); CHECK(dlines>=4);
  printf(fails?"FAILED (%d)\n":"AML scanner tests passed\n",fails); return fails!=0; }
