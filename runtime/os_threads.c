/* nn::os threading and synchronisation on top of Win32.
 *
 * Guest synchronisation objects (MutexType, EventType, ...) are opaque here:
 * each one is identified by its guest address and backed by a host object
 * kept in a side table, so the guest layout never has to be known. */
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <malloc.h>
#include <windows.h>
#include "runtime.h"
#include "hostrt.h"
#if defined(__linux__) || defined(__APPLE__)
#include "rollback/rb_park.h"                     /* rollback: cooperative parking at SDK import boundaries */
#endif
#if defined(__linux__) || defined(__APPLE__)
int os_thread_network_excluded(void);             /* rollback/model/threads.c */
#endif
void os_mutex_ctx_bind(Ctx *c, int *held, void **stack);
void os_mutex_ctx_unbind(Ctx *c);
int *os_mutex_held_slot(void);
void *os_mutex_stack_slot(void);
/* L1 round 3, TEST ONLY: guest sync calls during the SSBU_L1_TRACE window (display.c) */
#ifdef _WIN32
int display_l1_trace(void); double display_l1_ms(void); const char *guest_thread_name_of(unsigned long tid);
#else
int display_l1_trace(void); double display_l1_ms(void); const char *guest_thread_name_of(DWORD tid);
#endif
#define L1O(what, key) do { if (display_l1_trace()) { const char *n_ = guest_thread_name_of(GetCurrentThreadId()); printf("l1-trace: %+8.2f %-26s lr %09llx %s %llx%c", display_l1_ms(), n_ ? n_ : "?", (unsigned long long)c->x[30], what, (unsigned long long)(key), 10); } } while (0)

#define A0 (c->x[0])
#define A1 (c->x[1])
#define A2 (c->x[2])
#define A3 (c->x[3])
#define A4 (c->x[4])
#define RET(v) (c->x[0] = (uint64_t)(v))
#define TICK_HZ 19200000ULL

typedef struct Obj {
    uint64_t key;
    struct Obj *next;
    CRITICAL_SECTION cs;
    CONDITION_VARIABLE cv;
    int signaled, autoclear;                 /* events */
    int count, max;                          /* semaphores */
    uint64_t *buf, cap, len, head;           /* message queues */
    HANDLE thread;                           /* threads */
    uint64_t fn, arg, stack, stack_size, name;
    int priority, finished;
    void *fiber;                             /* fibers */
    uint64_t tp;                             /* fibers: thread block (tpidr) of the host thread that runs the fiber now */
    int ideal_core, core_set;                /* threads: nn::os ideal core and affinity mask as the game set them */
    uint64_t core_mask;
    uint64_t target, user;                   /* multi-wait holders */
    struct Obj *holders[64];                 /* multi-wait */
    int holder_count;
    Ctx *fctx;                               /* fibers: the guest context of the fiber (R1 save / restore) */
    volatile DWORD run_tid;                  /* fibers: host thread running it now, 0 = switched away (R1) */
    void *fls_fiber;                         /* (R2) the host fiber that was switched away when `fls` was noted */
    void *fls;                               /* fibers: the fighter runtime's per-fiber block (FLS slot g_r1_fls_idx) when it last switched away (R1) */
    int is_pthread, detached;                /* pthread_create threads: joinable / detached */
    uint64_t retval;                         /* pthread_create threads: start routine's result, for pthread_join */
    DWORD rw_owner;                          /* reader/writer locks: host thread holding the write lock, 0 = none */
    int rw_readers, rw_wcount, rw_wreads;    /* reader/writer locks: readers, write recursion, reads taken by the writer */
    volatile LONG switch_outs;               /* fibers: times it switched away (rollback/debug/call_trace.c job trace: a job that suspends in the middle) */
    int fib_dead;                            /* fibers: finalized by the game while g_r1_keep_fibers kept its host fiber (os_r1_fibers_reap) */
#ifdef __APPLE__
    volatile DWORD mac_owner; int mac_depth; /* mutexes (macOS): the host thread that holds it now and how many times (a pthread mutex does not show its owner) */
#endif
} Obj;

#define BUCKETS 65536
static Obj *g_table[BUCKETS];
extern int g_r1_keep_fibers;                           /* R1 (r1_state.c): set only with SSBU_R1 */
DWORD g_r1_fls_idx = 0xFFFFFFFF;                       /* R1: FLS slot of fighter_host.c's per-fiber block (from the map) */
static SRWLOCK g_table_lock = SRWLOCK_INIT;

/* Round 17 (P3 section 16): every lock / unlock / event call of every guest thread came through this look-up, which
 * took ONE process-wide lock exclusively. Records are never removed and a record's key and next pointer never change
 * once it is in the table, so a look-up can walk the bucket without the lock; only a miss takes the lock (and looks
 * again under it). SSBU_OBJ_LOCKFREE=0: the lock at every look-up, as before. */
#define OBJ_LOCKFREE_DEFAULT 0
static int g_obj_lf = -1;
static Obj *obj(uint64_t key) {
    unsigned h = (unsigned)((key >> 3) * 2654435761u) & (BUCKETS - 1);
    if (g_obj_lf < 0) { const char *e = getenv("SSBU_OBJ_LOCKFREE"); g_obj_lf = e && e[0] ? atoi(e) != 0 : OBJ_LOCKFREE_DEFAULT; }
    if (g_obj_lf) {
        Obj *f = *(Obj *volatile *)&g_table[h];
        while (f && f->key != key) f = f->next;
        if (f) return f;
    }
    AcquireSRWLockExclusive(&g_table_lock);
    Obj *o = g_table[h];
    while (o && o->key != key) o = o->next;
    if (!o) {
        o = calloc(1, sizeof *o);
        o->key = key;
        InitializeCriticalSection(&o->cs);
        InitializeConditionVariable(&o->cv);
        o->next = g_table[h];
        InterlockedExchangePointer((void *volatile *)&g_table[h], o);      /* published complete */
    }
    ReleaseSRWLockExclusive(&g_table_lock);
    return o;
}
/* Forget an object so a new one created at the same address starts clean. */
static void obj_reset(uint64_t key) {
    Obj *o = obj(key);
    EnterCriticalSection(&o->cs);
    o->signaled = o->autoclear = o->count = o->max = 0;
    o->len = o->head = 0;
    o->holder_count = 0;
    o->rw_owner = 0; o->rw_readers = o->rw_wcount = o->rw_wreads = 0;
    LeaveCriticalSection(&o->cs);
}

static DWORD ns_to_ms(int64_t ns) { return ns <= 0 ? 0 : (DWORD)((ns + 999999) / 1000000); }

/* nn::os::SleepThread takes nanoseconds and the console's timer is good to a few microseconds. Sleep() counts whole
 * milliseconds on a 1 ms (or 15.6 ms) grid, so the wait runs on a high-resolution waitable timer (100 ns units,
 * Windows 10 1803 and later); Sleep() is only the fallback. A zero or negative span yields, as on the console. */
static void sleep_ns(int64_t ns) {
    static __declspec(thread) HANDLE timer;
    static __declspec(thread) int no_timer;
    LARGE_INTEGER due;
    if (ns <= 0) { SwitchToThread(); return; }
    if (!timer && !no_timer) {
        timer = CreateWaitableTimerExW(NULL, NULL, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
        if (!timer) no_timer = 1;
    }
    due.QuadPart = -((ns + 99) / 100);
    /* Session 8 (track V), SSBU_SLEEP_LOG=1: a line for every sleep that lasted 2 ms longer than asked (first 200). */
    static int lg = -1; static LONG nl;
    if (lg < 0) lg = getenv("SSBU_SLEEP_LOG") && atoi(getenv("SSBU_SLEEP_LOG"));
    LARGE_INTEGER q0, q1, fq;
    if (lg) QueryPerformanceCounter(&q0);
    if (!timer || !SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE)) Sleep(ns_to_ms(ns));
    else WaitForSingleObject(timer, INFINITE);
    if (lg) {
        extern long long nvn_front_frame_next(void);
        QueryPerformanceCounter(&q1); QueryPerformanceFrequency(&fq);
        double ms = (double)(q1.QuadPart - q0.QuadPart) * 1000.0 / (double)fq.QuadPart, asked = (double)ns / 1e6;
        {   /* per thread and frame: how many sleeps, asked and slept in all; a line when a frame after 1900 had over 8 ms of them */
            static __declspec(thread) long long fr0, cnt, zero; static __declspec(thread) double a_sum, s_sum, a_max; static LONG nf;
            long long fr = nvn_front_frame_next();
            if (fr != fr0) {
                if (fr0 > 1900 && s_sum > 8.0 && InterlockedIncrement(&nf) <= 300) printf("sleep_log: frame %lld, thread %lu: %lld sleeps in the frame, asked %.3f ms in all (longest asked %.3f), slept %.3f ms\n", fr0, GetCurrentThreadId(), cnt, a_sum, a_max, s_sum);
                fr0 = fr; cnt = 0; a_sum = s_sum = a_max = 0;
            }
            cnt++; a_sum += asked; s_sum += ms; if (asked > a_max) a_max = asked;
        }
        if (ms > asked + 2.0 && InterlockedIncrement(&nl) <= 600) { printf("sleep_log: frame %lld, thread %lu: asked %.3f ms, slept %.3f ms (%s)\n", nvn_front_frame_next(), GetCurrentThreadId(), asked, ms, timer ? "high-resolution timer" : "Sleep"); fflush(stdout); }
    }
}

/* nn::os thread priorities run from 0 (highest) to 31 (lowest), 16 is the default; the application's main thread
 * starts at the priority of its NPDM (44 - 28 = 16 in nn::os terms). Windows has seven levels per process class:
 * the order is kept, the spacing is not. */
#define OS_DEFAULT_PRIORITY 16
#define OS_DEFAULT_CORE 0                    /* main.npdm: default core id 0 */
/* Console scheduling model, OPT-IN: SSBU_OS_CONSOLE_CORES=1 (bounded round 2026-10-09). What the game asks of nn::os in a
 * match (os_thread_report, the list at the end of every run): every thread is created on ONE core of the console's
 * three (mask 1, 2 or 4) except four with mask 7, at the priorities 1, 8, 9, 15, 16, 23 and 31, and the console runs on
 * each core only the highest-priority ready thread of that core. With the switch on:
 *   - three host processors stand for the console's cores 0..2 and every guest thread's affinity is its nn::os core mask
 *     mapped onto them (set at StartThread and at every SetThreadCoreMask), so two threads the console keeps on one core
 *     never run at the same time here either;
 *   - six priority levels instead of five (<= 4, 5..8, 9..15, 16, 17..27, 28..31), Windows' dynamic priority boost off:
 *     the order of the seven values the game uses is kept except 9 against 15;
 *   - GetCurrentCoreNumber / GetCurrentProcessorNumber answer the core the thread is really on.
 * NOT the console's scheduler all the same: Windows time-slices equal priorities, other processes of the PC take the
 * three processors too, and host-side threads (graphics driver, audio device, movie decoding) are not part of it.
 * Off by default: three pinned processors on a busy PC cost frame rate (measured in the round: see R6_fake_audit.md). */
static int g_cc = -1;
static DWORD_PTR g_cc_core[3];
static int console_cores(void) {
    if (g_cc < 0) {
        int n = 0, on = 0;
        if (getenv("SSBU_OS_CONSOLE_CORES")) {
            DWORD_PTR proc = 0, sys = 0;
            GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys);
            for (int b = (int)(sizeof(DWORD_PTR) * 8) - 1; b >= 0 && n < 3; b--)      /* from the top, every second processor: not two hardware threads of one core */
                if (proc >> b & 1) { g_cc_core[n++] = (DWORD_PTR)1 << b; b--; }
            on = n == 3;
            printf("nn::os: console core model %s (SSBU_OS_CONSOLE_CORES): host processor masks %llx %llx %llx for cores 0 1 2\n", on ? "ON" : "NOT possible (fewer than 3 usable processors)",
                   (unsigned long long)g_cc_core[0], (unsigned long long)g_cc_core[1], (unsigned long long)g_cc_core[2]);
        }
        g_cc = on;
    }
    return g_cc;
}
static void apply_sched(HANDLE h, uint64_t core_mask) {
    DWORD_PTR m = 0;
    if (!console_cores() || !h) return;
    for (int i = 0; i < 3; i++) if (core_mask >> i & 1) m |= g_cc_core[i];
    SetThreadAffinityMask(h, m ? m : g_cc_core[0]);
    SetThreadPriorityBoost(h, TRUE);
}
static int host_priority(int prio) {
    if (console_cores()) {
        if (prio <= 4) return THREAD_PRIORITY_TIME_CRITICAL;
        if (prio <= 8) return THREAD_PRIORITY_HIGHEST;
    }
    if (prio <= 4) return THREAD_PRIORITY_HIGHEST;
    if (prio <= 15) return THREAD_PRIORITY_ABOVE_NORMAL;
    if (prio == 16) return THREAD_PRIORITY_NORMAL;
    if (prio <= 27) return THREAD_PRIORITY_BELOW_NORMAL;
    return THREAD_PRIORITY_LOWEST;
}

/* ---------------------------------------------------------------- threads */
static __declspec(thread) uint64_t t_thread;          /* guest ThreadType* of the running thread */
static __declspec(thread) uint64_t t_tls[64];
static uint64_t g_tls_dtor[64];                       /* guest destructor of each slot, 0 = none */
static volatile LONG g_tls_used[64];
static void tls_run_destructors(Ctx *c);
static void pkey_run_destructors(Ctx *c);
static __declspec(thread) uint64_t t_fiber;           /* guest FiberType* currently running, 0 if none */
static __declspec(thread) void *t_thread_fiber;       /* host fiber of the thread itself */
/* A fiber can be resumed by another host thread than the one it left. The compiler computes the address of a thread
 * variable once per function and keeps it across calls, so after a SwitchToFiber or a guest call (which can switch)
 * the old thread's variables would be read and written: fiber_main then switched to the OLD thread's own fiber, whose
 * stack continued on the wrong thread until its thread function returned there - a TaskWorker "finished" and the game
 * waited for it forever (Linux build, frozen after 15 minutes of play, 2026-10-14). These accessors are not inlined
 * and the empty asm keeps the compiler from treating them as pure, so every use reads the running thread's own copy. */
static __attribute__((noinline)) uint64_t fiber_cur(void) { __asm__ volatile("" ::: "memory"); return t_fiber; }
#ifdef __APPLE__
/* (macOS, 2026-11-28, measured: "that fiber is marked as running on thread 0") the rollback's hold asks which fibers run
 * on a thread now by Obj.run_tid, and after loads that mark is wrong for some of them (the host record was finalized or
 * set up again in frames that were rolled back): a worker ran such a fiber under a capture and the hold never saw it.
 * Each host thread also writes the fiber it runs into a slot of its own here; os_mac_fibers_current lists them. */
static volatile uint64_t g_mac_curfib[256]; static volatile DWORD g_mac_curfib_tid[256]; static volatile LONG g_mac_curfib_n; static __declspec(thread) int t_mac_cf = -1;
static void mac_curfib_set(uint64_t f) {
    if (t_mac_cf < 0) { if (!f) return; LONG i = InterlockedIncrement(&g_mac_curfib_n) - 1; t_mac_cf = i < 256 ? (int)i : 256; }
    if (t_mac_cf < 256) { g_mac_curfib_tid[t_mac_cf] = GetCurrentThreadId(); g_mac_curfib[t_mac_cf] = f; }
}
static __attribute__((noinline)) void fiber_set_cur(uint64_t f) { __asm__ volatile("" ::: "memory"); t_fiber = f; mac_curfib_set(f); }
#else
static __attribute__((noinline)) void fiber_set_cur(uint64_t f) { __asm__ volatile("" ::: "memory"); t_fiber = f; }
#endif
static __attribute__((noinline)) void *thread_fiber(void) {
    __asm__ volatile("" ::: "memory");
    if (!t_thread_fiber) t_thread_fiber = ConvertThreadToFiber(NULL);
    return t_thread_fiber;
}
static uint8_t g_main_thread[0x400];
uint64_t os_main_thread_type(void) { return (uint64_t)(uintptr_t)g_main_thread; }   /* boot.c: stored at thread block +0x1f8, as [sdk 0x3349dc] does */
uint64_t g_main_stack_base, g_main_stack_size;        /* set by boot.c */
static volatile LONG g_thread_count;

static Ctx *new_ctx(uint64_t stack_top) {
    Ctx *c = _aligned_malloc(sizeof *c, 16);
    memset(c, 0, sizeof *c);
    c->x[31] = stack_top & ~15ull;
    c->tpidr = (uint64_t)VirtualAlloc(NULL, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    return c;
}

/* Every guest thread's context, so a report can say where each one is. */
static struct { Obj *o; Ctx *c; int stale; } g_threads[256];      /* (R3 lwr) stale: an older run of the same thread object (started again) */
static volatile LONG g_threads_n;

void dump_guest_threads(FILE *out) {
    fprintf(out, "\nguest threads (last function entered, link register):\n");
    for (int i = 0; i < g_threads_n && i < 256; i++) {
        Obj *o = g_threads[i].o;
        Ctx *c = g_threads[i].c;
        fprintf(out, "  %-20s %s  f_%llx  lr=%llx  %s%s (from %llx)\n", o->name ? (const char *)(uintptr_t)o->name : "?",
                o->finished ? "finished" : "running ", (unsigned long long)c->fn, (unsigned long long)c->x[30],
                c->in_import ? "in " : "", c->in_import ? c->in_import : "guest code", (unsigned long long)c->import_from);
    }
}

#ifndef _WIN32
/* Freeze report (nvn_vk_wd.c): every guest thread, the host import it is blocked in, and the state of the nn::os object
 * its first argument names (looked up without creating one). A worker thread listed as "finished" that should run
 * forever, or a wait on an object that is signaled, points at the cause. */
static Obj *obj_peek(uint64_t key);                   /* below (R1): a look-up without the table lock */
void os_wait_report(FILE *out) {
    fprintf(out, "  guest threads (blocking import, its first argument, the state of that nn::os object):\n");
    for (int i = 0; i < g_threads_n && i < 256; i++) {
        Obj *o = g_threads[i].o;
        Ctx *c = g_threads[i].c;
        if (!o || !c) continue;
        fprintf(out, "    %-28s %s f_%llx lr=%llx %s x0=%llx", o->name ? (const char *)(uintptr_t)o->name : "?", o->finished ? "FINISHED" : "running ",
                (unsigned long long)c->fn, (unsigned long long)c->x[30], c->in_import ? c->in_import : "(guest code)", (unsigned long long)c->x[0]);
        Obj *w = !o->finished && c->in_import && c->x[0] > 0x10000 ? obj_peek(c->x[0]) : NULL;
        if (w) fprintf(out, " -> signaled %d autoclear %d count %d", w->signaled, w->autoclear, w->count);
        fputc('\n', out);
    }
}
#endif

/* (R3 lwr, runs lwr5..lwr13: "NetSystem" never at a wait for the rollback ring's base state) a ThreadType started again (the
 * game's NetSystem thread, each time a Local Wireless session starts) is the same object: its older slot kept the finished
 * run's context with the NEW run's thread handle, a context that never changes again (guest code, no import) paired with a
 * live thread. The older slots of the object are stale from then on: no handle is given out for them. */
static void thread_slots_stale(Obj *o, LONG slot) { for (LONG j = 0; j < slot && j < 256; j++) if (g_threads[j].o == o) g_threads[j].stale = 1; }
#if defined(__linux__) || defined(__APPLE__)
/* A long session starts more threads than the 256 slots (Pia/NetSystem are started again for every room). Reuse a
 * slot whose run is over instead of appending past the table: a live thread that started after the 256th start would
 * otherwise never be held or marked (the Pia ReceiveThreadStream of the second room in the two-instance run). */
static SRWLOCK g_threads_lock = SRWLOCK_INIT;
static LONG thread_slot_new(Obj *o) {
    LONG n = __atomic_load_n(&g_threads_n, __ATOMIC_ACQUIRE);
    LONG same = -1, over = -1;
    for (LONG j = 0; j < n && j < 256; j++) {
        Obj *p = g_threads[j].o;
        if (!p) { if (over < 0) over = j; continue; }
        if (p == o) { if ((g_threads[j].stale || p->finished) && same < 0) same = j; }
        else if (p->finished && over < 0) over = j;
    }
    if (same >= 0) return same;
    if (over >= 0) return over;
    return InterlockedIncrement(&g_threads_n) - 1;
}
static LONG thread_slot_claim(Obj *o, Ctx *c) {
    AcquireSRWLockExclusive(&g_threads_lock);
    LONG slot = thread_slot_new(o);
    if (slot >= 0 && slot < 256) { g_threads[slot].o = o; g_threads[slot].c = c; g_threads[slot].stale = 0; }
    thread_slots_stale(o, slot);
    ReleaseSRWLockExclusive(&g_threads_lock);
    return slot;
}
#endif
/* hitch.c (SSBU_HITCH): guest thread i -> context, name, host handle; 0 past the end. */
int guest_thread_info(int i, Ctx **c, const char **name, HANDLE *h) {
    if (i < 0 || i >= g_threads_n || i >= 256 || !g_threads[i].o || !g_threads[i].c) return 0;
    *c = g_threads[i].c; *name = g_threads[i].o->name ? (const char *)(uintptr_t)g_threads[i].o->name : NULL; *h = g_threads[i].o->finished || g_threads[i].stale ? NULL : g_threads[i].o->thread;
    return 1;
}
void hitch_cur_ctx(Ctx *c);
/* Name of the guest thread running on host thread `tid`, or NULL (nvn_gl.c: CPU time per thread, P3). */
const char *guest_thread_name_of(DWORD tid) {
    for (int i = 0; i < g_threads_n && i < 256; i++) {
        Obj *o = g_threads[i].o;
        if (o && o->thread && GetThreadId(o->thread) == tid) return o->name ? (const char *)(uintptr_t)o->name : "?";
    }
    return NULL;
}
#if defined(__linux__) || defined(__APPLE__)
/* The online network's own threads (Pia / nn::ldn): their state is an external side channel, not simulation state. The ring
 * holds them at a wait, but must not rewind their guest stack/registers or absorb their faults (rollback/model/threads.c and
 * rollback/controller/fault_recovery_posix.c). */
int os_thread_is_network_name(const char *name) {
    return name && (strstr(name, "Pia") || strstr(name, "NetSystem"));
}
int os_thread_guest_stack(HANDLE h, uint64_t *lo, uint64_t *hi) {
    for (int i = 0; i < g_threads_n && i < 256; i++) {
        Obj *o = g_threads[i].o;
        if (o && o->thread == h && o->stack && o->stack_size) { *lo = o->stack; *hi = o->stack + o->stack_size; return 1; }
    }
    return 0;
}
#endif

static DWORD WINAPI thread_main(LPVOID arg) {
    Obj *o = arg;
    t_thread = o->key;
    { void display_perf_thread(void); display_perf_thread(); }      /* track V session 14: the game's threads on the performance cores of a hybrid CPU (display.c; SSBU_PCORES=0 off) */
    Ctx *c = new_ctx(o->stack + o->stack_size);
#if defined(__linux__) || defined(__APPLE__)
    rb_park_bind(c);
#endif
    os_mutex_ctx_bind(c, os_mutex_held_slot(), os_mutex_stack_slot());
    wr64(c->tpidr + 0x1f8, o->key);                   /* Horizon thread-local region: the ThreadType pointer lives at +0x1f8 */
#if defined(__linux__) || defined(__APPLE__)
    LONG slot = thread_slot_claim(o, c);
    if (os_thread_is_network_name(o->name ? (const char *)(uintptr_t)o->name : NULL)) {
        printf("r1: NETWORK: %s starts as guest thread %ld (start %ld)\n", (const char *)(uintptr_t)o->name, slot, (long)g_threads_n);
        fflush(stdout);
    }
#else
    LONG slot = InterlockedIncrement(&g_threads_n) - 1;
    if (slot < 256) { g_threads[slot].o = o; g_threads[slot].c = c; }
    thread_slots_stale(o, slot);
#endif
    c->x[0] = o->arg;
    trace_printf("--- thread %llx started (entry %llx, name %s)\n", (unsigned long long)o->key, (unsigned long long)o->fn,
                 o->name ? (const char *)(uintptr_t)o->name : "?");
    call_guest(c, o->fn);
    pkey_run_destructors(c);                          /* pthread keys a plugin's Rust std made on this game thread */
    tls_run_destructors(c);
    os_mutex_ctx_unbind(c);
#if defined(__linux__) || defined(__APPLE__)
    rb_park_unbind(c);
#endif
    trace_printf("--- thread %llx finished\n", (unsigned long long)o->key);
#if defined(__linux__) || defined(__APPLE__)
    if (os_thread_network_excluded() && os_thread_is_network_name((const char *)(uintptr_t)o->name)) { void r1_sim_clear(uint64_t, uint64_t); r1_sim_clear(o->stack, o->stack_size); }
#endif
    EnterCriticalSection(&o->cs);
    o->finished = 1;
    WakeAllConditionVariable(&o->cv);
    LeaveCriticalSection(&o->cs);
    return 0;
}

static void os_CreateThread(Ctx *c) {                 /* (ThreadType*, fn, arg, stack, stackSize, priority[, core]) */
    Obj *o = obj(A0);
    o->fn = A1; o->arg = A2; o->stack = A3; o->stack_size = A4; o->priority = (int)c->x[5];
    o->finished = 0; o->thread = NULL; o->name = 0;
    o->ideal_core = OS_DEFAULT_CORE; o->core_mask = 1ull << OS_DEFAULT_CORE; o->core_set = 1;
    RET(0);
}
static void os_CreateThreadOnCore(Ctx *c) {           /* (ThreadType*, fn, arg, stack, stackSize, priority, idealCore) */
    uint64_t t = A0;
    int core = (int)c->x[6];
    os_CreateThread(c);
    if (core >= 0 && core < 64) { Obj *o = obj(t); o->ideal_core = core; o->core_mask = 1ull << core; }
}
/* Evidence for the audit rows "nn::os objects" / "thread scheduling" (bounded round 2026-10-09): every thread the game
 * starts, with the nn::os arguments it was given, and every later change of priority or core mask. Printed at the end
 * of a run by os_thread_report (hostrt.c report_and_exit). */
static char g_oslog[24000];
static volatile LONG g_oslog_n, g_oslog_lock;
static void oslog(const char *fmt, ...) {
    char line[320];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n >= (int)sizeof line) n = (int)sizeof line - 1;
    while (InterlockedCompareExchange(&g_oslog_lock, 1, 0)) YieldProcessor();
    if (g_oslog_n + n < (LONG)sizeof g_oslog - 1) { memcpy(g_oslog + g_oslog_n, line, (size_t)n); g_oslog_n += n; }
    g_oslog_lock = 0;
}
/* Track R1 (r1_state.c, SSBU_R1 only): every emulated object's waitable state (event flag, semaphore count, queue
 * length), to compare a save point with a restore point. Reads without the objects' locks (diagnostic). */
void os_r1_objs(void (*cb)(uint64_t key, int signaled, int count, uint64_t len, uint64_t thread, uint64_t stack, uint64_t stack_size)) {
    for (int h = 0; h < BUCKETS; h++)
        for (Obj *o = g_table[h]; o; o = o->next)
            cb(o->key, o->signaled, o->count, o->len, (uint64_t)(uintptr_t)o->thread | (uint64_t)(uintptr_t)o->fiber, o->thread ? o->stack : 0, o->thread ? o->stack_size : 0);
}
/* Rollback (SSBU_STATE_OBJS): the scalar state of the wait object `key` as a capture recorded it (an event's signalled flag, a semaphore's count),
 * put back at a load; the object's waiters are woken so they test it again. Every guest thread is held when this runs (a thread suspended inside
 * a wait may be holding the object's lock for an instant: then the object is skipped, and 0 is returned). Returns 1 = changed, 2 = was already
 * equal, 0 = skipped (no such object, or its lock is taken). Reading the fields without the lock is safe because nothing runs. */
int os_r1_obj_set(uint64_t key, int signaled, int count) {
    unsigned h = (unsigned)((key >> 3) * 2654435761u) & (BUCKETS - 1);
    Obj *o = g_table[h]; while (o && o->key != key) o = o->next;
    if (!o) return 0;
    if (o->signaled == signaled && o->count == count) return 2;
    if (!TryEnterCriticalSection(&o->cs)) return 0;
    o->signaled = signaled; o->count = count;
    LeaveCriticalSection(&o->cs);
    WakeAllConditionVariable(&o->cv);
    return 1;
}
/* R1: every fiber that has run: its guest context and stack */
/* (R2 round 3) the objects that have a host fiber are cached in table order: the full walk of the 65,536 buckets cost
 * ~0.15 ms per call, 3 calls per ring capture. The cache is rebuilt when a fiber is made or handed back (g_fib_gen). */
static volatile LONG g_fib_gen = 1; static LONG g_fib_cgen; static Obj **g_fib_c; static int g_fib_cn, g_fib_ccap;
void os_r1_fibers(void (*cb)(uint64_t key, Ctx *c, uint64_t stack, uint64_t stack_size, void *fiber)) {
    if (g_fib_cgen != g_fib_gen) {
        LONG gen = g_fib_gen; g_fib_cn = 0;
        for (int h = 0; h < BUCKETS; h++)
            for (Obj *o = g_table[h]; o; o = o->next)
                if (o->fiber) { if (g_fib_cn >= g_fib_ccap) { g_fib_ccap = g_fib_ccap ? g_fib_ccap * 2 : 256; g_fib_c = realloc(g_fib_c, (size_t)g_fib_ccap * sizeof *g_fib_c); } g_fib_c[g_fib_cn++] = o; }
        g_fib_cgen = gen;
    }
    /* (2026-11-04) a fiber the game finalized (fib_dead: its host fiber only kept for a ring load) is not part of the game's
     * state any more: left out. Before, every capture saved it (its host stack copied, then copied back at every load), and
     * the last capture's list (g_guest_fibers) then named it, so r1_ring_fiber_in_use kept os_r1_fibers_reap from ever
     * deleting it: the list only grew (a real hour of online play: 17 -> 272 fibers, the capture +1 ms, a load 4.9 -> 15 ms,
     * the game from 60 to ~30 fps by the 17th match). A load of a state from before the finalize still gives it back (that
     * state's list names it, and the ring keeps it from the reap meanwhile). SSBU_R1_DEADFIB=1: listed as before. */
    static int keep_dead = -1; if (keep_dead < 0) { const char *e = getenv("SSBU_R1_DEADFIB"); keep_dead = e && e[0] == '1'; }
    for (int i = 0; i < g_fib_cn; i++) { Obj *o = g_fib_c[i]; if (o->fiber && (keep_dead || !o->fib_dead)) cb(o->key, o->fctx, o->stack, o->stack_size, o->fiber); }
}
void os_thread_report(FILE *out) {
    if (!g_oslog_n) return;
    fprintf(out, "nn::os threads of this run (priority 0 highest .. 31 lowest; cores 0..2 exist on the console):\n%.*s", (int)g_oslog_n, g_oslog);
}
static void os_StartThread(Ctx *c) {
    Obj *o = obj(A0);
    oslog("  start  %-28s entry %llx priority %2d ideal core %d mask %llx stack 0x%llx (called from %llx)\n", o->name ? (const char *)(uintptr_t)o->name : "?",
          (unsigned long long)o->fn, o->priority, o->ideal_core, (unsigned long long)o->core_mask, (unsigned long long)o->stack_size, (unsigned long long)c->x[30]);
    InterlockedIncrement(&g_thread_count);
    o->thread = CreateThread(NULL, (SIZE_T)256 << 20, thread_main, o, STACK_SIZE_PARAM_IS_A_RESERVATION | CREATE_SUSPENDED, NULL);
    if (o->thread) { SetThreadPriority(o->thread, host_priority(o->priority)); apply_sched(o->thread, o->core_mask); ResumeThread(o->thread); }
}
/* boot.c, on the main guest thread before the game starts: main.npdm gives it core 0 and priority 44 - 28 = 16 */
void os_apply_main_sched(void) {
    if (!console_cores()) return;
    apply_sched(GetCurrentThread(), 1ull << OS_DEFAULT_CORE);
    SetThreadPriority(GetCurrentThread(), host_priority(OS_DEFAULT_PRIORITY));
}
static void os_WaitThread(Ctx *c) { Obj *o = obj(A0); if (o->thread) WaitForSingleObject(o->thread, INFINITE); }
static void os_DestroyThread(Ctx *c) { Obj *o = obj(A0); if (o->thread) { CloseHandle(o->thread); o->thread = NULL; } }
static void os_SetThreadName(Ctx *c) {               /* the guest string may be a temporary: keep a copy */
    char *copy = _strdup((const char *)(uintptr_t)A1);
    obj(A0)->name = (uint64_t)(uintptr_t)copy;
}
static void os_GetCurrentThread(Ctx *c) { RET(t_thread ? t_thread : (uint64_t)g_main_thread); }
static Obj *thread_obj(uint64_t key);
static void os_GetThreadPriority(Ctx *c) { RET((int64_t)thread_obj(A0 == (uint64_t)(uintptr_t)g_main_thread ? 0 : A0)->priority); }
static void os_ChangeThreadPriority(Ctx *c) {
    Obj *o = obj(A0);
    int old = o->priority;
    oslog("  change priority of %s: %d -> %d (called from %llx)\n", A0 == (uint64_t)(uintptr_t)g_main_thread ? "the main thread" : o->name ? (const char *)(uintptr_t)o->name : "?", old, (int)A1, (unsigned long long)c->x[30]);
    o->priority = (int)A1;
    if (o->thread) SetThreadPriority(o->thread, host_priority(o->priority));
    else if (A0 == (uint64_t)(uintptr_t)g_main_thread || A0 == t_thread) SetThreadPriority(GetCurrentThread(), host_priority(o->priority));
    RET((int64_t)old);
}
static void os_GetThreadId(Ctx *c) { Obj *o = obj(A0); RET(o->thread ? GetThreadId(o->thread) : GetCurrentThreadId()); }
static void os_YieldThread(Ctx *c) { (void)c; SwitchToThread(); }
/* SSBU_MOVIE_LOG: the movie player's pre-roll loop [game 0x71036f27b4] sleeps 10 ms up to 125 times until its video
 * renderer holds more than 1 frame (+0xb0) and its audio renderer has filled more than 8 / 16 buffers (+0x110). */
static void movie_preroll_diag(Ctx *c) {
    static int on = -1, n;
    if (on < 0) on = getenv("SSBU_MOVIE_LOG") != NULL;
    if (!on || c->import_from != GA(0x71036f2814ULL) || (n++ % 25)) return;
    uint64_t p = c->x[21], vr = rd64(p + 0x58) ? rd64(rd64(p + 0x58)) : 0, ar = rd64(p + 0x68) ? rd64(rd64(p + 0x68)) : 0;
    printf("movie: pre-roll sleep %d (loop count %u of %u): video frames queued %lld", n, (unsigned)c->x[24], (unsigned)c->x[25], vr ? (long long)rd64(vr + 0xb0) : -1LL);
    if (ar) printf("; audio: filled %lld, accumulate %u, pool %d buffers of %d bytes (flush at %d), free %lld, pending outputs %lld, +0x40 %d", (long long)rd64(ar + 0x110), rd8(ar + 0x50), (int)rd32(ar + 0x44), (int)rd32(ar + 0x48), (int)rd32(ar + 0x4c),
        (long long)((rd64(ar + 0x78) - rd64(ar + 0x70)) / 0x40), (long long)((rd64(ar + 0x60) - rd64(ar + 0x58)) / 0x18), (int)rd32(ar + 0x40));
    printf("%c", 10);
}
/* (rollback, 2026-10-28: the black screen after a match) the main thread waited for ever in 0x7103737a10, sleeping 1 ms a
 * time: either for room in the sound engine's command queue (sleep returns to 0x7103737b40) or for the object it releases
 * (+ 0x10 of the handle in x19) to be idle (its vtable + 0x20 returns 1; sleep returns to 0x7103737bac). After 2 s of it,
 * once: the handle, the object and its vtable entry, to see what it still waits for. */
static int sl_peek(uint64_t a, void *out, size_t n) { SIZE_T got = 0; return a >= 0x10000 && ReadProcessMemory(GetCurrentProcess(), (const void *)(uintptr_t)a, out, n, &got) && got == n; }
static void sleep_wait_diag(Ctx *c) {
    static __declspec(thread) int n;                    /* (per thread: the other threads' sleeps must not reset it) */
    static __declspec(thread) uint64_t last;
    static volatile LONG told, told_other;
    uint64_t lr = c->x[30];
    if (lr != last) { last = lr; n = 0; }
    if (++n != 2000) return;
    if (lr < 0x7103737a10ull || lr >= 0x7103737cd0ull) {  /* (any other place a thread sleeps 2000 times in a row from: said, in case the return address is not where expected) */
        if (InterlockedIncrement(&told_other) <= 10) { printf("r1: SOUND WAIT: (another place) thread %lu slept 2000 times in a row returning to %llx (fn %llx), x19 %llx\n", (unsigned long)GetCurrentThreadId(), (unsigned long long)lr, (unsigned long long)c->fn, (unsigned long long)c->x[19]); fflush(stdout); }
        return;
    }
    if (told >= 3) return;
    InterlockedIncrement(&told);
    uint64_t h = c->x[19], ob = 0, vt = 0, fn = 0; uint32_t hw[24] = {0}, ow[24] = {0};
    sl_peek(h, hw, sizeof hw); sl_peek(h + 0x10, &ob, 8);
    if (ob) { sl_peek(ob, &vt, 8); sl_peek(ob, ow, sizeof ow); }
    if (vt) sl_peek(vt + 0x20, &fn, 8);
    printf("r1: SOUND WAIT: the main thread has slept 2 s in 0x7103737a10 (return address %llx: %s); handle x19 %llx, object %llx, vtable %llx, its + 0x20 %llx\n",
           (unsigned long long)lr, lr == 0x7103737b40ull ? "waiting for room in the command queue" : lr == 0x7103737bacull ? "waiting for the object to be idle" : "?",
           (unsigned long long)h, (unsigned long long)ob, (unsigned long long)vt, (unsigned long long)fn);
    for (int k = 0; k < 24; k += 8) printf("r1: SOUND WAIT:   handle + %02x: %08x %08x %08x %08x %08x %08x %08x %08x\n", k * 4, hw[k], hw[k + 1], hw[k + 2], hw[k + 3], hw[k + 4], hw[k + 5], hw[k + 6], hw[k + 7]);
    for (int k = 0; k < 24; k += 8) printf("r1: SOUND WAIT:   object + %02x: %08x %08x %08x %08x %08x %08x %08x %08x\n", k * 4, ow[k], ow[k + 1], ow[k + 2], ow[k + 3], ow[k + 4], ow[k + 5], ow[k + 6], ow[k + 7]);
    fflush(stdout);
}
/* (2026-11-03) a network thread of the game (NetSystem, Pia) waking from a sleep in a rollback fight waits until no load can
 * go back before this point (rollback_controller.c rbg_net_thread_may_run: its work after a capture was undone by a load,
 * its packets were not: a crash in NetSystem). At most 100 ms (then it goes on as before). SSBU_RB_NET_GATE=0: off. */
static int net_thread_now(void) {
    static __declspec(thread) int is = -1;
    if (is >= 0) return is;
    Obj *o = t_thread ? obj(t_thread) : NULL;
    const char *n = o && o->name ? (const char *)(uintptr_t)o->name : NULL;
    if (!n) return 0;                                   /* (no name yet: asked again next time) */
    is = strstr(n, "NetSystem") || strstr(n, "Pia");
    return is;
}
static void net_thread_gate(void) {
    static int on = -1; static volatile LONG64 gated, waited_us, timeouts;
    if (on < 0) { const char *e = getenv("SSBU_RB_NET_GATE"); on = !(e && e[0] == '0'); }
    if (!on || !net_thread_now()) return;
    int rbg_net_thread_may_run(void);
    if (rbg_net_thread_may_run()) return;
    LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    double ms = 0;
    while (!rbg_net_thread_may_run()) {
        Sleep(1); QueryPerformanceCounter(&t1); ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
        if (ms >= 100.0) break;
    }
    LONG64 n = InterlockedIncrement64(&gated); InterlockedAdd64(&waited_us, (LONG64)(ms * 1000.0));
    if (ms >= 100.0) { LONG64 k = InterlockedIncrement64(&timeouts); if (k <= 20) printf("r1: RB NET: network thread gate: waited 100 ms for the frame to be final, went on (%lld times)\n", (long long)k); }
    if (n % 2000 == 0) printf("r1: RB NET: network thread gate: %lld wakeups held back, %.1f ms each on average, %lld at the 100 ms limit\n", (long long)n, waited_us / 1000.0 / (double)n, (long long)timeouts);
}
static void os_SleepThread(Ctx *c) {
    movie_preroll_diag(c);
    sleep_wait_diag(c);
    if ((int64_t)A0 > 1000000000ll) {                    /* a sleep over one second is rare: say who asked and for how long (a deadline computed from a clock the game keeps in its memory can come out huge after a rollback) */
        static LONG lines; if (InterlockedIncrement(&lines) <= 20) printf("nn::os::SleepThread: asked to sleep %lld ms (%llx ns) by f_%llx (return address %llx)\n", (long long)((int64_t)A0 / 1000000ll), (unsigned long long)A0, (unsigned long long)c->fn, (unsigned long long)c->x[30]);
    }
    sleep_ns((int64_t)A0);
    net_thread_gate();
}
static void os_GetCurrentStackInfo(Ctx *c) {
    Obj *o = t_thread ? obj(t_thread) : NULL;
    if (A0) wr64(A0, o ? o->stack : g_main_stack_base);
    if (A1) wr64(A1, o ? o->stack_size : g_main_stack_size);
}
/* Core numbers and affinity masks. The console runs the application on cores 0..2 (GetThreadAvailableCoreMask = 7);
 * a thread is created on one core (the NPDM default core 0, or the one given to CreateThread) and stays there until
 * SetThreadCoreMask widens its mask. The values are kept per thread and returned as set; the Windows scheduler is
 * not told to pin anything (a PC has more than three cores and the game's threads would pile up on host CPU 0). */
static Obj *thread_obj(uint64_t key) {
    Obj *o = obj(key ? key : (uint64_t)(uintptr_t)g_main_thread);
    if (!o->core_set) { o->core_set = 1; o->ideal_core = OS_DEFAULT_CORE; o->core_mask = 1ull << OS_DEFAULT_CORE; if (!o->priority) o->priority = OS_DEFAULT_PRIORITY; }
    return o;
}
static void os_SetThreadCoreMask(Ctx *c) {            /* (ThreadType*, int idealCore, Bit64 affinityMask) */
    Obj *o = thread_obj(A0);
    int ideal = (int)A1;
    uint64_t mask = A2;
    oslog("  core mask of %s: ideal %d mask %llx (was ideal %d mask %llx; %s; called from %llx)\n", A0 == (uint64_t)(uintptr_t)g_main_thread || !A0 ? "the main thread" : o->name ? (const char *)(uintptr_t)o->name : "?",
          ideal, (unsigned long long)mask, o->ideal_core, (unsigned long long)o->core_mask, o->thread ? "running" : "not started", (unsigned long long)c->x[30]);
    int is_self = t_thread ? A0 == t_thread : (!A0 || A0 == (uint64_t)(uintptr_t)g_main_thread);      /* the calling thread names itself */
    HANDLE h = o->thread ? o->thread : is_self ? GetCurrentThread() : NULL;                             /* NULL: not started yet (applied at StartThread) */
    if (ideal == -2) { o->ideal_core = OS_DEFAULT_CORE; o->core_mask = 1ull << OS_DEFAULT_CORE; apply_sched(h, o->core_mask); return; }   /* IdealCoreUseDefaultValue: mask is ignored */
    if (ideal == -3) { o->core_mask = mask; apply_sched(h, o->core_mask); return; }                           /* IdealCoreNoUpdate */
    o->core_mask = mask;
    if (ideal == -1) { if (!(mask >> (o->ideal_core & 63) & 1)) o->ideal_core = mask ? (int)__builtin_ctzll(mask) : OS_DEFAULT_CORE; }   /* IdealCoreDontCare */
    else o->ideal_core = ideal;
    apply_sched(h, o->core_mask);
}
static void os_GetThreadCoreMask(Ctx *c) {            /* (int *outIdealCore, Bit64 *outMask, const ThreadType*) */
    Obj *o = thread_obj(A2);
    if (A0) wr32(A0, (uint32_t)o->ideal_core);
    if (A1) wr64(A1, o->core_mask);
}
static void os_GetCurrentCoreNumber(Ctx *c) {
    if (console_cores()) {                                /* the core the thread is on now, as the console answers */
        DWORD_PTR here = (DWORD_PTR)1 << GetCurrentProcessorNumber();
        for (int i = 0; i < 3; i++) if (g_cc_core[i] == here) { RET(i); return; }
    }
    RET((int64_t)thread_obj(t_thread)->ideal_core);
}
static void os_AvailableCoreMask(Ctx *c) { RET(7); }
static void nothing(Ctx *c) { (void)c; }
static void ret0(Ctx *c) { RET(0); }

/* thread-local storage slots */
static volatile LONG g_tls_next;
/* (TlsSlot *out, void (*destructor)(uintptr_t value)) -> Result. The destructor of a slot runs when a thread ends
 * with a non-zero value in it; FreeTlsSlot makes the slot available again. */
static void os_AllocateTlsSlot(Ctx *c) {
    (void)g_tls_next;
    for (int i = 0; i < 64; i++)
        if (InterlockedCompareExchange(&g_tls_used[i], 1, 0) == 0) { g_tls_dtor[i] = A1; wr32(A0, (uint32_t)i); RET(0); return; }
    guest_trap("nn::os::AllocateTlsSlot: all 64 slots are in use (the console has 32)", c->x[30] - 4);
}
static void os_FreeTlsSlot(Ctx *c) { uint32_t i = (uint32_t)A0 & 63; g_tls_dtor[i] = 0; InterlockedExchange(&g_tls_used[i], 0); }
static void tls_run_destructors(Ctx *c) {
    for (int i = 0; i < 64; i++) {
        uint64_t v = t_tls[i], fn = g_tls_dtor[i];
        t_tls[i] = 0;
        if (v && fn && g_tls_used[i]) { c->x[0] = v; call_guest(c, fn); }
    }
}
static void os_GetTlsValue(Ctx *c) { RET(t_tls[A0 & 63]); }
static void os_SetTlsValue(Ctx *c) { t_tls[A0 & 63] = A1; }

/* ---------------------------------------------------------------- mutexes */
static void mtx_init(Ctx *c) { (void)obj(A0); }
/* Round 17, MEASUREMENT (SSBU_MUTEXSTAT=1; nothing runs without it): calls of the libc++ / nn::os mutex lock import, the
 * time in the table look-up and in the lock itself, and how many calls found the mutex taken, for the thread that
 * queues the presents (the game's main thread) and for all other threads; a line every 200,000 calls of the main thread. */
unsigned long nvn_front_present_tid(void);                 /* nvn_gl.c */
static int g_mstat = -1;
static volatile LONG64 g_ms_calls[2], g_ms_look[2], g_ms_enter[2], g_ms_cont[2], g_ms_cont_tk[2];
static void mtx_lock_stat(Ctx *c) {
    LARGE_INTEGER t0, t1, t2;
    int k = GetCurrentThreadId() == nvn_front_present_tid() ? 0 : 1, cont;
    QueryPerformanceCounter(&t0);
    Obj *o = obj(A0);
    QueryPerformanceCounter(&t1);
    cont = !TryEnterCriticalSection(&o->cs);
    if (cont) EnterCriticalSection(&o->cs);
    QueryPerformanceCounter(&t2);
    InterlockedAdd64(&g_ms_look[k], t1.QuadPart - t0.QuadPart); InterlockedAdd64(&g_ms_enter[k], t2.QuadPart - t1.QuadPart);
    if (cont) { InterlockedIncrement64(&g_ms_cont[k]); InterlockedAdd64(&g_ms_cont_tk[k], t2.QuadPart - t1.QuadPart); }
    LONG64 n = InterlockedIncrement64(&g_ms_calls[k]);
    if (k == 0 && n % 200000 == 0) {
        static LONG64 last_t, last[2][5];
        LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
        double ns = 1e9 / (double)fq.QuadPart, secs = last_t ? (double)(t2.QuadPart - last_t) / (double)fq.QuadPart : 0;
        for (int i = 0; i < 2; i++) {
            LONG64 v[5] = {g_ms_calls[i], g_ms_look[i], g_ms_enter[i], g_ms_cont[i], g_ms_cont_tk[i]}, d[5];
            for (int q = 0; q < 5; q++) { d[q] = v[q] - last[i][q]; last[i][q] = v[q]; }
            if (secs > 0 && d[0] > 0)
                printf("os_mutexstat: %s: %lld lock calls in %.1f s (%.0f per 1/60 s), table look-up %.0f ns per call, the lock itself %.0f ns per call (%.3f ms per 1/60 s both together), found taken %lld times (%.2f %%), waited %.3f ms per 1/60 s for those, %.1f us each | look-up %s\n",
                       i ? "other threads" : "main thread", (long long)d[0], secs, (double)d[0] / secs / 60.0, (double)d[1] * ns / (double)d[0], (double)d[2] * ns / (double)d[0], (double)(d[1] + d[2]) * ns / 1e6 / secs / 60.0,
                       (long long)d[3], 100.0 * (double)d[3] / (double)d[0], (double)d[4] * ns / 1e6 / secs / 60.0, d[3] ? (double)d[4] * ns / 1e3 / (double)d[3] : 0.0, g_obj_lf ? "without the table lock" : "under the table lock");
        }
        last_t = t2.QuadPart;
        fflush(stdout);
    }
}
/* Which host threads are blocked on which guest mutex right now, for the freeze report (os_mutex_waits_text, called by the watchdog): a thread that finds
 * the mutex taken writes its slot before it sleeps in EnterCriticalSection and clears it after. A freeze on a mutex then says who owns it. */
#define MWAIT_SLOTS 64
static struct { volatile DWORD tid; volatile uint64_t key; volatile LONG64 since_ms; } g_mwait[MWAIT_SLOTS];
static int mwait_enter(uint64_t key) {
    DWORD me = GetCurrentThreadId();
    for (int i = 0; i < MWAIT_SLOTS; i++) if (InterlockedCompareExchange((volatile LONG *)&g_mwait[i].tid, (LONG)me, 0) == 0) { g_mwait[i].key = key; g_mwait[i].since_ms = (LONG64)GetTickCount64(); return i; }
    return -1;
}
static void mwait_leave(int i) { if (i >= 0) { g_mwait[i].key = 0; InterlockedExchange((volatile LONG *)&g_mwait[i].tid, 0); } }
/* How many guest mutexes this host thread holds right now. The audio switch of the rollback tests (SSBU_RB_AUDIO_OFF, hostrt.c rb_audio_off_gate) stops an audio thread at its next SDK call;
 * if it holds a mutex then, whoever needs that mutex waits for ever (found 2026-10-28: the game's thread waiting 20 s for a mutex owned by "nus3::audio update", parked in the gate). The gate
 * asks here and does not stop a thread that holds one. Counted at lock / try-lock, taken off at unlock; never below zero. */
#define HELD_MAX 64
static __declspec(thread) Obj *t_mtx_stack[HELD_MAX]; static __declspec(thread) int t_mtx_held;
int *os_mutex_held_slot(void) { return &t_mtx_held; }
void *os_mutex_stack_slot(void) { return t_mtx_stack; }
/* Rollback: the gate cannot ask a thread that is already blocked inside a wait how many guest mutexes it holds.
 * Its Ctx is registered here with the thread's counter and stack, so the controller can ask the OS who owns each one
 * (a std::condition_variable::wait releases its mutex while it waits: the counter still says held, the owner does not). */
DWORD os_mutex_owner(uint64_t key);
static struct { Ctx *c; int *held; void **stack; DWORD tid; } g_mtx_ctx[256]; static volatile LONG g_mtx_ctx_n;
void os_mutex_ctx_bind(Ctx *c, int *held, void **stack) {
    for (int i = 0; i < 256; i++) {
        Ctx *none = NULL;
        if (__atomic_compare_exchange_n(&g_mtx_ctx[i].c, &none, c, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            g_mtx_ctx[i].held = held; g_mtx_ctx[i].stack = stack; g_mtx_ctx[i].tid = GetCurrentThreadId();
            if (i >= g_mtx_ctx_n) g_mtx_ctx_n = i + 1;
            return;
        }
    }
}
void os_mutex_ctx_unbind(Ctx *c) {
    for (int i = 0; i < g_mtx_ctx_n && i < 256; i++) if (g_mtx_ctx[i].c == c) { __atomic_store_n(&g_mtx_ctx[i].c, NULL, __ATOMIC_RELEASE); return; }
}
int os_mutexes_held_by(Ctx *c) {
    for (int i = 0; i < g_mtx_ctx_n && i < 256; i++) if (g_mtx_ctx[i].c == c) {
        if (!g_mtx_ctx[i].held || !g_mtx_ctx[i].stack) return 0;
        int n = *g_mtx_ctx[i].held; if (n > HELD_MAX) n = HELD_MAX;
        int cnt = 0;
        for (int k = 0; k < n; k++) { Obj *o = ((Obj **)g_mtx_ctx[i].stack)[k]; if (o && os_mutex_owner(o->key) == g_mtx_ctx[i].tid) cnt++; }
        return cnt;
    }
    return 0;
}
int os_mutexes_held_here(void) { return t_mtx_held; }
#ifdef __APPLE__
int os_mutex_counter_of(Ctx *c) {                       /* (macOS, log) the thread's own count of guest mutexes, as its gate reads it */
    for (int i = 0; i < g_mtx_ctx_n && i < 256; i++) if (g_mtx_ctx[i].c == c) return g_mtx_ctx[i].held ? *g_mtx_ctx[i].held : -1;
    return -2;
}
#endif
#ifdef __APPLE__
/* (macOS, 2026-11-28) os_mutex_owner answered 0 for every mutex here, so os_mutexes_held_by said "none" for every thread:
 * the rollback's holds counted a thread that waits with a guest mutex held as stopped, while the gate (rb_park.c, which
 * asks the thread's own counter) lets exactly such a thread run on. It came back from its wait in the middle of a save or
 * a load (the sound thread: saved "at guest code", then every load refused, or dead on the rewound command queue: the
 * owner's first online match with real rollbacks). The owner is kept here: set and cleared by the thread that owns the
 * mutex, while it owns it; a condition variable's wait gives the mutex up for its time (MAC_CVW). */
static void mac_mtx_got(Obj *o) { if (o) { o->mac_depth++; o->mac_owner = GetCurrentThreadId(); } }
static void mac_mtx_gone(Obj *o) { if (o) { if (o->mac_depth > 0) o->mac_depth--; if (!o->mac_depth) o->mac_owner = 0; } }
static BOOL mac_cv_wait(CONDITION_VARIABLE *cv, Obj *m, DWORD ms) {
    DWORD me = GetCurrentThreadId(); int mine = m->mac_owner == me;
    if (mine) m->mac_owner = 0;
    BOOL r = SleepConditionVariableCS(cv, &m->cs, ms);
    if (mine) m->mac_owner = me;
    return r;
}
#define MAC_CVW(cv, m, ms) mac_cv_wait(cv, m, ms)
#else
#define mac_mtx_got(o) ((void)0)
#define mac_mtx_gone(o) ((void)0)
#define MAC_CVW(cv, m, ms) SleepConditionVariableCS(cv, &(m)->cs, ms)
#endif
static void mtx_got(Obj *o) { if (t_mtx_held < HELD_MAX) t_mtx_stack[t_mtx_held] = o; t_mtx_held++; mac_mtx_got(o); }
static void mtx_released(Obj *o) {                      /* the most recent hold of this mutex (unlocks need not come in reverse order) */
    int n = t_mtx_held < HELD_MAX ? t_mtx_held : HELD_MAX;
    for (int i = n - 1; i >= 0; i--) if (t_mtx_stack[i] == o) { for (int k = i; k + 1 < n; k++) t_mtx_stack[k] = t_mtx_stack[k + 1]; break; }
    if (t_mtx_held > 0) t_mtx_held--;
    mac_mtx_gone(o);
}
DWORD os_mutex_owner(uint64_t key);               /* below: Win32 / glibc owner, macOS 0 */
/* The recovery paths must not go through obj(): it takes the object table's lock and creates a record on a miss,
 * which can deadlock the thread that is unwinding (or leave the real mutex held). The Obj is already in the stack. */
static int mtx_owned_here(Obj *o) {
#ifdef _WIN32
    return o && (DWORD)(uintptr_t)o->cs.OwningThread == GetCurrentThreadId();
#elif defined(__APPLE__)
    (void)o; return 0;                            /* a pthread mutex does not show its owner */
#else
    return o && (DWORD)o->cs.__data.__owner == GetCurrentThreadId();
#endif
}
/* nnunwind.c absorb_by_host_stack: a handler's frame is entered without the clean-ups of the frames it skips; the mutexes they held (above `depth`) are let go here, once each. */
void os_release_held_down_to(int depth) {
    while (t_mtx_held > depth && t_mtx_held <= HELD_MAX) { Obj *o = t_mtx_stack[t_mtx_held - 1]; if (mtx_owned_here(o)) LeaveCriticalSection(&o->cs); t_mtx_held--; }
    if (t_mtx_held > HELD_MAX) t_mtx_held = depth < 0 ? 0 : depth;
}
static void mtx_enter(Obj *o) {
    if (TryEnterCriticalSection(&o->cs)) { mtx_got(o); return; }
    int slot = mwait_enter(o->key);
    EnterCriticalSection(&o->cs);
    mwait_leave(slot);
    mtx_got(o);
}
#ifdef _WIN32
int os_mutex_waits_text(char *buf, size_t n) {         /* one line per blocked thread: who waits, for which guest mutex, who owns it, is the owner alive */
    size_t len = 0; int any = 0; buf[0] = 0;
    for (int i = 0; i < MWAIT_SLOTS && len + 300 < n; i++) {
        DWORD tid = g_mwait[i].tid; uint64_t key = g_mwait[i].key; if (!tid || !key) continue;
        Obj *o = obj(key); DWORD owner = (DWORD)(uintptr_t)o->cs.OwningThread; int alive = 0;
        if (owner) { HANDLE h = OpenThread(SYNCHRONIZE, FALSE, owner); if (h) { alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT; CloseHandle(h); } }
        len += (size_t)snprintf(buf + len, n - len, "  mutex wait: host thread %lu has waited %.1f s for guest mutex %llx; owner host thread %lu (%s), lock count %ld, recursion %ld\n",
                                (unsigned long)tid, (double)((LONG64)GetTickCount64() - g_mwait[i].since_ms) / 1000.0, (unsigned long long)key, (unsigned long)owner,
                                !owner ? "nobody" : alive ? "alive" : "NO LONGER EXISTS", (long)o->cs.LockCount, (long)o->cs.RecursionCount);
        any = 1;
    }
    return any;
}
#else
int os_mutex_waits_text(char *buf, size_t n) { (void)n; buf[0] = 0; return 0; }
#endif
static void mtx_lock(Ctx *c) {
    if (g_mstat < 0) g_mstat = getenv("SSBU_MUTEXSTAT") != NULL;
    if (g_mstat) { mtx_lock_stat(c); return; }
    mtx_enter(obj(A0));
}
static void mtx_unlock(Ctx *c) { Obj *o = obj(A0); LeaveCriticalSection(&o->cs); mtx_released(o); }
static void mtx_trylock(Ctx *c) { Obj *o = obj(A0); int ok = TryEnterCriticalSection(&o->cs) ? 1 : 0; if (ok) mtx_got(o); RET(ok); }
/* hitch.c (SSBU_HITCH): host thread id that owns the guest mutex `key` now, 0 = nobody. Diagnostics only. */
#ifdef _WIN32
DWORD os_mutex_owner(uint64_t key) { return key ? (DWORD)(uintptr_t)obj(key)->cs.OwningThread : 0; }
#elif defined(__APPLE__)
DWORD os_mutex_owner(uint64_t key) { return key ? obj(key)->mac_owner : 0; }     /* macOS: a pthread mutex does not show its owner: kept by mac_mtx_got / mac_mtx_gone */
#else
DWORD os_mutex_owner(uint64_t key) { return key ? (DWORD)obj(key)->cs.__data.__owner : 0; }     /* glibc: the owner's tid */
#endif
static void pmtx_lock(Ctx *c) { mtx_enter(obj(A0)); RET(0); }
static void pmtx_unlock(Ctx *c) { Obj *o = obj(A0); LeaveCriticalSection(&o->cs); mtx_released(o); RET(0); }
static void pmtx_trylock(Ctx *c) { Obj *o = obj(A0); int ok = TryEnterCriticalSection(&o->cs) ? 1 : 0; if (ok) mtx_got(o); RET(ok ? 0 : 16); }   /* EBUSY */

/* ---------------------------------------------------------------- events (Event, LightEvent, SystemEvent) */
/* nn::os::EventClearMode: 0 = ManualClear, 1 = AutoClear */
static void ev_init(Ctx *c) { obj_reset(A0); Obj *o = obj(A0); o->signaled = (int)(A1 & 1); o->autoclear = A2 == 1; }
static void ev_signal(Ctx *c) {
    L1O("event SIGNAL", A0);
    Obj *o = obj(A0);
    EnterCriticalSection(&o->cs);
    o->signaled = 1;
    WakeAllConditionVariable(&o->cv);
    LeaveCriticalSection(&o->cs);
}
/* Host-side access to guest events (used for the display's vsync event). */
void os_init_event(uint64_t key, int autoclear) { obj_reset(key); Obj *o = obj(key); o->signaled = 0; o->autoclear = autoclear; }
void os_signal_event(uint64_t key) {
    Obj *o = obj(key);
    EnterCriticalSection(&o->cs);
    o->signaled = 1;
    WakeAllConditionVariable(&o->cv);
    LeaveCriticalSection(&o->cs);
}
static void ev_clear(Ctx *c) { Obj *o = obj(A0); EnterCriticalSection(&o->cs); o->signaled = 0; LeaveCriticalSection(&o->cs); }
static int ev_wait_ms(Obj *o, DWORD ms) {
    int ok = 1;
    EnterCriticalSection(&o->cs);
    while (!o->signaled) {
        if (!SleepConditionVariableCS(&o->cv, &o->cs, ms)) { ok = o->signaled; break; }
    }
    if (ok && o->autoclear) o->signaled = 0;
    LeaveCriticalSection(&o->cs);
    return ok;
}
static void ev_wait(Ctx *c) { L1O("event wait >", A0); ev_wait_ms(obj(A0), INFINITE); L1O("event wait <", A0); }
static void ev_trywait(Ctx *c) { RET(ev_wait_ms(obj(A0), 0)); }
static void ev_timedwait(Ctx *c) { uint64_t k_ = A0; L1O("event timedwait >", k_); RET(ev_wait_ms(obj(A0), ns_to_ms((int64_t)A1))); L1O("event timedwait <", k_); }

/* ---------------------------------------------------------------- condition variables */
static void cv_wait(Ctx *c) { uint64_t k_ = A0; L1O("cv wait >", k_); MAC_CVW(&obj(A0)->cv, obj(A1), INFINITE); L1O("cv wait <", k_); }
static void cv_timedwait(Ctx *c) {                    /* returns ConditionVariableStatus: 0 timeout, 1 signalled */
    RET(MAC_CVW(&obj(A0)->cv, obj(A1), ns_to_ms((int64_t)A2)) ? 1 : 0);
}
static void cv_signal(Ctx *c) { L1O("cv SIGNAL", A0); WakeConditionVariable(&obj(A0)->cv); }
static void cv_broadcast(Ctx *c) { L1O("cv BROADCAST", A0); WakeAllConditionVariable(&obj(A0)->cv); }
/* std::condition_variable: the argument is a unique_lock<mutex> whose first word is the mutex pointer */
static void std_cv_wait(Ctx *c) { uint64_t k_ = A0; L1O("std cv wait >", k_); MAC_CVW(&obj(A0)->cv, obj(rd64(A1)), INFINITE); L1O("std cv wait <", k_); }
static void std_cv_timedwait(Ctx *c) {                /* deadline: system_clock nanoseconds since 1970 */
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    int64_t now = (int64_t)(((((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime) - 116444736000000000ULL) * 100);
    MAC_CVW(&obj(A0)->cv, obj(rd64(A1)), ns_to_ms((int64_t)A2 - now));
}

/* ---------------------------------------------------------------- semaphores */
static void sem_init(Ctx *c) { obj_reset(A0); Obj *o = obj(A0); o->count = (int)A1; o->max = (int)A2; }
static void sem_acquire(Ctx *c) {
    L1O("semaphore acquire", A0);
    Obj *o = obj(A0);
    EnterCriticalSection(&o->cs);
    while (o->count <= 0) SleepConditionVariableCS(&o->cv, &o->cs, INFINITE);
    o->count--;
    LeaveCriticalSection(&o->cs);
}
static void sem_release(Ctx *c) {
    L1O("semaphore RELEASE", A0);
    Obj *o = obj(A0);
    EnterCriticalSection(&o->cs);
    if (o->count < o->max) o->count++;               /* nn::os semaphores saturate at their maximum */
    WakeConditionVariable(&o->cv);
    LeaveCriticalSection(&o->cs);
}

/* ---------------------------------------------------------------- message queues (of 64-bit values) */
static void mq_init(Ctx *c) {                         /* (queue, buffer, count): host-side storage is used */
    obj_reset(A0);
    Obj *o = obj(A0);
    free(o->buf);
    o->cap = A2 ? A2 : 1;
    o->buf = calloc((size_t)o->cap, 8);
}
static int mq_put(Obj *o, uint64_t v, int front, DWORD ms) {
    int ok = 1;
    EnterCriticalSection(&o->cs);
    while (o->len == o->cap) {
        if (!SleepConditionVariableCS(&o->cv, &o->cs, ms)) { ok = o->len < o->cap; break; }
    }
    if (ok) {
        if (front) { o->head = (o->head + o->cap - 1) % o->cap; o->buf[o->head] = v; }
        else o->buf[(o->head + o->len) % o->cap] = v;
        o->len++;
        WakeAllConditionVariable(&o->cv);
    }
    LeaveCriticalSection(&o->cs);
    return ok;
}
static int mq_get(Obj *o, uint64_t out, DWORD ms) {
    int ok = 1;
    EnterCriticalSection(&o->cs);
    while (o->len == 0) {
        if (!SleepConditionVariableCS(&o->cv, &o->cs, ms)) { ok = o->len > 0; break; }
    }
    if (ok) {
        wr64(out, o->buf[o->head]);
        o->head = (o->head + 1) % o->cap;
        o->len--;
        WakeAllConditionVariable(&o->cv);
    }
    LeaveCriticalSection(&o->cs);
    return ok;
}
static void mq_send(Ctx *c) { L1O("queue SEND", A0); mq_put(obj(A0), A1, 0, INFINITE); }
static void mq_trysend(Ctx *c) { RET(mq_put(obj(A0), A1, 0, 0)); }
static void mq_jam(Ctx *c) { mq_put(obj(A0), A1, 1, INFINITE); }
static void mq_tryjam(Ctx *c) { RET(mq_put(obj(A0), A1, 1, 0)); }
static void mq_receive(Ctx *c) { uint64_t k_ = A1; L1O("queue receive >", k_); mq_get(obj(A1), A0, INFINITE); L1O("queue receive <", k_); }
static void mq_tryreceive(Ctx *c) { RET(mq_get(obj(A1), A0, 0)); }
static void mq_timedreceive(Ctx *c) { RET(mq_get(obj(A1), A0, ns_to_ms((int64_t)A2))); }

/* ---------------------------------------------------------------- multi-wait (polling implementation) */
static void mw_init(Ctx *c) { obj_reset(A0); }
static void mw_holder_init(Ctx *c) { Obj *h = obj(A0); h->target = A1; h->user = 0; }
static void mw_link(Ctx *c) { Obj *m = obj(A0); if (m->holder_count < 64) m->holders[m->holder_count++] = obj(A1); }
static void mw_unlink(Ctx *c) {
    Obj *h = obj(A0);
    AcquireSRWLockExclusive(&g_table_lock);
    for (int b = 0; b < BUCKETS; b++)
        for (Obj *m = g_table[b]; m; m = m->next)
            for (int i = 0; i < m->holder_count; i++)
                if (m->holders[i] == h) { m->holders[i] = m->holders[--m->holder_count]; i--; }
    ReleaseSRWLockExclusive(&g_table_lock);
}
static void mw_set_user(Ctx *c) { obj(A0)->user = A1; }
static void mw_get_user(Ctx *c) { RET(obj(A0)->user); }
static uint64_t mw_poll(Obj *m) {
    for (int i = 0; i < m->holder_count; i++) {
        Obj *t = obj(m->holders[i]->target);
        if (t->signaled || t->finished) return m->holders[i]->key;
    }
    return 0;
}
static void mw_waitany(Ctx *c) { Obj *m = obj(A0); uint64_t r; while (!(r = mw_poll(m))) Sleep(1); RET(r); }
static void mw_trywaitany(Ctx *c) { RET(mw_poll(obj(A0))); }

/* ---------------------------------------------------------------- fibers */
void (*g_r1_fiber_born)(void *fiber);                 /* r1_state.c (R3 hs13): a new host fiber's stack is left out of the guest windows' state */
static int fib_bad_target(uint64_t next, uint64_t from);
/* rollback/debug/call_trace.c (job trace): the guest fiber this host thread runs now, and how many times a fiber has switched away so far */
uint64_t os_fiber_cur_key(void) { return fiber_cur(); }
static Obj *obj_peek(uint64_t key);
int os_fiber_stack(uint64_t key, uint64_t *lo, uint64_t *hi) { if (!key) return 0; Obj *o = obj_peek(key); if (!o || !o->stack_size) return 0; *lo = o->stack; *hi = o->stack + o->stack_size; return 1; }   /* the fiber's guest stack */
long os_fiber_switch_outs(uint64_t key) { return key ? obj(key)->switch_outs : 0; }
static void CALLBACK fiber_main(void *arg) {
    Obj *o = arg;
    Ctx *c = new_ctx(o->stack + o->stack_size);
    o->fctx = c;
    VirtualFree((void *)(uintptr_t)c->tpidr, 0, MEM_RELEASE);   /* a fiber has no thread block of its own: it uses the one of the thread running it */
    for (;;) {
        c->tpidr = o->tp;
        c->x[0] = o->arg;
        hitch_cur_ctx(c);
#ifdef __APPLE__
        { void rb_park_fiber_entry(void); rb_park_fiber_entry(); }      /* (rollback: not into a job while the ring copies memory, rb_park.c) */
#endif
        call_guest(c, o->fn);                         /* returns the fiber to switch to next, or null */
        uint64_t next = c->x[0];
        if (fib_bad_target(next, o->fn)) next = 0;          /* (the fiber's function returned a fiber that does not exist: back to the thread's own context) */
        if (next) obj(next)->tp = c->tpidr;
        fiber_set_cur(next);
        if (g_r1_keep_fibers) { o->run_tid = 0; if (g_r1_fls_idx != 0xFFFFFFFF) { o->fls = FlsGetValue(g_r1_fls_idx); o->fls_fiber = GetCurrentFiber(); } if (next) obj(next)->run_tid = GetCurrentThreadId(); }
        SwitchToFiber(next ? obj(next)->fiber : thread_fiber());
    }
}
/* (2026-10-30) THE MEMORY THAT GREW WITH EVERY ONLINE MATCH (5-7 GB a match, 30 GB after three: two PCs, the per-match
 * memory report of rollback_controller.c: ~5000 new allocations of ~1 MB each per match). With rollback on
 * (g_r1_keep_fibers) a host fiber the game is done with is kept, because a ring load may bring its guest fiber back; but
 * nothing ever freed one, and the game initialises the same FiberType objects again thousands of times a match, each time
 * with a new host fiber (1 MB committed) over the kept one. Now such a host fiber goes to the graveyard (an Obj's own
 * finalized one is marked fib_dead) and os_r1_fibers_reap deletes those that no Obj, no running thread and no state the
 * ring still holds uses any more. */
static SRWLOCK g_fib_lock = SRWLOCK_INIT;              /* fib_init / fib_finalize against os_r1_fibers_reap */
static void **g_fib_grave; static size_t g_fib_ngrave, g_fib_cgrave;
static void fib_grave_add(void *f) {                   /* g_fib_lock held */
    if (!f) return;
    if (g_fib_ngrave == g_fib_cgrave) { size_t nc = g_fib_cgrave ? g_fib_cgrave * 2 : 4096; void **n = realloc(g_fib_grave, nc * sizeof *n); if (!n) return; g_fib_grave = n; g_fib_cgrave = nc; }
    g_fib_grave[g_fib_ngrave++] = f;
}
static void fib_delete_list(void **v) {               /* v[0] = count, v[1..]: host fibers; v freed */
    for (size_t i = 1; i <= (size_t)(uintptr_t)v[0]; i++) DeleteFiber(v[i]);
    free(v);
}
#ifdef _WIN32
static VOID CALLBACK fib_delete_batch(PTP_CALLBACK_INSTANCE inst, PVOID arg) { (void)inst; fib_delete_list(arg); }      /* off the main thread: a DeleteFiber frees 256 MB of address space */
#endif
static int ptr_cmp(const void *a, const void *b) { uintptr_t x = *(const uintptr_t *)a, y = *(const uintptr_t *)b; return x < y ? -1 : x > y; }
/* Deletes the kept host fibers nothing can use any more; in_use(fiber) says whether a state the ring holds names it (NULL:
 * none can, the ring is empty). From the main thread at a safe point; if a guest thread is inside fib_init / fib_finalize
 * right now, nothing is done this time. Returns how many were deleted. */
int os_r1_fibers_reap(int (*in_use)(void *fiber)) {
    if (!TryAcquireSRWLockExclusive(&g_fib_lock)) return 0;
    size_t nlive = 0, clive = 256, ndel = 0, cdel = 256, ndead = 0;
    uintptr_t *live = malloc(clive * sizeof *live);
    void **del = malloc((cdel + 1) * sizeof *del);
    if (!live || !del) { free(live); free(del); ReleaseSRWLockExclusive(&g_fib_lock); return 0; }
    void *me = GetCurrentFiber();
    for (int h = 0; h < BUCKETS; h++)                  /* the host fibers of the fibers the game still has */
        for (Obj *o = g_table[h]; o; o = o->next) {
            if (!o->fiber || o->fib_dead) continue;
            if (nlive == clive) { uintptr_t *n = realloc(live, (clive *= 2) * sizeof *live); if (!n) { free(live); free(del); ReleaseSRWLockExclusive(&g_fib_lock); return 0; } live = n; }
            live[nlive++] = (uintptr_t)o->fiber;
        }
    qsort(live, nlive, sizeof *live, ptr_cmp);
    for (int h = 0; h < BUCKETS; h++)                  /* the finalized ones nothing uses */
        for (Obj *o = g_table[h]; o; o = o->next) {
            if (!o->fiber || !o->fib_dead || o->run_tid || o->fiber == me) continue;
            uintptr_t k = (uintptr_t)o->fiber;
            if (bsearch(&k, live, nlive, sizeof *live, ptr_cmp) || (in_use && in_use(o->fiber))) continue;
            int dup = 0; for (size_t j = 1; j <= ndel && !dup; j++) dup = del[j] == o->fiber;      /* (two finalized objects, one host fiber: rare, few) */
            if (dup) { o->fiber = NULL; o->fctx = NULL; o->fib_dead = 0; continue; }
            if (ndel == cdel) { void **n = realloc(del, ((cdel *= 2) + 1) * sizeof *del); if (!n) continue; del = n; }
            del[++ndel] = o->fiber; o->fiber = NULL; o->fctx = NULL; o->fib_dead = 0; ndead++;
        }
    qsort(del + 1, ndead, sizeof *del, ptr_cmp);       /* (the finalized ones, to find them in the graveyard too) */
    qsort(g_fib_grave, g_fib_ngrave, sizeof *g_fib_grave, ptr_cmp);
    size_t keep = 0;
    for (size_t i = 0; i < g_fib_ngrave; i++) {
        void *f = g_fib_grave[i];
        uintptr_t k = (uintptr_t)f;
        if (i && g_fib_grave[i - 1] == f) continue;     /* (the same host fiber noted twice: a ring load put it back, replaced again) */
        if (bsearch(&k, live, nlive, sizeof *live, ptr_cmp)) continue;         /* an Obj has it again (a ring load put it back): the Obj's */
        if (ndead && bsearch(&k, del + 1, ndead, sizeof *del, ptr_cmp)) continue;   /* deleted above as a finalized Obj's */
        if (f == me || (in_use && in_use(f))) { g_fib_grave[keep++] = f; continue; }
        if (ndel == cdel) { void **n = realloc(del, ((cdel *= 2) + 1) * sizeof *del); if (!n) { g_fib_grave[keep++] = f; continue; } del = n; }
        del[++ndel] = f;
    }
    g_fib_ngrave = keep;
    if (ndel) InterlockedIncrement(&g_fib_gen);
    ReleaseSRWLockExclusive(&g_fib_lock);
    free(live);
    del[0] = (void *)(uintptr_t)ndel;
    if (!ndel) free(del);
#ifdef _WIN32
    else if (!TrySubmitThreadpoolCallback(fib_delete_batch, del, NULL)) fib_delete_list(del);
#else
    else fib_delete_list(del);
#endif
    static long long total; total += (long long)ndel;
    if (ndel) printf("nn::os: %zu kept host fibers deleted (%zu finalized, %zu replaced; %lld in all, %zu still kept)\n", ndel, ndead, ndel - ndead, total, keep);
    return (int)ndel;
}
static void fib_init(Ctx *c) {                        /* (FiberType*, fn, arg, stack, stackSize, flags) */
    Obj *o = obj(A0);
    AcquireSRWLockExclusive(&g_fib_lock);
    if (g_r1_keep_fibers) fib_grave_add(o->fiber);    /* (a kept host fiber this one replaces) */
    o->fn = A1; o->arg = A2; o->stack = A3; o->stack_size = A4;
    o->fiber = CreateFiberEx(1 << 20, (SIZE_T)256 << 20, 0, fiber_main, o);
    o->fib_dead = 0;
    ReleaseSRWLockExclusive(&g_fib_lock);
    InterlockedIncrement(&g_fib_gen);
    if (g_r1_fiber_born) g_r1_fiber_born(o->fiber);
    if (g_r1_keep_fibers) { o->fctx = NULL; o->fls = NULL; o->fls_fiber = NULL; o->run_tid = 0; }      /* (R2) a new host fiber: no context, no block yet */
    RET(0);
}
/* A switch to a fiber that was never set up (no host fiber: a garbage FiberType* from a state that went wrong) would call Windows' SwitchToFiber(NULL) and end the process inside
 * KERNELBASE (seen twice in real online matches, 2026-10-28, right after the rollback's safety net had delivered a throw). The switch is refused instead: the guest's call returns, the fiber
 * stays where it is, and the pass is marked tainted so the snapshot ring reloads the last healthy state at its safe point (rollback/controller/fault_recovery.c). */
static int fib_bad_target(uint64_t next, uint64_t from) {
    if (!next || obj(next)->fiber) return 0;
    static volatile LONG said; if (InterlockedIncrement(&said) <= 20) printf("nn::os: SwitchToFiber to %llx, which is not a fiber (never set up): refused (called from %llx)\n", (unsigned long long)next, (unsigned long long)from);
#ifdef _WIN32
    { void rb_fault_note_external(const char *what, uint64_t where_, uint64_t addr); rb_fault_note_external("switch to a fiber that does not exist", from, next); }
#endif
    return 1;
}
static void fib_switch(Ctx *c) {
    if (fib_bad_target(A0, c->x[30] - 4)) return;
    void *own = thread_fiber();
    uint64_t next = A0, self = fiber_cur();
    if (self) InterlockedIncrement(&obj(self)->switch_outs);
    DWORD tid = GetCurrentThreadId();
    if (next) obj(next)->tp = c->tpidr;               /* the thread block (errno, ...) belongs to the host thread, not to the fiber */
    fiber_set_cur(next);
    if (g_r1_keep_fibers) { if (self) { obj(self)->run_tid = 0; if (g_r1_fls_idx != 0xFFFFFFFF) { obj(self)->fls = FlsGetValue(g_r1_fls_idx); obj(self)->fls_fiber = GetCurrentFiber(); } } if (next) obj(next)->run_tid = GetCurrentThreadId(); }
    SwitchToFiber(next ? obj(next)->fiber : own);
    if (!self && GetCurrentThreadId() != tid) {        /* a thread's own context must come back on its own thread (see fiber_cur) */
        static volatile LONG said;
        if (!InterlockedExchange(&said, 1)) { printf("nn::os: BUG: a thread's own context resumed on another host thread (%lu, left on %lu)\n", (unsigned long)GetCurrentThreadId(), (unsigned long)tid); fflush(stdout); }
    }
    if (self) c->tpidr = obj(self)->tp;               /* resumed, possibly by another thread */
    hitch_cur_ctx(c);
}
/* R1: a fiber object's host-side fields (fiber, context, entry, argument, stack, size): read at the save, written back at the restore */
/* R1: look-up without the table lock (R1 holds threads that may be inside obj(); records are never removed) */
static Obj *obj_peek(uint64_t key) {
    unsigned h = (unsigned)((key >> 3) * 2654435761u) & (BUCKETS - 1);
    Obj *f = *(Obj *volatile *)&g_table[h];
    while (f && f->key != key) f = f->next;
    return f;
}
#ifdef __APPLE__
/* (macOS: the record's mark, or the thread whose slot names this fiber, see mac_curfib_set: the load's "is it running
 * now" must not say no for a fiber a worker is inside, or its host side is reset / its stack copied back under it) */
DWORD os_r1_fiber_tid(uint64_t key) {
    Obj *o = obj_peek(key); DWORD t = o ? o->run_tid : 0;
    if (t || !key) return t;
    LONG n = g_mac_curfib_n; if (n > 256) n = 256;
    for (LONG i = 0; i < n; i++) if (g_mac_curfib[i] == key) return g_mac_curfib_tid[i];
    return 0;
}
#else
DWORD os_r1_fiber_tid(uint64_t key) { Obj *o = obj_peek(key); return o ? o->run_tid : 0; }
#endif
#ifdef __APPLE__
void os_mac_fibers_current(void (*cb)(uint64_t key, Ctx *c)) {
    LONG n = g_mac_curfib_n; if (n > 256) n = 256;
    for (LONG i = 0; i < n; i++) { uint64_t f = g_mac_curfib[i]; if (!f) continue; Obj *o = obj_peek(f); cb(f, o ? o->fctx : NULL); }
}
Ctx *os_fiber_ctx_of(uint64_t key) { Obj *o = obj_peek(key); return o ? o->fctx : NULL; }      /* (macOS, log) */
#endif
long long g_r1_fls_stale;                              /* (R2) notes of a block that belong to another host fiber than the Obj's now */
void *os_r1_fiber_fls(uint64_t key) { Obj *o = obj_peek(key); if (!o) return NULL; if (o->fls && o->fls_fiber != o->fiber) { g_r1_fls_stale++; return NULL; } return o->fls; }
void os_r1_fiber_put_fls(uint64_t key, void *fiber, void *fls) { Obj *o = obj_peek(key); if (o) { o->fls = fls; o->fls_fiber = fls ? fiber : NULL; } }      /* (R2) ring load: the note goes back with the host fiber */
void os_r1_fiber_get(uint64_t key, uint64_t v[6]) { Obj *o = obj_peek(key); if (!o) return; v[0] = (uint64_t)(uintptr_t)o->fiber; v[1] = (uint64_t)(uintptr_t)o->fctx; v[2] = o->fn; v[3] = o->arg; v[4] = o->stack; v[5] = o->stack_size; }
static void fib_replaced(Obj *o, void *now) {          /* a ring load gives the Obj another host fiber: the one it had goes to the graveyard
                                                        * (main thread, guest threads held at their waits: never inside fib_init; a busy lock: left kept) */
    if (o->fiber && o->fiber != now && g_r1_keep_fibers && TryAcquireSRWLockExclusive(&g_fib_lock)) { fib_grave_add(o->fiber); ReleaseSRWLockExclusive(&g_fib_lock); }
    o->fib_dead = 0;                                   /* (alive again in the loaded state) */
}
void os_r1_fiber_put(uint64_t key, const uint64_t v[6]) { Obj *o = obj_peek(key); if (!o) return; fib_replaced(o, (void *)(uintptr_t)v[0]); o->fiber = (void *)(uintptr_t)v[0]; o->fctx = (Ctx *)(uintptr_t)v[1]; o->fn = v[2]; o->arg = v[3]; o->stack = v[4]; o->stack_size = v[5]; InterlockedIncrement(&g_fib_gen); }
/* R1 restore: give a guest fiber back the host fiber it had at the save (kept alive by g_r1_keep_fibers), or a fresh one */
void os_r1_fiber_set(uint64_t key, void *fiber, Ctx *fctx, int fresh) {
    Obj *o = obj_peek(key); if (!o) return;
    if (fresh) { fib_replaced(o, NULL); o->fiber = CreateFiberEx(1 << 20, (SIZE_T)256 << 20, 0, fiber_main, o); o->fctx = NULL; if (g_r1_fiber_born) g_r1_fiber_born(o->fiber); }
    else { fib_replaced(o, fiber); o->fiber = fiber; o->fctx = fctx; }
    InterlockedIncrement(&g_fib_gen);
}
static void fib_current(Ctx *c) { RET(fiber_cur()); }
int g_r1_keep_fibers;                                  /* R1 (r1_state.c, SSBU_R1 only): a finalized fiber's host fiber is kept, so a
                                                        * restore that brings the guest fiber back finds it (resumed, it starts over) */
static void fib_finalize(Ctx *c) {
    Obj *o = obj(A0);
    AcquireSRWLockExclusive(&g_fib_lock);
    if (o->fiber && !g_r1_keep_fibers) { DeleteFiber(o->fiber); o->fiber = NULL; InterlockedIncrement(&g_fib_gen); }
    else if (o->fiber) o->fib_dead = 1;               /* kept for a ring load; os_r1_fibers_reap deletes it once nothing can use it */
    ReleaseSRWLockExclusive(&g_fib_lock);
}

/* ---------------------------------------------------------------- reader/writer locks (nn::os::ReaderWriterLockType)
 * The plugins (smashline, stage_alts) only acquire / release / finalize: their locks are statically initialised (all zero
 * = free), so the object is found by address like every other one here. nn::os semantics: the write lock is recursive for
 * its owner, and the owner may also take read locks while it holds the write lock. A reader only waits while ANOTHER
 * thread holds the write lock (a waiting writer does not stop new readers: a thread that re-enters a read lock while a
 * writer waits cannot deadlock). */
static void rw_init(Ctx *c) { obj_reset(A0); }
static int rw_try_read(Obj *o, DWORD self) {
    if (o->rw_owner == self) { o->rw_wreads++; return 1; }
    if (o->rw_owner) return 0;
    o->rw_readers++;
    return 1;
}
static int rw_try_write(Obj *o, DWORD self) {
    if (o->rw_owner == self) { o->rw_wcount++; return 1; }
    if (o->rw_owner || o->rw_readers) return 0;
    o->rw_owner = self; o->rw_wcount = 1;
    return 1;
}
static void rw_acquire_read(Ctx *c) {
    Obj *o = obj(A0);
    DWORD self = GetCurrentThreadId();
    EnterCriticalSection(&o->cs);
    while (!rw_try_read(o, self)) SleepConditionVariableCS(&o->cv, &o->cs, INFINITE);
    LeaveCriticalSection(&o->cs);
}
static void rw_acquire_write(Ctx *c) {
    Obj *o = obj(A0);
    DWORD self = GetCurrentThreadId();
    EnterCriticalSection(&o->cs);
    while (!rw_try_write(o, self)) SleepConditionVariableCS(&o->cv, &o->cs, INFINITE);
    LeaveCriticalSection(&o->cs);
}
static void rw_tryacquire_read(Ctx *c) { Obj *o = obj(A0); EnterCriticalSection(&o->cs); int ok = rw_try_read(o, GetCurrentThreadId()); LeaveCriticalSection(&o->cs); RET(ok); }
static void rw_tryacquire_write(Ctx *c) { Obj *o = obj(A0); EnterCriticalSection(&o->cs); int ok = rw_try_write(o, GetCurrentThreadId()); LeaveCriticalSection(&o->cs); RET(ok); }
static void rw_release_read(Ctx *c) {
    Obj *o = obj(A0);
    EnterCriticalSection(&o->cs);
    if (o->rw_owner == GetCurrentThreadId() && o->rw_wreads > 0) o->rw_wreads--;
    else if (o->rw_readers > 0 && --o->rw_readers == 0) WakeAllConditionVariable(&o->cv);
    LeaveCriticalSection(&o->cs);
}
static void rw_release_write(Ctx *c) {
    Obj *o = obj(A0);
    EnterCriticalSection(&o->cs);
    if (o->rw_owner == GetCurrentThreadId() && --o->rw_wcount <= 0) { o->rw_owner = 0; o->rw_wcount = 0; o->rw_readers += o->rw_wreads; o->rw_wreads = 0; WakeAllConditionVariable(&o->cv); }
    LeaveCriticalSection(&o->cs);
}
static void rw_is_read_held(Ctx *c) { Obj *o = obj(A0); RET(o->rw_readers > 0 || o->rw_wreads > 0); }
static void rw_is_write_held_by_me(Ctx *c) { RET(obj(A0)->rw_owner == GetCurrentThreadId()); }
/* nn::os::CreateSystemEvent(SystemEventType *, EventClearMode, bool interProcess) -> Result: a fresh, unsignalled event */
static void sev_create(Ctx *c) { obj_reset(A0); Obj *o = obj(A0); o->signaled = 0; o->autoclear = A1 == 1; RET(0); }

/* ---------------------------------------------------------------- POSIX threads (the Skyline plugins' Rust std)
 * nnSdk's musl implements pthreads on nn::os; the plugins (has-elf-tls false) reach it for every std::thread, Mutex,
 * Condvar and thread_local. Errno values are musl's (Linux numbering): ESRCH 3, EAGAIN 11, ENOMEM 12, EBUSY 16, EINVAL 22,
 * EDEADLK 35, ETIMEDOUT 110.
 * pthread_t is the address of the thread's nn::os ThreadType: for pthread_create a zeroed block made here (nn::os::
 * GetCurrentThread on the new thread returns it, ChangeThreadPriority / SetThreadName work on it), for every other thread
 * the ThreadType it already has. Each new thread runs on its own guest stack (attr size, at least 256 KB, default 1 MB)
 * with its own thread block (ThreadType pointer at +0x1f8). */
#define P_ESRCH 3
#define P_EAGAIN 11
#define P_ENOMEM 12
#define P_EINVAL 22
#define P_EDEADLK 35
#define P_ETIMEDOUT 110
static __declspec(thread) int t_errno;
static void musl_errno_location(Ctx *c) { RET(&t_errno); }      /* __nnmusl_ErrnoLocation: errno of the calling thread */

/* thread-specific data: keys 1..PKEY_MAX-1 (0 is never handed out: Rust's StaticKey takes 0 for "not created yet").
 * Values live per host thread; a generation per key makes the values of a deleted key read as null once it is reused,
 * as musl's pthread_key_delete clears them in every thread. Destructors run at thread exit, up to 4 rounds. */
#define PKEY_MAX 1024
static uint64_t g_pkey_dtor[PKEY_MAX];
static volatile LONG g_pkey_used[PKEY_MAX];
static volatile LONG g_pkey_gen[PKEY_MAX];
typedef struct { uint64_t value[PKEY_MAX]; LONG gen[PKEY_MAX]; } PkeyValues;
static __declspec(thread) PkeyValues *t_pkey;
static void pt_key_create(Ctx *c) {                   /* (pthread_key_t *key, void (*destructor)(void *)) */
    for (int i = 1; i < PKEY_MAX; i++)
        if (InterlockedCompareExchange(&g_pkey_used[i], 1, 0) == 0) {
            g_pkey_dtor[i] = A1;
            InterlockedIncrement(&g_pkey_gen[i]);
            wr32(A0, (uint32_t)i);
            RET(0);
            return;
        }
    RET(P_EAGAIN);
}
static void pt_key_delete(Ctx *c) {
    uint32_t k = (uint32_t)A0;
    if (k == 0 || k >= PKEY_MAX || !g_pkey_used[k]) { RET(P_EINVAL); return; }
    g_pkey_dtor[k] = 0;
    InterlockedIncrement(&g_pkey_gen[k]);
    InterlockedExchange(&g_pkey_used[k], 0);
    RET(0);
}
static void pt_getspecific(Ctx *c) {
    uint32_t k = (uint32_t)A0;
    RET(k < PKEY_MAX && t_pkey && t_pkey->gen[k] == g_pkey_gen[k] ? t_pkey->value[k] : 0);
}
static void pt_setspecific(Ctx *c) {
    uint32_t k = (uint32_t)A0;
    if (k == 0 || k >= PKEY_MAX || !g_pkey_used[k]) { RET(P_EINVAL); return; }
    if (!t_pkey && !(t_pkey = calloc(1, sizeof *t_pkey))) { RET(P_ENOMEM); return; }
    t_pkey->value[k] = A1;
    t_pkey->gen[k] = g_pkey_gen[k];
    RET(0);
}
static void pkey_run_destructors(Ctx *c) {
    if (!t_pkey) return;
    for (int round = 0; round < 4; round++) {
        int any = 0;
        for (int k = 1; k < PKEY_MAX; k++) {
            uint64_t v = t_pkey->value[k], fn = g_pkey_dtor[k];
            if (!v || t_pkey->gen[k] != g_pkey_gen[k]) continue;
            t_pkey->value[k] = 0;
            if (fn && g_pkey_used[k]) { c->x[0] = v; call_guest(c, fn); any = 1; }
        }
        if (!any) break;
    }
    free(t_pkey);
    t_pkey = NULL;
}

/* attributes: only the stack size is used, kept host-side by the attribute's address */
static void pt_attr_init(Ctx *c) { obj(A0)->stack_size = 0; RET(0); }
static void pt_attr_setstacksize(Ctx *c) { obj(A0)->stack_size = A1; RET(0); }
static void pt_attr_getstacksize(Ctx *c) { Obj *o = obj(A0); wr64(A1, o->stack_size ? o->stack_size : 1u << 20); RET(0); }

static void pthread_release(Obj *o) {                 /* after the thread ended and was joined or detached */
    if (o->stack) { VirtualFree((void *)(uintptr_t)o->stack, 0, MEM_RELEASE); o->stack = 0; }
    if (o->thread) { CloseHandle(o->thread); o->thread = NULL; }
}
static DWORD WINAPI pthread_main(LPVOID arg) {
    Obj *o = arg;
    t_thread = o->key;
    Ctx *c = new_ctx(o->stack + o->stack_size);
#if defined(__linux__) || defined(__APPLE__)
    rb_park_bind(c);
#endif
    os_mutex_ctx_bind(c, os_mutex_held_slot(), os_mutex_stack_slot());
    wr64(c->tpidr + 0x1f8, o->key);                   /* the ThreadType pointer, as for nn::os threads */
#if defined(__linux__) || defined(__APPLE__)
    LONG slot = thread_slot_claim(o, c);
#else
    LONG slot = InterlockedIncrement(&g_threads_n) - 1;
    if (slot < 256) { g_threads[slot].o = o; g_threads[slot].c = c; }
    thread_slots_stale(o, slot);
#endif
    c->x[0] = o->arg;
    trace_printf("--- pthread %llx started (entry %llx)\n", (unsigned long long)o->key, (unsigned long long)o->fn);
    call_guest(c, o->fn);
    uint64_t ret = c->x[0];
    pkey_run_destructors(c);
    tls_run_destructors(c);
    os_mutex_ctx_unbind(c);
#if defined(__linux__) || defined(__APPLE__)
    rb_park_unbind(c);
#endif
    trace_printf("--- pthread %llx finished\n", (unsigned long long)o->key);
    EnterCriticalSection(&o->cs);
    o->retval = ret;
    o->finished = 1;
    int detached = o->detached;
    WakeAllConditionVariable(&o->cv);
    if (detached) pthread_release(o);
    LeaveCriticalSection(&o->cs);
    return 0;
}
/* (pthread_t *out, const pthread_attr_t *attr, void *(*start)(void *), void *arg) */
static void pt_create(Ctx *c) {
    uint64_t size = A1 ? obj(A1)->stack_size : 0;
    if (!size) size = 1u << 20;
    if (size < (256u << 10)) size = 256u << 10;
    size = (size + 0xffff) & ~0xffffull;
    uint8_t *tt = calloc(1, 0x400);                   /* the thread's ThreadType: never freed (pthread_t values stay unique) */
    void *stack = VirtualAlloc(NULL, (SIZE_T)size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!tt || !stack) { free(tt); if (stack) VirtualFree(stack, 0, MEM_RELEASE); RET(P_EAGAIN); return; }
    Obj *o = obj((uint64_t)(uintptr_t)tt);
    o->fn = A2; o->arg = A3; o->stack = (uint64_t)(uintptr_t)stack; o->stack_size = size;
    o->priority = OS_DEFAULT_PRIORITY; o->ideal_core = OS_DEFAULT_CORE; o->core_mask = 1ull << OS_DEFAULT_CORE; o->core_set = 1;
    o->is_pthread = 1; o->detached = 0; o->finished = 0; o->name = 0;
    oslog("  pthread  entry %llx stack 0x%llx (called from %llx)\n", (unsigned long long)o->fn, (unsigned long long)size, (unsigned long long)c->x[30]);
    InterlockedIncrement(&g_thread_count);
    EnterCriticalSection(&o->cs);                     /* a detach before CreateThread returns must see o->thread */
    o->thread = CreateThread(NULL, (SIZE_T)256 << 20, pthread_main, o, STACK_SIZE_PARAM_IS_A_RESERVATION | CREATE_SUSPENDED, NULL);
    LeaveCriticalSection(&o->cs);
    if (!o->thread) { VirtualFree(stack, 0, MEM_RELEASE); o->stack = 0; o->is_pthread = 0; RET(P_EAGAIN); return; }
    SetThreadPriority(o->thread, host_priority(o->priority));
    apply_sched(o->thread, o->core_mask);
    wr64(A0, o->key);
    ResumeThread(o->thread);
    RET(0);
}
static uint64_t pt_self_id(void) { return t_thread ? t_thread : (uint64_t)(uintptr_t)g_main_thread; }
static void pt_self(Ctx *c) { RET(pt_self_id()); }
static void pt_equal(Ctx *c) { RET(A0 == A1); }
/* pthread_join for nnlibc2.c too (the game's own pthread_join import): errno, or -1 when `t` is not a pthread_create thread */
int os_pthread_join(uint64_t t, uint64_t retval_out) {
    if (!t) return P_ESRCH;
    Obj *o = obj_peek(t);                             /* not obj(): no record is made for a handle that is no pthread */
    if (!o || !o->is_pthread) return -1;
    if (t == pt_self_id()) return P_EDEADLK;
    EnterCriticalSection(&o->cs);
    if (o->detached) { LeaveCriticalSection(&o->cs); return P_EINVAL; }
    while (!o->finished) SleepConditionVariableCS(&o->cv, &o->cs, INFINITE);
    if (retval_out) wr64(retval_out, o->retval);
    o->detached = 1;                                  /* joined: a second join or a detach is refused */
    LeaveCriticalSection(&o->cs);
    if (o->thread) WaitForSingleObject(o->thread, INFINITE);     /* the host thread has left pthread_main */
    EnterCriticalSection(&o->cs);
    pthread_release(o);
    LeaveCriticalSection(&o->cs);
    return 0;
}
static void pt_join(Ctx *c) { int r = os_pthread_join(A0, A1); RET(r < 0 ? P_ESRCH : r); }
static void pt_detach(Ctx *c) {
    Obj *o = A0 ? obj(A0) : NULL;
    if (!o || !o->is_pthread) { RET(P_ESRCH); return; }
    EnterCriticalSection(&o->cs);
    int r = o->detached ? P_EINVAL : 0;
    if (!r) { o->detached = 1; if (o->finished) pthread_release(o); }
    LeaveCriticalSection(&o->cs);
    RET(r);
}
/* (pthread_t, const char *name): kept like nn::os::SetThreadName, and given to Windows for debuggers */
static void pt_setname(Ctx *c) {
    const char *name = (const char *)(uintptr_t)A1;
    if (!A0 || !name) { RET(P_EINVAL); return; }
    Obj *o = obj(A0);
    o->name = (uint64_t)(uintptr_t)_strdup(name);
#ifdef _WIN32                                       /* (the debugger name is a Windows thing; POSIX builds keep only the name above) */
    typedef HRESULT (WINAPI *SetDesc)(HANDLE, PCWSTR);
    static SetDesc set_desc;
    static int looked;
    if (!looked) { set_desc = (SetDesc)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "SetThreadDescription"); looked = 1; }
    HANDLE h = o->thread ? o->thread : A0 == pt_self_id() ? GetCurrentThread() : NULL;
    if (set_desc && h) { wchar_t w[64]; MultiByteToWideChar(CP_UTF8, 0, name, -1, w, 64); w[63] = 0; set_desc(h, w); }
#endif
    RET(0);
}
static void pt_sched_yield(Ctx *c) { SwitchToThread(); RET(0); }

/* condition variables (statically initialised ones are all zero: found by address like the mutexes above) */
static void pcv_wait(Ctx *c) { MAC_CVW(&obj(A0)->cv, obj(A1), INFINITE); RET(0); }
static void pcv_timedwait(Ctx *c) {                   /* (cond, mutex, const struct timespec *abstime): CLOCK_REALTIME deadline */
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    int64_t now = (int64_t)(((((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime) - 116444736000000000ULL) * 100);
    int64_t deadline = (int64_t)rd64(A2) * 1000000000LL + (int64_t)rd64(A2 + 8);
    if (!MAC_CVW(&obj(A0)->cv, obj(A1), ns_to_ms(deadline - now))) { RET(GetLastError() == ERROR_TIMEOUT ? P_ETIMEDOUT : P_EINVAL); return; }
    RET(0);
}
static void pcv_signal(Ctx *c) { WakeConditionVariable(&obj(A0)->cv); RET(0); }
static void pcv_init(Ctx *c) { (void)obj(A0); RET(0); }

/* ---------------------------------------------------------------- misc */
static void os_ConvertToTick(Ctx *c) { RET((uint64_t)((double)(int64_t)A0 * (double)TICK_HZ / 1e9)); }
static void os_ConvertToTimeSpan(Ctx *c) { RET((uint64_t)((double)(int64_t)A0 * 1e9 / (double)TICK_HZ)); }
/* The console fills the buffer from a generator seeded with kernel entropy: unpredictable bytes. Same here, from the
 * system generator (RtlGenRandom). */
BOOLEAN NTAPI SystemFunction036(PVOID buffer, ULONG length);
/* Test switch SSBU_FIXED_SEED=<n> (track V, session 4): the bytes come from a splitmix64 stream seeded with n instead, so
 * that a scripted match meets the same random stage / CPU fighter in every run. Each call is logged (first 16). */
static int g_fr_mode = -1;
static volatile LONG g_fr_lock, g_fr_calls, g_fr_after;
static uint64_t g_fr_state;
/* R3 (rb_net.c, SSBU_RB_NET only): the seed both games agreed in the match handshake: from then on the bytes come from
 * it (the same stream on both PCs whatever each did in the menus); the first 16 calls after it are logged */
void host_fixed_random_reseed(uint64_t seed) {
    while (InterlockedExchange(&g_fr_lock, 1)) YieldProcessor();
    g_fr_state = seed * 0x9E3779B97F4A7C15ull + 1; g_fr_mode = 2; g_fr_after = 0;
    InterlockedExchange(&g_fr_lock, 0);
    printf("fixed seed: nn::os::GenerateRandomBytes from the agreed match seed on (%ld calls before)\n", (long)g_fr_calls);
    { void host_match_clock_on(uint64_t s); host_match_clock_on(seed); }      /* (2026-12-06, nntime.c) the same clock on both PCs too */
}
int host_fixed_random(void *buffer, uint64_t size, const char *who, uint64_t lr) {
    if (g_fr_mode < 0) { const char *e = getenv("SSBU_FIXED_SEED"); if (e && *e) { g_fr_state = strtoull(e, NULL, 0) * 0x9E3779B97F4A7C15ull + 1; g_fr_mode = 1; } else g_fr_mode = 0; }
    if (!g_fr_mode) return 0;
    while (InterlockedExchange(&g_fr_lock, 1)) YieldProcessor();
    for (uint64_t i = 0; i < size; i += 8) {
        uint64_t z = (g_fr_state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; z ^= z >> 31;
        memcpy((uint8_t *)buffer + i, &z, size - i < 8 ? (size_t)(size - i) : 8);
    }
    LONG n = ++g_fr_calls;
    int after = g_fr_mode == 2 ? (int)++g_fr_after : 0;
    InterlockedExchange(&g_fr_lock, 0);
    if (n <= 16) printf("fixed seed: %s call %ld, %llu bytes, caller %llx\n", who, n, (unsigned long long)size, (unsigned long long)lr);
    if (after && after <= 16) printf("fixed seed: after the match seed: %s call %ld, %llu bytes, caller %llx\n", who, n, (unsigned long long)size, (unsigned long long)lr);
    return 1;
}
static void os_GenerateRandomBytes(Ctx *c) {
    uint8_t *p = (uint8_t *)(uintptr_t)A0;
    if (host_fixed_random(p, A1, "nn::os::GenerateRandomBytes", c->x[30] - 4)) return;
    for (uint64_t done = 0; done < A1;) {
        ULONG n = A1 - done > 0x10000000 ? 0x10000000 : (ULONG)(A1 - done);
        if (!SystemFunction036(p + done, n)) guest_trap("nn::os::GenerateRandomBytes: the system random generator failed", c->x[30] - 4);
        done += n;
    }
}

#define OS(n) "_ZN2nn2os" n
static const ImportDef thread_imports[] = {
    {OS("12CreateThreadEPNS0_10ThreadTypeEPFvPvES3_S3_mi"), os_CreateThread},
    {OS("12CreateThreadEPNS0_10ThreadTypeEPFvPvES3_S3_mii"), os_CreateThreadOnCore},
    {OS("25GetCurrentProcessorNumberEv"), os_GetCurrentCoreNumber}, {OS("20GetCurrentCoreNumberEv"), os_GetCurrentCoreNumber},
    {OS("11StartThreadEPNS0_10ThreadTypeE"), os_StartThread}, {OS("10WaitThreadEPNS0_10ThreadTypeE"), os_WaitThread},
    {OS("13DestroyThreadEPNS0_10ThreadTypeE"), os_DestroyThread}, {OS("13SetThreadNameEPNS0_10ThreadTypeEPKc"), os_SetThreadName},
    {OS("17SetThreadCoreMaskEPNS0_10ThreadTypeEim"), os_SetThreadCoreMask}, {OS("17GetThreadCoreMaskEPiPmPKNS0_10ThreadTypeE"), os_GetThreadCoreMask},
    {OS("26GetThreadAvailableCoreMaskEv"), os_AvailableCoreMask},
    {OS("16GetCurrentThreadEv"), os_GetCurrentThread}, {OS("17GetThreadPriorityEPKNS0_10ThreadTypeE"), os_GetThreadPriority},
    {OS("24GetThreadCurrentPriorityEPKNS0_10ThreadTypeE"), os_GetThreadPriority},
    {OS("20ChangeThreadPriorityEPNS0_10ThreadTypeEi"), os_ChangeThreadPriority}, {OS("11GetThreadIdEPKNS0_10ThreadTypeE"), os_GetThreadId},
    {OS("11YieldThreadEv"), os_YieldThread}, {OS("11SleepThreadENS_8TimeSpanE"), os_SleepThread},
    {OS("19GetCurrentStackInfoEPmS1_"), os_GetCurrentStackInfo},
    {OS("15AllocateTlsSlotEPNS0_7TlsSlotEPFvmE"), os_AllocateTlsSlot}, {OS("18SdkAllocateTlsSlotEPNS0_7TlsSlotEPFvmE"), os_AllocateTlsSlot},
    {OS("11FreeTlsSlotENS0_7TlsSlotE"), os_FreeTlsSlot}, {OS("11GetTlsValueENS0_7TlsSlotE"), os_GetTlsValue}, {OS("11SetTlsValueENS0_7TlsSlotEm"), os_SetTlsValue},
    {OS("15InitializeMutexEPNS0_9MutexTypeEbi"), mtx_init}, {OS("13FinalizeMutexEPNS0_9MutexTypeE"), nothing},
    {OS("9LockMutexEPNS0_9MutexTypeE"), mtx_lock}, {OS("11UnlockMutexEPNS0_9MutexTypeE"), mtx_unlock}, {OS("12TryLockMutexEPNS0_9MutexTypeE"), mtx_trylock},
    {"pthread_mutex_init", ret0}, {"pthread_mutex_destroy", ret0}, {"pthread_mutex_lock", pmtx_lock}, {"pthread_mutex_unlock", pmtx_unlock},
    {"pthread_mutex_trylock", pmtx_trylock},
    {"_ZNSt3__15mutex4lockEv", mtx_lock}, {"_ZNSt3__15mutex6unlockEv", mtx_unlock}, {"_ZNSt3__15mutex8try_lockEv", mtx_trylock},
    {"_ZNSt3__115recursive_mutex4lockEv", mtx_lock}, {"_ZNSt3__115recursive_mutex6unlockEv", mtx_unlock},
    {"_ZNSt3__115recursive_mutex8try_lockEv", mtx_trylock},
    {OS("15InitializeEventEPNS0_9EventTypeEbNS0_14EventClearModeE"), ev_init}, {OS("13FinalizeEventEPNS0_9EventTypeE"), nothing},
    {OS("11SignalEventEPNS0_9EventTypeE"), ev_signal}, {OS("10ClearEventEPNS0_9EventTypeE"), ev_clear}, {OS("9WaitEventEPNS0_9EventTypeE"), ev_wait},
    {OS("14TimedWaitEventEPNS0_9EventTypeENS_8TimeSpanE"), ev_timedwait},
    {OS("20InitializeLightEventEPNS0_14LightEventTypeEbNS0_14EventClearModeE"), ev_init}, {OS("18FinalizeLightEventEPNS0_14LightEventTypeE"), nothing},
    {OS("16SignalLightEventEPNS0_14LightEventTypeE"), ev_signal}, {OS("15ClearLightEventEPNS0_14LightEventTypeE"), ev_clear},
    {OS("14WaitLightEventEPNS0_14LightEventTypeE"), ev_wait},
    {OS("18DestroySystemEventEPNS0_15SystemEventTypeE"), nothing}, {OS("16ClearSystemEventEPNS0_15SystemEventTypeE"), ev_clear},
    {OS("18TryWaitSystemEventEPNS0_15SystemEventTypeE"), ev_trywait}, {OS("15WaitSystemEventEPNS0_15SystemEventTypeE"), ev_wait},
    {OS("20TimedWaitSystemEventEPNS0_15SystemEventTypeENS_8TimeSpanE"), ev_timedwait},
    {OS("27InitializeConditionVariableEPNS0_21ConditionVariableTypeE"), mtx_init}, {OS("25FinalizeConditionVariableEPNS0_21ConditionVariableTypeE"), nothing},
    {OS("21WaitConditionVariableEPNS0_21ConditionVariableTypeEPNS0_9MutexTypeE"), cv_wait},
    {OS("26TimedWaitConditionVariableEPNS0_21ConditionVariableTypeEPNS0_9MutexTypeENS_8TimeSpanE"), cv_timedwait},
    {OS("23SignalConditionVariableEPNS0_21ConditionVariableTypeE"), cv_signal}, {OS("26BroadcastConditionVariableEPNS0_21ConditionVariableTypeE"), cv_broadcast},
    {"_ZNSt3__118condition_variable4waitERNS_11unique_lockINS_5mutexEEE", std_cv_wait},
    {"_ZNSt3__118condition_variable15__do_timed_waitERNS_11unique_lockINS_5mutexEEENS_6chrono10time_pointINS5_12system_clockENS5_8durationIxNS_5ratioILl1ELl1000000000EEEEEEE", std_cv_timedwait},
    {"_ZNSt3__118condition_variable10notify_oneEv", cv_signal}, {"_ZNSt3__118condition_variable10notify_allEv", cv_broadcast},
    {"pthread_cond_broadcast", cv_broadcast}, {"pthread_cond_destroy", ret0},
    {OS("19InitializeSemaphoreEPNS0_13SemaphoreTypeEii"), sem_init}, {OS("17FinalizeSemaphoreEPNS0_13SemaphoreTypeE"), nothing},
    {OS("16AcquireSemaphoreEPNS0_13SemaphoreTypeE"), sem_acquire}, {OS("16ReleaseSemaphoreEPNS0_13SemaphoreTypeE"), sem_release},
    {OS("22InitializeMessageQueueEPNS0_16MessageQueueTypeEPmm"), mq_init}, {OS("20FinalizeMessageQueueEPNS0_16MessageQueueTypeE"), nothing},
    {OS("16SendMessageQueueEPNS0_16MessageQueueTypeEm"), mq_send}, {OS("19TrySendMessageQueueEPNS0_16MessageQueueTypeEm"), mq_trysend},
    {OS("15JamMessageQueueEPNS0_16MessageQueueTypeEm"), mq_jam}, {OS("18TryJamMessageQueueEPNS0_16MessageQueueTypeEm"), mq_tryjam},
    {OS("19ReceiveMessageQueueEPmPNS0_16MessageQueueTypeE"), mq_receive}, {OS("22TryReceiveMessageQueueEPmPNS0_16MessageQueueTypeE"), mq_tryreceive},
    {OS("24TimedReceiveMessageQueueEPmPNS0_16MessageQueueTypeENS_8TimeSpanE"), mq_timedreceive},
    {OS("19InitializeMultiWaitEPNS0_13MultiWaitTypeE"), mw_init}, {OS("17FinalizeMultiWaitEPNS0_13MultiWaitTypeE"), nothing},
    {OS("25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEPNS0_10ThreadTypeE"), mw_holder_init},
    {OS("25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEPNS0_9EventTypeE"), mw_holder_init},
    {OS("23FinalizeMultiWaitHolderEPNS0_19MultiWaitHolderTypeE"), nothing},
    {OS("19LinkMultiWaitHolderEPNS0_13MultiWaitTypeEPNS0_19MultiWaitHolderTypeE"), mw_link},
    {OS("21UnlinkMultiWaitHolderEPNS0_19MultiWaitHolderTypeE"), mw_unlink},
    {OS("26SetMultiWaitHolderUserDataEPNS0_19MultiWaitHolderTypeEm"), mw_set_user},
    {OS("26GetMultiWaitHolderUserDataEPKNS0_19MultiWaitHolderTypeE"), mw_get_user},
    {OS("7WaitAnyEPNS0_13MultiWaitTypeE"), mw_waitany}, {OS("10TryWaitAnyEPNS0_13MultiWaitTypeE"), mw_trywaitany},
    {OS("15InitializeFiberEPNS0_9FiberTypeEPFS2_PvES3_S3_mi"), fib_init}, {OS("13FinalizeFiberEPNS0_9FiberTypeE"), fib_finalize},
    {OS("13SwitchToFiberEPNS0_9FiberTypeE"), fib_switch}, {OS("15GetCurrentFiberEv"), fib_current},
    {OS("13ConvertToTickENS_8TimeSpanE"), os_ConvertToTick}, {OS("17ConvertToTimeSpanENS0_4TickE"), os_ConvertToTimeSpan},
    {OS("19GenerateRandomBytesEPvm"), os_GenerateRandomBytes},
    /* names only the Skyline plugins import (hostrt.c keeps them for nnro.c's binding) */
    {OS("26InitializeReaderWriterLockEPNS0_20ReaderWriterLockTypeE"), rw_init}, {OS("24FinalizeReaderWriterLockEPNS0_20ReaderWriterLockTypeE"), nothing},
    {OS("15AcquireReadLockEPNS0_20ReaderWriterLockTypeE"), rw_acquire_read}, {OS("15ReleaseReadLockEPNS0_20ReaderWriterLockTypeE"), rw_release_read},
    {OS("16AcquireWriteLockEPNS0_20ReaderWriterLockTypeE"), rw_acquire_write}, {OS("16ReleaseWriteLockEPNS0_20ReaderWriterLockTypeE"), rw_release_write},
    {OS("18TryAcquireReadLockEPNS0_20ReaderWriterLockTypeE"), rw_tryacquire_read}, {OS("19TryAcquireWriteLockEPNS0_20ReaderWriterLockTypeE"), rw_tryacquire_write},
    {OS("14IsReadLockHeldEPKNS0_20ReaderWriterLockTypeE"), rw_is_read_held},
    {OS("30IsWriteLockHeldByCurrentThreadEPKNS0_20ReaderWriterLockTypeE"), rw_is_write_held_by_me},
    {OS("29IsReaderWriterLockOwnerThreadEPKNS0_20ReaderWriterLockTypeE"), rw_is_write_held_by_me},
    {OS("17CreateSystemEventEPNS0_15SystemEventTypeENS0_14EventClearModeEb"), sev_create},
    {OS("17SignalSystemEventEPNS0_15SystemEventTypeE"), ev_signal},
    {"__nnmusl_ErrnoLocation", musl_errno_location},
    {"pthread_create", pt_create}, {"__pthread_join", pt_join}, {"pthread_detach", pt_detach},      /* pthread_join: nnlibc2.c (main imports it) */
    {"pthread_self", pt_self}, {"pthread_equal", pt_equal}, {"pthread_setname_np", pt_setname}, {"sched_yield", pt_sched_yield},
    {"pthread_attr_init", pt_attr_init}, {"pthread_attr_destroy", ret0}, {"pthread_attr_setstacksize", pt_attr_setstacksize},
    {"pthread_attr_getstacksize", pt_attr_getstacksize},
    {"pthread_key_create", pt_key_create}, {"pthread_key_delete", pt_key_delete},
    {"pthread_getspecific", pt_getspecific}, {"pthread_setspecific", pt_setspecific},
    {"pthread_cond_init", pcv_init}, {"pthread_cond_wait", pcv_wait}, {"pthread_cond_timedwait", pcv_timedwait},
    {"pthread_cond_signal", pcv_signal}, {"pthread_condattr_init", ret0}, {"pthread_condattr_destroy", ret0},
    {"pthread_condattr_setclock", ret0},
};

void register_thread_imports(void) {
    register_imports(thread_imports, (int)(sizeof thread_imports / sizeof thread_imports[0]));
}
int guest_thread_count(void) { return (int)g_thread_count; }
