/* PicoOS single-thread platform adapters for edge264.
 * The browser always calls edge264_alloc(..., n_threads = 0, ...).  These
 * small stubs satisfy the upstream conditional threading code without adding
 * a pthread dependency to the freestanding application runtime. */
#ifndef PICO_EDGE264_PLATFORM_H
#define PICO_EDGE264_PLATFORM_H

#include <stddef.h>

#define _SC_NPROCESSORS_ONLN 1
#define _SC_PAGESIZE 2

typedef ptrdiff_t ssize_t;
typedef int pthread_t;
typedef int pthread_mutex_t;
typedef int pthread_cond_t;

static inline int pthread_mutex_init(pthread_mutex_t *m, const void *attr)
{ (void)m; (void)attr; return 0; }
static inline int pthread_mutex_destroy(pthread_mutex_t *m)
{ (void)m; return 0; }
static inline int pthread_mutex_lock(pthread_mutex_t *m)
{ (void)m; return 0; }
static inline int pthread_mutex_unlock(pthread_mutex_t *m)
{ (void)m; return 0; }
static inline int pthread_cond_init(pthread_cond_t *c, const void *attr)
{ (void)c; (void)attr; return 0; }
static inline int pthread_cond_destroy(pthread_cond_t *c)
{ (void)c; return 0; }
static inline int pthread_cond_signal(pthread_cond_t *c)
{ (void)c; return 0; }
static inline int pthread_cond_broadcast(pthread_cond_t *c)
{ (void)c; return 0; }
static inline int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m)
{ (void)c; (void)m; return 0; }
static inline int pthread_create(pthread_t *thread, const void *attr,
                                 void *(*start)(void *), void *arg)
{ (void)thread; (void)attr; (void)start; (void)arg; return 1; }
static inline int pthread_cancel(pthread_t thread)
{ (void)thread; return 0; }
static inline long sysconf(int name)
{ (void)name; return 1; }

#include "../pico_cpu.h"

#endif
