/* shim pico.h: just enough of the kernel for net/net.c to build and run as an
 * ordinary host program against a TAP device (see tools/nettest/run.py). */
#ifndef PICO_SHIM_H
#define PICO_SHIM_H
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32;
typedef struct { u8 bus, dev, fn; u16 vendor, device; } pci_dev_t;
u32  timer_ms(void);
void task_yield(void);
int  task_create(const char *name, void (*fn)(void *), void *arg,
                 void *image, void *argblk, int foreground);
int  task_done(int pid);
void task_reap(int pid);
int  task_self(void);
/* The host harness uses real worker threads; production uses these to make
 * tiny job-state transitions atomic with preemption disabled. */
static inline u32 irq_save(void) { return 0; }
static inline void irq_restore(u32 f) { (void)f; }
void *kmalloc(size_t n);
void kfree(void *p);
void mem_disown(void *p);
char *itoa(int v, char *b, int base);
char *utoa(u32 v, char *b, int base);
int  fs_write(const char *name, const void *buf, u32 len);

/* Extra hooks used only by the RTL8168 register/ring simulation. */
u8   inb(u16 port);
u16  inw(u16 port);
u32  inl(u16 port);
void outb(u16 port, u8 value);
void outw(u16 port, u16 value);
void outl(u16 port, u32 value);
int  pci_find_class(u8 class_code, u8 subclass, u8 prog_if, int index, pci_dev_t *out);
u32  pci_bar(const pci_dev_t *d, int bar);
int  pci_bar_is_io(const pci_dev_t *d, int bar);
u16  pci_read16(u8 bus, u8 dev, u8 fn, u8 reg);
void pci_write16(u8 bus, u8 dev, u8 fn, u8 reg, u16 value);
#endif
