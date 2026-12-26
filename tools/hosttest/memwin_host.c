#include "pico.h"
#define BASE 0x00300000u
#define HEAP_BYTES (120u*1024u*1024u)
static long sc1(long n, long a){ long r; __asm__ volatile("int $0x80":"=a"(r):"0"(n),"b"(a):"memory"); return r; }
static long sc3(long n,long a,long b,long c){ long r; __asm__ volatile("int $0x80":"=a"(r):"0"(n),"b"(a),"c"(b),"d"(c):"memory"); return r; }
static void ws(const char*s){unsigned n=0;while(s[n])n++;sc3(4,2,(long)s,n);}
static void wu(u32 v){char b[16];int n=0;do{b[n++]='0'+v%10;v/=10;}while(v);while(n){char c=b[--n];sc3(4,2,(long)&c,1);}}
static int current_task=1;
bootinfo_t *bootinfo(void){ static bootinfo_t bi; bi.heap_base=BASE; bi.heap_size=HEAP_BYTES; return &bi; }
u32 papp_size(void){return 0;} u32 papp_base(void){return 0;}
int task_self(void){return current_task;}
static u32 host_irq_save(void){return 0;} static void host_irq_restore(u32 f){(void)f;}
char _kernel_end[1]; u32 stack_bottom[1], stack_top[1];
#define irq_save host_irq_save
#define irq_restore host_irq_restore
/* host_serial_stub */
void serial_write(const char *s) { (void)s; }
void utoa(u32 v, char *b, int base) { (void)v; (void)base; b[0] = 0; }
#include "../../kernel/mem.c"
static void fail(const char*m,u32 v){ws("FAIL ");ws(m);ws(" ");wu(v);ws("\n");sc1(1,1);}
static u32 rnd=12345; static u32 rn(void){rnd=rnd*1103515245u+12345u;return rnd>>8;}
int main(void){
  struct { void *addr; u32 len, prot, flags, fd, off; } a = {(void*)BASE, HEAP_BYTES, 3u, 0x32u, (u32)-1, 0};
  long got=sc1(90,(long)&a); if((u32)got!=BASE){ws("mmap fail\n");return 2;}
  mem_init();
  { /* a used block ending 16 bytes before the free block that holds
       0x400000: no room for a header in between (seen in the VM) */
    void *a = mem_claim_at(0x3ff000, 0xfe0); if (!a) fail("pre-claim", 0);
    void *c = mem_claim_at(0x400000, 0x6d000); if (!c) fail("claim after tight block", 0);
    kfree(c); kfree(a); ws("tight-gap claim ok\n"); }
  static void *p[4000]; u32 inwin=0;
  for(int round=0; round<20; round++){
    for(int i=0;i<4000;i++){ if(p[i]&&(rn()&1)){kfree(p[i]);p[i]=0;} if(!p[i]){ u32 n=(rn()%50==0)? (rn()%600000) : (rn()%300)+1; p[i]=kmalloc(n);
        if(p[i]){ u32 s=(u32)p[i]; if(s<PE_HI && s+n>PE_LO) inwin++; } } }
    void *c=mem_claim_at(0x400000, 0x6d000); if(!c){ ws("used=");wu(mem_used());ws(" inwin=");wu(inwin);ws("\n"); for(block_t*b=head_blk;b;b=b->next){ u32 ps=(u32)b+HDR; if(ps+b->size>PE_LO && ps<PE_LO+0x6d000){ws(b->free?"F ":"U ");wu(ps);ws(" ");wu(b->size);ws(" o");wu(b->owner);ws("\n");} } fail("claim",round);} kfree(c);
    void *c2=mem_claim_at(0x400000, 0x1000000); if(!c2) fail("claim16M",round); kfree(c2);
  }
  ws("allocs touching window: "); wu(inwin); ws("\n");
  for(int i=0;i<4000;i++) if(p[i]) kfree(p[i]);
  if(mem_used()!=0) fail("used",mem_used());
  if(mem_blocks()!=1) fail("blocks",mem_blocks());
  /* low memory: fill everything, window must still be usable as fallback */
  u32 tot=0; void *q; static void *qs[100000]; int k=0;
  while((q=kmalloc(1<<20))) { qs[k++]=q; tot++; }
  ws("1MB blocks when full: "); wu(tot); ws(" (heap 120MB)\n");
  for(int i=0;i<k;i++) kfree(qs[i]);
  if(mem_blocks()!=1) fail("blocks2",mem_blocks());
  ws("OK\n"); return 0; }
