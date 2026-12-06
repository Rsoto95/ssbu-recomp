/* The Linux NEX gate: a NEX thread that reaches an import stops there while a hold is requested and goes on at release.
 * No game files needed.
 * Linux: clang -O1 -I runtime -I runtime/plat -include runtime/plat/plat_pre.h tests/rb_nex_hold_test.c \
 *   runtime/rollback/rb_park.c runtime/plat_posix.c $(pkg-config --cflags --libs sdl3 openssl) -lpthread -lm -o /tmp/opencode/rb_nex_hold_test
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "rollback/rb_park.h"

static Ctx g_ctx;
static volatile int g_go, g_done;

/* the two names rb_park.c asks its neighbours for: this thread is a NEX thread */
const char *guest_thread_name_of(DWORD tid) { (void)tid; return "NEX test"; }
int ra_nex_name(const char *nm) { return nm && !strncmp(nm, "NEX", 3); }
int waiting_import(const char *s) { (void)s; return 0; }
int os_mutexes_held_here(void) { return 0; }

static void *worker(void *arg) {
    (void)arg;
    rb_park_bind(&g_ctx);
    while (!__atomic_load_n(&g_done, __ATOMIC_RELAXED)) {
        g_ctx.in_import = "NEX test import";            /* what hostrt.c sets around an import */
        rb_park_gate(&g_ctx);                           /* entry */
        rb_park_gate(&g_ctx);                           /* return */
        g_ctx.in_import = NULL;
        __atomic_add_fetch(&g_go, 1, __ATOMIC_RELAXED);
    }
    rb_park_unbind(&g_ctx);
    return NULL;
}

int main(void) {
    pthread_t t;
    assert(pthread_create(&t, NULL, worker, NULL) == 0);
    for (int i = 0; i < 2000 && __atomic_load_n(&g_go, __ATOMIC_RELAXED) < 10; i++) usleep(1000);
    assert(__atomic_load_n(&g_go, __ATOMIC_RELAXED) >= 10);     /* the slot is bound and the thread runs */

    rb_nex_request();
    for (int i = 0; i < 2000 && !rb_nex_stopped(&g_ctx); i++) usleep(1000);
    assert(rb_nex_stopped(&g_ctx) == 1);                        /* stopped at an import */
    int before = __atomic_load_n(&g_go, __ATOMIC_RELAXED);
    usleep(20000);
    assert(__atomic_load_n(&g_go, __ATOMIC_RELAXED) == before); /* still stopped: no guest code ran */

    rb_nex_release();
    for (int i = 0; i < 2000 && rb_nex_stopped(&g_ctx); i++) usleep(1000);
    assert(rb_nex_stopped(&g_ctx) == 0);
    usleep(20000);
    assert(__atomic_load_n(&g_go, __ATOMIC_RELAXED) > before);  /* running again */

    __atomic_store_n(&g_done, 1, __ATOMIC_RELAXED);
    assert(pthread_join(t, NULL) == 0);
    puts("rb_nex_hold_test: ok");
    return 0;
}
