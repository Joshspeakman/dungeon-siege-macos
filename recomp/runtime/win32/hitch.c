/* Where a long frame's time went (development): DS_HITCHLOG=<file>[,<ms>] samples the game's main thread once a
 * millisecond and, for every frame over <ms> (default 25), appends the frame's length, what it did (page faults, lock
 * waits, texture uploads, file reads) and its samples as folded stacks ("outer;inner;leaf count"), for tools/hitches.py. */
#include "w32.h"
#include <dlfcn.h>
#include <mach/mach.h>
#include <mach/thread_act.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

int w32_hitch_on;
volatile uint32_t w32_hitch_n[8]; volatile uint64_t w32_hitch_ns[8];      /* per frame, main thread: enum in w32.h */
volatile uint64_t w32_hitch_drawable, w32_hitch_drawing;                    /* set by the host: longest wait for a drawable, longest frame drawn, since the last frame */
static thread_t main_thread; static pthread_t main_pt; static uintptr_t stack_top;
enum { DEPTH = 96, KEPT = 4096 };
typedef struct { int n; uint64_t pc[DEPTH]; } Sample;
static Sample *samples; static volatile uint32_t nsamples; static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t hlk = PTHREAD_MUTEX_INITIALIZER;
static FILE *out; static double limit_ms = 25;
static Sample *written; static uint32_t nwritten; static int pending, missed; static char head[600];   /* the frame being written out */

uint64_t w32_hitch_now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
int w32_hitch_main(void) { return w32_hitch_on && pthread_equal(pthread_self(), main_pt); }

static void *sampler(void *arg)
{
    (void)arg; pthread_setname_np("hitch sampler"); pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    for (;;) {
        usleep(1000);
        pthread_mutex_lock(&lk);                                          /* (never held by the main thread while it is stopped: it takes it only in hitch_frame, below) */
        uint32_t k = nsamples;
        if (k < KEPT && thread_suspend(main_thread) == KERN_SUCCESS) {
            Sample *s = &samples[k]; s->n = 0; arm_thread_state64_t st; mach_msg_type_number_t cnt = ARM_THREAD_STATE64_COUNT;
            if (thread_get_state(main_thread, ARM_THREAD_STATE64, (thread_state_t)&st, &cnt) == KERN_SUCCESS) {
                s->pc[s->n++] = st.__pc; s->pc[s->n++] = st.__lr; uintptr_t fp = st.__fp;
                while (s->n < DEPTH && fp && !(fp & 7) && fp < stack_top && fp > stack_top - (64u << 20)) {
                    uint64_t next = ((uint64_t *)fp)[0], lr = ((uint64_t *)fp)[1] & 0x0000007fffffffffull; if (!lr) break;
                    s->pc[s->n++] = lr; if (next <= fp) break; fp = next;
                }
            }
            thread_resume(main_thread); nsamples = k + 1;
        }
        pthread_mutex_unlock(&lk);
    }
    return 0;
}
static const char *name_of(uint64_t pc);
/* A guest mutex the main thread waits for: who holds it, whether that thread gets a processor, how often it takes the mutex
 * again meanwhile. Waits of 3 ms or more are described on stderr. */
static volatile uint32_t *held_port, *held_grabs; static uint32_t port0, grabs0; static uint64_t wait0, cpu0;
enum { HELD = 64 }; static struct { Sample s; int state; } held[HELD]; static volatile int nheld;
uint32_t w32_hitch_port(void) { return pthread_mach_thread_np(pthread_self()); }
static uint64_t cpu_ns(uint32_t port, int *state)
{
    thread_basic_info_data_t b; mach_msg_type_number_t n = THREAD_BASIC_INFO_COUNT;
    if (!port || thread_info(port, THREAD_BASIC_INFO, (thread_info_t)&b, &n) != KERN_SUCCESS) return 0;
    if (state) *state = b.run_state;
    return (uint64_t)(b.user_time.seconds + b.system_time.seconds) * 1000000000u + (uint64_t)(b.user_time.microseconds + b.system_time.microseconds) * 1000u;
}
static void *holder(void *arg)
{
    (void)arg; pthread_setname_np("hitch holder"); pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    for (;;) {
        usleep(700);
        pthread_mutex_lock(&hlk);
        uint32_t port = held_port ? *held_port : 0;
        if (port && nheld < HELD) {
            Sample *s = &held[nheld].s; s->n = 0; cpu_ns(port, &held[nheld].state);
            if (thread_suspend(port) == KERN_SUCCESS) {
                arm_thread_state64_t st; mach_msg_type_number_t cnt = ARM_THREAD_STATE64_COUNT;
                if (thread_get_state(port, ARM_THREAD_STATE64, (thread_state_t)&st, &cnt) == KERN_SUCCESS) {
                    s->pc[s->n++] = st.__pc; s->pc[s->n++] = st.__lr; uintptr_t fp = st.__fp, lo = st.__sp;
                    while (s->n < 24 && fp > lo && !(fp & 7) && fp < lo + (1u << 20)) {
                        uint64_t v[2]; vm_size_t got; if (vm_read_overwrite(mach_task_self(), fp, 16, (vm_address_t)v, &got) != KERN_SUCCESS) break;
                        if (!(v[1] & 0x0000007fffffffffull)) break;
                        s->pc[s->n++] = v[1] & 0x0000007fffffffffull; if (v[0] <= fp) break; fp = v[0];
                    }
                }
                thread_resume(port);
            }
            nheld++;
        }
        pthread_mutex_unlock(&hlk);
    }
    return 0;
}
void w32_hitch_lock_wait(volatile uint32_t *port, volatile uint32_t *grabs)
{
    pthread_mutex_lock(&hlk); nheld = 0; held_port = port; held_grabs = grabs; port0 = *port; grabs0 = *grabs; cpu0 = cpu_ns(port0, 0); wait0 = w32_hitch_now(); pthread_mutex_unlock(&hlk);
}
void w32_hitch_lock_got(void)
{
    double ms = (w32_hitch_now() - wait0) / 1e6; uint64_t cpu = cpu_ns(port0, 0);
    pthread_mutex_lock(&hlk); uint32_t g = *held_grabs - grabs0; held_port = 0; int n = nheld; pthread_mutex_unlock(&hlk);
    if (ms < 3) return;
    fprintf(stderr, "LOCKWAIT %.1f ms: taken %u times in all, the holder ran %.1f ms\n", ms, g, (cpu - cpu0) / 1e6);
    for (int k = 0; k < n; k++) {
        fprintf(stderr, "  held (%s) ", held[k].state == TH_STATE_RUNNING ? "runs" : held[k].state == TH_STATE_WAITING ? "waits" : "other");
        for (int i = 0; i < held[k].s.n && i < 12; i++) fprintf(stderr, "%s%s", i ? " < " : "", name_of(held[k].s.pc[i]));
        fprintf(stderr, "\n");
    }
}
static const char *name_of(uint64_t pc)
{
    Dl_info d; return dladdr((void *)pc, &d) && d.dli_sname ? d.dli_sname : "?";
}
static void *writer(void *arg)
{
    (void)arg; pthread_setname_np("hitch writer");
    for (;; usleep(2000)) {
        if (!__atomic_load_n(&pending, __ATOMIC_ACQUIRE)) continue;
        fputs(head, out);
        for (uint32_t k = 0; k < nwritten; k++) {
            Sample *s = &written[k]; const char *prev = 0;
            for (int i = s->n - 1; i >= 0; i--) { const char *n = name_of(s->pc[i]); if (n == prev) continue; fprintf(out, "%s%s", prev ? ";" : "", n); prev = n; }
            fprintf(out, " 1\n");
        }
        fflush(out); __atomic_store_n(&pending, 0, __ATOMIC_RELEASE);
    }
    return 0;
}
/* at the start of each present, on the main thread */
void w32_hitch_frame(uint32_t uploads)
{
    static int init; static uint64_t last, t0; static uint32_t frame, up0;
    if (!init) {
        init = 1; const char *e = getenv("DS_HITCHLOG"); if (!e) return;
        char p[1024]; snprintf(p, sizeof p, "%s", e); char *c = strrchr(p, ','); if (c) { *c = 0; limit_ms = atof(c + 1); }
        out = fopen(p, "w"); samples = calloc(KEPT, sizeof *samples); written = calloc(KEPT, sizeof *written); if (!out || !samples || !written) return;
        main_pt = pthread_self(); main_thread = pthread_mach_thread_np(main_pt); stack_top = (uintptr_t)pthread_get_stackaddr_np(main_pt);
        w32_hitch_on = 1; last = t0 = w32_hitch_now(); up0 = uploads; pthread_t t; pthread_create(&t, 0, sampler, 0); pthread_detach(t); pthread_create(&t, 0, writer, 0); pthread_detach(t); pthread_create(&t, 0, holder, 0); pthread_detach(t);
    }
    if (!w32_hitch_on) return;
    uint64_t now = w32_hitch_now(); double ms = (now - last) / 1e6; frame++;
    pthread_mutex_lock(&lk);
    if (ms >= limit_ms && !__atomic_load_n(&pending, __ATOMIC_ACQUIRE)) {   /* handed to the writer: finding names takes far longer than a frame */
        snprintf(head, sizeof head, "FRAME %u at %.2f s: %.1f ms; samples %u; faults %u %.1f ms; lock waits %u %.1f ms; reads %u %.1f ms %u KB; waits %u %.1f ms; uploads %u; cap %.1f ms; display %.1f ms (drawable %.1f ms, drawing %.1f ms)%s\n", frame, (now - t0) / 1e9, ms, nsamples,
                 w32_hitch_n[HITCH_FAULT], w32_hitch_ns[HITCH_FAULT] / 1e6, w32_hitch_n[HITCH_LOCK], w32_hitch_ns[HITCH_LOCK] / 1e6,
                 w32_hitch_n[HITCH_READ], w32_hitch_ns[HITCH_READ] / 1e6, w32_hitch_n[HITCH_BYTES] >> 10, w32_hitch_n[HITCH_WAIT], w32_hitch_ns[HITCH_WAIT] / 1e6, uploads - up0,
                 w32_hitch_ns[HITCH_CAP] / 1e6, w32_hitch_ns[HITCH_HOST] / 1e6, w32_hitch_drawable / 1e6, w32_hitch_drawing / 1e6, missed ? " (others missed)" : "");
        Sample *w = written; written = samples; samples = w; nwritten = nsamples; missed = 0; __atomic_store_n(&pending, 1, __ATOMIC_RELEASE);
    } else if (ms >= limit_ms) missed++;
    nsamples = 0; pthread_mutex_unlock(&lk);
    for (int k = 0; k < 8; k++) { w32_hitch_n[k] = 0; w32_hitch_ns[k] = 0; }
    up0 = uploads; last = now; w32_hitch_drawable = w32_hitch_drawing = 0;
}
