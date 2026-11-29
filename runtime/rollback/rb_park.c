/* Cooperative parking of guest threads at SDK import boundaries. SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The Windows build suspends a thread and keeps it suspended inside a waiting import. On POSIX that is not possible, so
 * every guest thread stops itself at the entry or return of an SDK import while a park is requested. The controller
 * (threads.c park / runahead.c ra_hold_*) requests a park, waits until every slot is HELD, copies memory, then releases.
 * A thread that holds a guest mutex is not parked (a simulation thread may need that mutex): it reports MUTEX and the
 * hold is refused, exactly like a failed SuspendThread loop.
 */
#include <stdio.h>
#include <string.h>
#ifdef __APPLE__
#include <stdlib.h>
#endif
#include "rb_park.h"

typedef struct { Ctx *c; volatile LONG state; volatile LONG let_go, hold_forever; volatile uintptr_t host_sp; void *volatile fiber; } RbSlot;
static RbSlot g_slot[256];
static volatile LONG g_nslot;
static volatile LONG g_park_on;
static DWORD g_park_owner;
static CONDITION_VARIABLE g_park_cv = CONDITION_VARIABLE_INIT;
static SRWLOCK g_park_lock = SRWLOCK_INIT;

int waiting_import(const char *s);
int os_mutexes_held_here(void);

static RbSlot *slot_of(Ctx *c) {
    int n = __atomic_load_n(&g_nslot, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++) if (g_slot[i].c == c) return &g_slot[i];
    return NULL;
}

void rb_park_bind(Ctx *c) {
    if (!c) return;
    for (int i = 0; i < 256; i++) {
        Ctx *none = NULL;
        if (__atomic_compare_exchange_n(&g_slot[i].c, &none, c, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&g_slot[i].state, RB_PARK_RUNNING, __ATOMIC_RELEASE);
            if (i >= __atomic_load_n(&g_nslot, __ATOMIC_ACQUIRE)) __atomic_store_n(&g_nslot, i + 1, __ATOMIC_RELEASE);
            return;
        }
        if (g_slot[i].c == c) return;
    }
    printf("r1: rb_park: more than 256 guest threads; no slot for %p\n", (void *)c);
}

void rb_park_unbind(Ctx *c) {
    RbSlot *s = slot_of(c);
    if (!s) return;
    __atomic_store_n(&s->state, RB_PARK_RUNNING, __ATOMIC_RELEASE);
    __atomic_store_n(&s->c, NULL, __ATOMIC_RELEASE);
}

#ifdef __APPLE__
/* (macOS, 2026-11-28: the owner's first online match with real rollbacks, and the loop test with the sound on: the sound
 * thread ran guest code under a load and died on the rewound command queue) rb_park_let_go on a thread that is not at the
 * gate (blocked in its wait, counted as held) leaves its let_go set until that thread next comes to the gate: that is how a
 * save lets its threads go while the park stays requested (ra_release_save), but the mark was still there at the NEXT
 * hold, and a thread that came back from its wait in the middle of that hold's load went through the gate at once.
 * When a hold begins: the mark of a thread that is not parked is dropped (it parks when it comes back), and a parked
 * thread that was let go and has not left the gate yet is waited for (2 ms at most), so that it is not counted as parked
 * while it is about to run. When the park ends, every mark goes. SSBU_MAC_PARK_STALE=0: as before. */
static int park_stale_on(void) { static int on = -1; if (on < 0) { const char *e = getenv("SSBU_MAC_PARK_STALE"); on = !(e && e[0] == '0'); } return on; }
static void park_drop_stale(int all) {
    int n = __atomic_load_n(&g_nslot, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++) {
        RbSlot *s = &g_slot[i];
        if (!__atomic_load_n(&s->let_go, __ATOMIC_ACQUIRE)) continue;
        if (!all && __atomic_load_n(&s->state, __ATOMIC_ACQUIRE) == RB_PARK_HELD) continue;
        __atomic_store_n(&s->let_go, 0, __ATOMIC_RELEASE);
    }
}
#endif
void rb_park_request(void) {
    g_park_owner = GetCurrentThreadId();
#ifdef __APPLE__
    { extern void *volatile g_park_req_ra; g_park_req_ra = __builtin_return_address(0); }
    if (park_stale_on()) {
        AcquireSRWLockExclusive(&g_park_lock);
        park_drop_stale(0);
        __atomic_store_n(&g_park_on, 1, __ATOMIC_RELEASE);
        ReleaseSRWLockExclusive(&g_park_lock);
        LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0);
        for (int n = __atomic_load_n(&g_nslot, __ATOMIC_ACQUIRE), i = 0; i < n; i++)
            while (__atomic_load_n(&g_slot[i].let_go, __ATOMIC_ACQUIRE)) { SwitchToThread(); QueryPerformanceCounter(&t1); if (t1.QuadPart - t0.QuadPart > 20000) break; }   /* (10 MHz: 2 ms in all) */
        return;
    }
#endif
    __atomic_store_n(&g_park_on, 1, __ATOMIC_RELEASE);
}

void rb_park_release(void) {
    AcquireSRWLockExclusive(&g_park_lock);
    __atomic_store_n(&g_park_on, 0, __ATOMIC_RELEASE);
#ifdef __APPLE__
    if (park_stale_on()) park_drop_stale(1);
#endif
    WakeAllConditionVariable(&g_park_cv);
    ReleaseSRWLockExclusive(&g_park_lock);
}

#ifdef __APPLE__
/* (macOS, 2026-11-28, measured: SSBU_MAC_RB_UNDER counts) a job FIBER has a context of its own (os_threads.c fiber_main)
 * and no slot here, so the gate let a task worker that runs one through at every import: the hold took the worker as
 * stopped (its thread's context stays in SwitchToFiber, and the fiber was in its idle wait when ra_fibers_quiet looked),
 * the fiber came back from that wait and ran the job system under the capture or the load: more than 10000 imports of
 * TaskWorker1 / 2 under captures in a 100 s loop test, and the faults of the re-run passes that followed. A context
 * with no slot that is a guest fiber now parks at a waiting import too, until the park ends or any thread is let go (the holds let their threads go to give running jobs time, and
 * look at the fibers again after that). SSBU_MAC_PARK_FIBER=0: as before. */
#include <dlfcn.h>
#include <time.h>
static volatile LONG g_park_epoch; static volatile LONG64 g_park_fib; void *volatile g_park_req_ra;
/* (the last hole, measured: bursts of a worker's imports 0.05-0.15 ms into a capture) a parked fiber that a let_go has
 * released needs that long to wake up, and until then its context still names the wait it was parked at: the hold's
 * next look found it quiet and the copy began under it. The fibers waiting here and the released ones that have not
 * left yet are counted (under g_park_lock); ra_fibers_quiet asks rb_park_fibers_leaving, and a fiber released at the
 * RETURN of its wait clears its import name before it is counted out. */
static LONG g_park_fib_wait; static volatile LONG g_park_fib_leaving; static __thread int t_gate_ret;
int rb_park_fibers_leaving(void) { return (int)__atomic_load_n(&g_park_fib_leaving, __ATOMIC_ACQUIRE); }
/* (the workers' hold, runahead.c mac_workers_hold: a task worker back from the scheduler's idle wait between H1 and H2) */
const char *guest_thread_name_of(DWORD tid);
static void mac_worker_wait(Ctx *c) {
    extern volatile LONG g_mac_wh; extern volatile LONG64 g_mac_wh_t0, g_mac_wh_waits, g_mac_wh_late;
    static __thread int worker = -1;
    if (c->import_from != 0x710354ab58ull) return;
    if (worker < 0) { const char *n = guest_thread_name_of(GetCurrentThreadId()); if (!n || n[0] == '?') return; worker = strstr(n, "TaskWorker") != NULL; }
    if (!worker) return;
    __atomic_add_fetch(&g_mac_wh_waits, 1, __ATOMIC_RELAXED);
    while (__atomic_load_n(&g_mac_wh, __ATOMIC_ACQUIRE)) {
        LARGE_INTEGER q; QueryPerformanceCounter(&q);
        if (q.QuadPart - g_mac_wh_t0 > 2000000) { __atomic_add_fetch(&g_mac_wh_late, 1, __ATOMIC_RELAXED); break; }      /* (10 MHz: 200 ms) */
        struct timespec ts = {0, 20000}; nanosleep(&ts, NULL);
    }
}
/* (the NEX threads' hold, runahead.c mac_nex_hold: the arena's connection threads stop here, at the entry and the return
 * of an import, while a capture or a load asks for it; 200 ms at most, counted) */
typedef struct { Ctx *c; volatile LONG stopped; } MacNex;
static MacNex g_mac_nex[16]; static volatile LONG g_mac_nex_n; volatile LONG64 g_mac_nex_stops, g_mac_nex_late;
int rb_mac_nex_stopped(Ctx *c) {
    int n = __atomic_load_n(&g_mac_nex_n, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n && i < 16; i++) if (g_mac_nex[i].c == c) return (int)__atomic_load_n(&g_mac_nex[i].stopped, __ATOMIC_ACQUIRE);
    return 0;
}
void rb_mac_nex_gate(Ctx *c) {
    extern volatile LONG g_mac_nex_req; int ra_mac_nex_name(const char *nm);
    static __thread int nex = -1; static __thread MacNex *me;
    if (nex < 0) {
        const char *n = guest_thread_name_of(GetCurrentThreadId());
        if (!n || n[0] == '?') return;
        nex = ra_mac_nex_name(n);
        if (nex) { LONG k = __atomic_fetch_add(&g_mac_nex_n, 1, __ATOMIC_ACQ_REL); if (k < 16) { g_mac_nex[k].c = c; me = &g_mac_nex[k]; } else nex = 0; }
    }
    if (!nex || !me || me->c != c) return;      /* (its own thread context only) */
    __atomic_store_n(&me->stopped, 1, __ATOMIC_RELEASE);
    __atomic_add_fetch(&g_mac_nex_stops, 1, __ATOMIC_RELAXED);
    LARGE_INTEGER q0, q; QueryPerformanceCounter(&q0);
    while (__atomic_load_n(&g_mac_nex_req, __ATOMIC_ACQUIRE)) {
        struct timespec ts = {0, 50000}; nanosleep(&ts, NULL);
        QueryPerformanceCounter(&q);
        if (q.QuadPart - q0.QuadPart > 2000000) { __atomic_add_fetch(&g_mac_nex_late, 1, __ATOMIC_RELAXED); break; }      /* (10 MHz: 200 ms) */
    }
    __atomic_store_n(&me->stopped, 0, __ATOMIC_RELEASE);
}
void rb_park_gate_ret(Ctx *c) { extern volatile LONG g_mac_wh, g_mac_nex_req; if (g_mac_wh) mac_worker_wait(c); if (g_mac_nex_req) rb_mac_nex_gate(c); t_gate_ret = 1; rb_park_gate(c); t_gate_ret = 0; }
long long rb_park_fiber_parks(void) { return (long long)g_park_fib; }
uint64_t os_fiber_cur_key(void);
static void park_gate_fiber(Ctx *c) {
    static int on = -1; if (on < 0) { const char *e = getenv("SSBU_MAC_PARK_FIBER"); on = !(e && e[0] == '0'); }
    /* (SwitchToFiber too: the hold's look at the fibers, repeated until it finds them quiet, found them so in the middle of
     * a switch, when neither fiber is marked as running: the fiber switched to then ran on under the capture, all of the
     * imports counted in the first 0.2 ms of one. Parked at its return from SwitchToFiber it counts as busy at the next
     * look; the hold lets its threads go for that, which lets this fiber go on to its next wait.) */
    if (!on || !c->in_import || !waiting_import(c->in_import)) return;
    if (!os_fiber_cur_key() || os_mutexes_held_here()) return;
    AcquireSRWLockExclusive(&g_park_lock);
    if (__atomic_load_n(&g_park_on, __ATOMIC_ACQUIRE)) {
        LONG e0 = __atomic_load_n(&g_park_epoch, __ATOMIC_ACQUIRE);
        g_park_fib++;
        g_park_fib_wait++;
        int rounds = 0;
        /* (at SwitchToFiber: only while the ring really copies; a hold that is still looking for its quiet moment has this
         * fiber as busy and may let no thread go, so after 3 ms without a copy it goes on to its next wait by itself) */
        extern volatile int g_mac_rb_copy; int sw = strstr(c->in_import, "SwitchToFiber") != NULL; LARGE_INTEGER q0, q1; QueryPerformanceCounter(&q0);
        while (__atomic_load_n(&g_park_on, __ATOMIC_ACQUIRE) && __atomic_load_n(&g_park_epoch, __ATOMIC_ACQUIRE) == e0) {
            if (sw) { SleepConditionVariableSRW(&g_park_cv, &g_park_lock, 1, 0); QueryPerformanceCounter(&q1); if (!g_mac_rb_copy && q1.QuadPart - q0.QuadPart > 30000) break; continue; }
            SleepConditionVariableSRW(&g_park_cv, &g_park_lock, 100, 0);
            if (++rounds == 3) { static int said; if (said++ < 12) { extern void *volatile g_park_req_ra; Dl_info di; const char *sn = dladdr(g_park_req_ra, &di) && di.dli_sname ? di.dli_sname : "?";
                printf("r1: PARK (macOS): a job fiber parked for 300 ms at %s: the park was last requested from %s+%lx and is still on\n", c->in_import, sn, (unsigned long)((uintptr_t)g_park_req_ra - (uintptr_t)(dladdr(g_park_req_ra, &di) ? di.dli_saddr : 0))); fflush(stdout); } }
        }
        if (__atomic_load_n(&g_park_epoch, __ATOMIC_ACQUIRE) != e0) {      /* released by a let_go: counted as leaving since then */
            if (t_gate_ret) c->in_import = NULL;                             /* (guest code runs from here; the import's wrapper sets the name it had before) */
            __atomic_sub_fetch(&g_park_fib_leaving, 1, __ATOMIC_ACQ_REL);
        } else g_park_fib_wait--;
    }
    ReleaseSRWLockExclusive(&g_park_lock);
}
/* (the same hole at a fiber's first run: os_threads.c fiber_main enters the job's code with no import before it. A
 * worker that switched to a new job fiber just as the hold found its quiet moment ran the job under the capture: a
 * burst of its memcpy calls in the first 0.4 ms. It waits here while the ring copies.) */
void rb_park_fiber_entry(void) {
    extern volatile int g_mac_rb_copy;
    if (!g_mac_rb_copy || !__atomic_load_n(&g_park_on, __ATOMIC_ACQUIRE) || GetCurrentThreadId() == g_park_owner) return;
    { static int on = -1; if (on < 0) { const char *e = getenv("SSBU_MAC_PARK_FIBER"); on = !(e && e[0] == '0'); } if (!on) return; }
    AcquireSRWLockExclusive(&g_park_lock);
    while (__atomic_load_n(&g_park_on, __ATOMIC_ACQUIRE) && g_mac_rb_copy) SleepConditionVariableSRW(&g_park_cv, &g_park_lock, 1, 0);
    g_park_fib++;
    ReleaseSRWLockExclusive(&g_park_lock);
}
#endif
void rb_park_let_go(Ctx *c) {
    RbSlot *s = slot_of(c);
    if (!s) return;
    AcquireSRWLockExclusive(&g_park_lock);
#ifdef __APPLE__
    __atomic_add_fetch(&g_park_epoch, 1, __ATOMIC_ACQ_REL);
    if (g_park_fib_wait) { __atomic_add_fetch(&g_park_fib_leaving, g_park_fib_wait, __ATOMIC_ACQ_REL); g_park_fib_wait = 0; }
#endif
    __atomic_store_n(&s->hold_forever, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s->let_go, 1, __ATOMIC_RELEASE);
    WakeAllConditionVariable(&g_park_cv);
    ReleaseSRWLockExclusive(&g_park_lock);
}

void rb_park_hold_forever(Ctx *c) {
    RbSlot *s = slot_of(c);
    if (!s) return;
    __atomic_store_n(&s->hold_forever, 1, __ATOMIC_RELEASE);
}

void rb_park_gate(Ctx *c) {
    if (!__atomic_load_n(&g_park_on, __ATOMIC_ACQUIRE)) return;          /* one load when no park is in progress */
    if (GetCurrentThreadId() == g_park_owner) return;
    RbSlot *s = slot_of(c);
#ifdef __APPLE__
    if (!s) { park_gate_fiber(c); return; }
#endif
    if (!s) return;
    if (!waiting_import(c->in_import)) { __atomic_store_n(&s->state, RB_PARK_RUNNING, __ATOMIC_RELEASE); return; }
    if (os_mutexes_held_here()) { __atomic_store_n(&s->state, RB_PARK_MUTEX, __ATOMIC_RELEASE); return; }
    AcquireSRWLockExclusive(&g_park_lock);
    if (__atomic_load_n(&g_park_on, __ATOMIC_ACQUIRE)) {
        { volatile uintptr_t here = (uintptr_t)&here; s->host_sp = here; }
        s->fiber = GetCurrentFiber();
        __atomic_store_n(&s->state, RB_PARK_HELD, __ATOMIC_RELEASE);
        while ((__atomic_load_n(&g_park_on, __ATOMIC_ACQUIRE) || __atomic_load_n(&s->hold_forever, __ATOMIC_ACQUIRE)) && !__atomic_load_n(&s->let_go, __ATOMIC_ACQUIRE))
            SleepConditionVariableSRW(&g_park_cv, &g_park_lock, 1000, 0);
        __atomic_store_n(&s->let_go, 0, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&s->state, RB_PARK_RUNNING, __ATOMIC_RELEASE);
    ReleaseSRWLockExclusive(&g_park_lock);
}

#ifdef __APPLE__
int rb_park_has_slot(Ctx *c) { return slot_of(c) != NULL; }
#endif
int rb_park_parked(Ctx *c) { RbSlot *s = slot_of(c); return s ? (int)__atomic_load_n(&s->state, __ATOMIC_ACQUIRE) : RB_PARK_RUNNING; }
int rb_park_owner(void) { return (int)g_park_owner; }
uintptr_t rb_park_host_sp(Ctx *c) { RbSlot *s = slot_of(c); return s ? __atomic_load_n(&s->host_sp, __ATOMIC_ACQUIRE) : 0; }
void *rb_park_fiber(Ctx *c) { RbSlot *s = slot_of(c); return s ? __atomic_load_n(&s->fiber, __ATOMIC_ACQUIRE) : NULL; }
