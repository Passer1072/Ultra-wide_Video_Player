#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
#include <intrin.h>
#include "thread.h"

struct UwThread {
    HANDLE     handle;
    UwThreadFn fn;
    void      *user;
    int        result;
    wchar_t   *name;
};

static unsigned __stdcall thread_trampoline(void *arg) {
    UwThread *t = (UwThread *)arg;
    if (t->name) SetThreadDescription(GetCurrentThread(), t->name);
    t->result = t->fn(t->user);
    return 0;
}

UwThread *uw_thread_start(const char *name, UwThreadFn fn, void *user) {
    UwThread *t = UW_NEW(UwThread);
    t->fn = fn;
    t->user = user;
    t->name = name ? uw_utf8_to_wide(name) : NULL;
    t->handle = (HANDLE)_beginthreadex(NULL, 0, thread_trampoline, t, 0, NULL);
    if (!t->handle) { uw_free(t->name); uw_free(t); return NULL; }
    return t;
}

int uw_thread_join(UwThread *t) {
    if (!t) return 0;
    WaitForSingleObject(t->handle, INFINITE);
    CloseHandle(t->handle);
    int r = t->result;
    uw_free(t->name);
    uw_free(t);
    return r;
}

void uw_thread_set_priority_high(void) { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL); }

_Static_assert(sizeof(UwMutex) == sizeof(SRWLOCK), "mutex size");
_Static_assert(sizeof(UwCond) == sizeof(CONDITION_VARIABLE), "cond size");

void uw_mutex_lock(UwMutex *m) { AcquireSRWLockExclusive((PSRWLOCK)m); }
void uw_mutex_unlock(UwMutex *m) { ReleaseSRWLockExclusive((PSRWLOCK)m); }
void uw_cond_wait(UwCond *c, UwMutex *m) { SleepConditionVariableSRW((PCONDITION_VARIABLE)c, (PSRWLOCK)m, INFINITE, 0); }
bool uw_cond_wait_ms(UwCond *c, UwMutex *m, u32 ms) {
    return SleepConditionVariableSRW((PCONDITION_VARIABLE)c, (PSRWLOCK)m, ms, 0) != 0;
}
void uw_cond_signal(UwCond *c) { WakeConditionVariable((PCONDITION_VARIABLE)c); }
void uw_cond_broadcast(UwCond *c) { WakeAllConditionVariable((PCONDITION_VARIABLE)c); }

i32  uw_atomic_load32(volatile i32 *p) { return _InterlockedOr((volatile long *)p, 0); }
void uw_atomic_store32(volatile i32 *p, i32 v) { _InterlockedExchange((volatile long *)p, v); }
i32  uw_atomic_add32(volatile i32 *p, i32 v) { return _InterlockedExchangeAdd((volatile long *)p, v) + v; }
i64  uw_atomic_load64(volatile i64 *p) { return _InterlockedOr64(p, 0); }
void uw_atomic_store64(volatile i64 *p, i64 v) { _InterlockedExchange64(p, v); }
i64  uw_atomic_add64(volatile i64 *p, i64 v) { return _InterlockedExchangeAdd64(p, v) + v; }
bool uw_atomic_cas32(volatile i32 *p, i32 expected, i32 desired) {
    return _InterlockedCompareExchange((volatile long *)p, desired, expected) == expected;
}

/* ---- SPSC ring -------------------------------------------------------- */
void uw_ring_init(UwRingF32 *r, i64 min_capacity) {
    i64 cap = 1024;
    while (cap < min_capacity) cap <<= 1;
    r->data = (f32 *)uw_alloc(sizeof(f32) * (size_t)cap);
    r->capacity = cap;
    r->write_pos = 0;
    r->read_pos = 0;
}
void uw_ring_free(UwRingF32 *r) { uw_free(r->data); memset(r, 0, sizeof *r); }
i64 uw_ring_available_read(UwRingF32 *r) { return uw_atomic_load64(&r->write_pos) - uw_atomic_load64(&r->read_pos); }
i64 uw_ring_available_write(UwRingF32 *r) { return r->capacity - uw_ring_available_read(r); }

i64 uw_ring_write(UwRingF32 *r, const f32 *src, i64 n) {
    i64 wp = uw_atomic_load64(&r->write_pos);
    i64 rp = uw_atomic_load64(&r->read_pos);
    i64 space = r->capacity - (wp - rp);
    if (n > space) n = space;
    i64 mask = r->capacity - 1;
    for (i64 done = 0; done < n;) {
        i64 idx = (wp + done) & mask;
        i64 chunk = UW_MIN(n - done, r->capacity - idx);
        memcpy(r->data + idx, src + done, sizeof(f32) * (size_t)chunk);
        done += chunk;
    }
    uw_atomic_store64(&r->write_pos, wp + n);
    return n;
}

i64 uw_ring_read(UwRingF32 *r, f32 *dst, i64 n) {
    i64 wp = uw_atomic_load64(&r->write_pos);
    i64 rp = uw_atomic_load64(&r->read_pos);
    i64 avail = wp - rp;
    if (n > avail) n = avail;
    if (dst) {
        i64 mask = r->capacity - 1;
        for (i64 done = 0; done < n;) {
            i64 idx = (rp + done) & mask;
            i64 chunk = UW_MIN(n - done, r->capacity - idx);
            memcpy(dst + done, r->data + idx, sizeof(f32) * (size_t)chunk);
            done += chunk;
        }
    }
    uw_atomic_store64(&r->read_pos, rp + n);
    return n;
}
