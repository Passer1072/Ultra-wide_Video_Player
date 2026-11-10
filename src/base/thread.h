/* Thin Win32 threading wrappers: threads, mutex (SRWLOCK), condition variables, atomics. */
#ifndef UW_THREAD_H
#define UW_THREAD_H

#include "base.h"

typedef struct UwThread UwThread;
typedef int (*UwThreadFn)(void *user);

UwThread *uw_thread_start(const char *name, UwThreadFn fn, void *user);
int       uw_thread_join(UwThread *t);   /* frees the handle */
void      uw_thread_set_priority_high(void);

typedef struct { void *opaque; } UwMutex;         /* SRWLOCK layout-compatible */
typedef struct { void *opaque; } UwCond;          /* CONDITION_VARIABLE layout-compatible */
#define UW_MUTEX_INIT { 0 }
#define UW_COND_INIT  { 0 }

void uw_mutex_lock(UwMutex *m);
void uw_mutex_unlock(UwMutex *m);
void uw_cond_wait(UwCond *c, UwMutex *m);
bool uw_cond_wait_ms(UwCond *c, UwMutex *m, u32 ms);   /* false on timeout */
void uw_cond_signal(UwCond *c);
void uw_cond_broadcast(UwCond *c);

/* Atomics (MSVC intrinsics, sequentially consistent). */
i32  uw_atomic_load32(volatile i32 *p);
void uw_atomic_store32(volatile i32 *p, i32 v);
i32  uw_atomic_add32(volatile i32 *p, i32 v);  /* returns new value */
i64  uw_atomic_load64(volatile i64 *p);
void uw_atomic_store64(volatile i64 *p, i64 v);
i64  uw_atomic_add64(volatile i64 *p, i64 v);  /* returns new value */
bool uw_atomic_cas32(volatile i32 *p, i32 expected, i32 desired);

/* Store a double atomically through its bit pattern. */
static inline void uw_atomic_store_f64(volatile i64 *p, f64 v) { i64 b; memcpy(&b, &v, 8); uw_atomic_store64(p, b); }
static inline f64  uw_atomic_load_f64(volatile i64 *p) { i64 b = uw_atomic_load64(p); f64 v; memcpy(&v, &b, 8); return v; }

/* Single-producer / single-consumer float ring buffer (audio). */
typedef struct UwRingF32 {
    f32 *data;
    i64  capacity;              /* in floats, power of two */
    volatile i64 write_pos;     /* total floats written */
    volatile i64 read_pos;      /* total floats read */
} UwRingF32;
void uw_ring_init(UwRingF32 *r, i64 min_capacity);
void uw_ring_free(UwRingF32 *r);
i64  uw_ring_available_read(UwRingF32 *r);
i64  uw_ring_available_write(UwRingF32 *r);
i64  uw_ring_write(UwRingF32 *r, const f32 *src, i64 n);
i64  uw_ring_read(UwRingF32 *r, f32 *dst, i64 n);   /* dst may be NULL to skip */

#endif
