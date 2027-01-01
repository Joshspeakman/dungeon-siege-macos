/* Crash and hang reports for the native build.
 *
 * Every thread that runs game or runtime code registers here (name, its last Windows calls, what it is blocked on).
 * A report is a plain text file in <data>/CrashReports, written when
 *   - the game's code faults or hits something the recompiler cannot run (rt.c fault -> rt_fault_hook),
 *   - the runtime or the macOS host crashes (signals, abort, an Objective-C exception),
 *   - the game stops responding: no frame presented and no message pumped for DS_HANG_SECONDS (default 20), or the
 *     macOS UI thread stalls for 10 s. Hang reports are written while the game is still stuck, so they exist even if
 *     the user force-quits; if the game recovers, the file is renamed hang-recovered-*.
 * Each report names the reason, the code that failed and the processor's registers there, the x86 location, every thread's stack (recompiled functions are f_<x86 address>),
 * locks and waits, who holds each lock and since when, the errors the game swallowed, recent Windows calls, the Mac, the settings and the end of the log. */
#include "w32.h"
#include <execinfo.h>
#include <signal.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
#include <sys/sysctl.h>
#include <sys/utsname.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <sys/stat.h>
#include <mach-o/dyld.h>

typedef struct ThreadInfo {
    int used; pthread_t pt; char name[48]; Ctx **ctxp;
    uint16_t ring[32]; uint32_t rpos;                       /* last Windows calls (import indices) */
    volatile int wkind; volatile uint32_t wobj, wms; volatile uint64_t wsince;   /* current wait */
    void *bt[64]; volatile int nbt, bt_req;
} ThreadInfo;
enum { W_NONE, W_HANDLE, W_CS, W_SLEEP, W_MSG };
static ThreadInfo threads[256]; static pthread_mutex_t tlock = PTHREAD_MUTEX_INITIALIZER;
__thread ThreadInfo *w32_ti; static __thread int is_game_main;
extern __thread Ctx *w32_cur_ctx;
static pthread_key_t tkey;
static char report_dir[1100], log_path[1100], build_id[64], last_report[1300];
static int inited; static volatile int writing; static volatile uint64_t last_written;
volatile uint32_t w32_frame_no;                            /* frames presented, for the lock and error records */
static volatile uint64_t hb[4], hb_count[4], t_start;      /* heartbeats: 0 frame, 1 message pump, 2 macOS UI, 3 shown on screen */

static uint64_t now_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }   /* stops while the Mac sleeps */
static void on_thread_exit(void *p) { ThreadInfo *t = p; if (t) t->used = 0; }

void w32_crash_thread(const char *name)
{
    if (!strcmp(name, "game main thread")) is_game_main = 1;
    if (w32_ti) { snprintf(w32_ti->name, sizeof w32_ti->name, "%s", name); return; }
    pthread_mutex_lock(&tlock);
    for (int k = 0; k < 256; k++) if (!threads[k].used) {
        ThreadInfo *t = &threads[k]; memset(t, 0, sizeof *t);
        t->pt = pthread_self(); snprintf(t->name, sizeof t->name, "%s", name); t->ctxp = &w32_cur_ctx; t->used = 1;
        w32_ti = t; if (inited) pthread_setspecific(tkey, t);
        break;
    }
    pthread_mutex_unlock(&tlock);
}
void w32_dbg_register(void) { w32_crash_thread("thread"); }        /* older call sites */
static const char *image_of(uint32_t a);
void w32_crash_thread_at(uint32_t start)                          /* a CreateThread thread, named by its code */
{
    char n[48]; const char *img = image_of(start);
    snprintf(n, sizeof n, "thread at x86 %08x (%s)", start, img ? img : "?");
    w32_crash_thread(n);
}
void w32_crash_wait_begin(int kind, uint32_t obj, uint32_t ms)
{
    ThreadInfo *t = w32_ti; if (!t) return;
    t->wobj = obj; t->wms = ms; t->wsince = now_ns(); t->wkind = kind;
}
void w32_crash_wait_end(void)
{
    ThreadInfo *t = w32_ti; if (!t) return;
    if (w32_hitch_on && t->wkind && w32_hitch_main()) hitch_end(t->wkind == W_CS ? HITCH_LOCK : HITCH_WAIT, t->wsince);
    t->wkind = W_NONE;
}
void w32_crash_record_call(uint32_t index) { ThreadInfo *t = w32_ti; if (t) t->ring[t->rpos++ & 31] = (uint16_t)index; }
void w32_crash_heartbeat(int which)
{
    if (which == 1 && !is_game_main) return;                  /* responsiveness = the game's main (window) thread */
    hb[which] = now_ns(); hb_count[which]++; if (!which) w32_frame_no++;
}

/* A message box is open (or the game is ending behind one): the game waits for the player, not a hang. */
static volatile int modal;
void w32_crash_modal(int on)
{
    if (!on) { uint64_t t = now_ns(); for (int k = 0; k < 4; k++) if (hb[k]) hb[k] = t; }
    __sync_fetch_and_add(&modal, on ? 1 : -1);
}

/* ---- errors the game's own code swallowed: caught by one of its handlers, which carried on ---- */
typedef struct Swallowed { uint32_t code, addr, info[2], target, lock, depth, first, last; int count, nested; uint64_t pc; char thread[48]; } Swallowed;
static Swallowed swallowed[24]; static int nswallowed, swallowed_dropped; static pthread_mutex_t swlock = PTHREAD_MUTEX_INITIALIZER;
int w32_lock_held(int *at, uint32_t tid, uint32_t *addr, uint32_t *owner, uint32_t *depth), w32_lock_site(int at, uint32_t level, uint32_t site[5]);
uint32_t w32_tid(Ctx *);
void w32_crash_swallowed(uint32_t code, uint32_t addr, const uint32_t *info, uint64_t pc, uint32_t target, int nested)
{
    if (code == 0x406d1388u) return;                          /* how a program names a thread for its debugger */
    uint32_t lock = 0, depth = 0, a, o, d; const char *th = w32_ti ? w32_ti->name : "?";
    for (int at = 0; w32_cur_ctx && w32_lock_held(&at, w32_tid(w32_cur_ctx), &a, &o, &d); ) if (d > depth) { lock = a; depth = d; }   /* the lock this thread holds deepest */
    pthread_mutex_lock(&swlock);
    Swallowed *s = 0, *oldest = swallowed;
    for (int k = 0; k < nswallowed && !s; k++) {
        Swallowed *e = &swallowed[k]; if (e->last < oldest->last) oldest = e;
        if (e->code == code && e->addr == addr && e->pc == pc && e->target == target && e->lock == lock && !strcmp(e->thread, th)) s = e;
    }
    if (!s) {                                                 /* full: the one not seen for longest makes room */
        if (nswallowed < 24) s = &swallowed[nswallowed]; else { s = oldest; swallowed_dropped += s->count; }
        *s = (Swallowed){.code = code, .addr = addr, .target = target, .lock = lock, .pc = pc, .first = w32_frame_no};
        snprintf(s->thread, sizeof s->thread, "%s", th); if (nswallowed < 24) nswallowed++;
    }
    s->count++; s->last = w32_frame_no; s->info[0] = info[0]; s->info[1] = info[1]; s->nested += nested > 0; if (depth > s->depth) s->depth = depth;
    pthread_mutex_unlock(&swlock);
}

/* ---- safe reads of guest memory (it may be protected) ---- */
static int safe_read(const void *src, void *dst, size_t n)
{
    mach_vm_size_t got = 0;
    return mach_vm_read_overwrite(mach_task_self(), (mach_vm_address_t)src, n, (mach_vm_address_t)dst, &got) == KERN_SUCCESS && got == n;
}
static int g32(uint32_t a, uint32_t *v) { return G_MEM && safe_read(G_MEM + a, v, 4); }

/* nearest recompiled function at or below a guest address */
struct rt_fn { uint32_t addr; GuestFn fn; };
extern const struct rt_fn rt_fntab[]; extern const unsigned rt_fntab_n;
static uint32_t nearest_fn(uint32_t a)
{
    unsigned lo = 0, hi = rt_fntab_n;
    while (lo < hi) { unsigned m = (lo + hi) / 2; if (rt_fntab[m].addr <= a) lo = m + 1; else hi = m; }
    return lo ? rt_fntab[lo - 1].addr : 0;
}
struct rt_image { const char *name; uint32_t base, imp_first, imp_count; };
extern const struct rt_image rt_images[]; extern const unsigned rt_images_n;
static const char *image_of(uint32_t a)
{
    for (unsigned k = 0; k < rt_images_n; k++) {
        uint32_t b = rt_images[k].base, sz = k ? 0x01000000u : 0x01000000u - b;
        if (a - b < sz) return *rt_images[k].name ? rt_images[k].name : "DungeonSiege.exe";
    }
    return 0;
}
static void describe_guest(char *out, size_t cap, uint32_t a)
{
    const char *img = image_of(a); uint32_t f = img ? nearest_fn(a) : 0;
    if (img && f) snprintf(out, cap, "x86 %08x (%s, in function %08x +%#x)", a, img, f, a - f);
    else snprintf(out, cap, "x86 %08x", a);
}

/* ---- stacks of all threads ---- */
static void on_bt(int sig) { (void)sig; ThreadInfo *t = w32_ti; if (t && t->bt_req) { t->nbt = backtrace(t->bt, 64); t->bt_req = 0; } }
static void collect_stacks(void)
{
    signal(SIGUSR2, on_bt);
    for (int k = 0; k < 256; k++) {
        ThreadInfo *t = &threads[k]; if (!t->used) continue;
        if (t == w32_ti) { t->nbt = backtrace(t->bt, 64); continue; }
        t->nbt = 0; t->bt_req = 1;
        if (pthread_kill(t->pt, SIGUSR2)) t->bt_req = 0;
    }
    for (int spin = 0; spin < 100; spin++) {              /* up to 0.5 s */
        int pending = 0; for (int k = 0; k < 256; k++) if (threads[k].used && threads[k].bt_req) pending = 1;
        if (!pending) break;
        usleep(5000);
    }
}
static void write_stack(int fd, ThreadInfo *t)
{
    int shown = 0;
    for (int i = 0; i < t->nbt; i++) {
        Dl_info di; const char *nm = 0; long off = 0;
        if (dladdr(t->bt[i], &di) && di.dli_sname) { nm = di.dli_sname; off = (long)((char *)t->bt[i] - (char *)di.dli_saddr); }
        if (nm && (!strcmp(nm, "on_bt") || !strcmp(nm, "_sigtramp") || !strcmp(nm, "collect_stacks") || !strcmp(nm, "w32_crash_report") ||
                   !strcmp(nm, "crash_signal") || !strcmp(nm, "rt_fault_hook") || !strcmp(nm, "backtrace"))) continue;
        if (nm && (!strncmp(nm, "f_", 2) || !strncmp(nm, "b_", 2))) {
            uint32_t ga = (uint32_t)strtoul(nm + 2, 0, 16); const char *img = image_of(ga);
            dprintf(fd, "      %-28s  game code: function %08x (%s)\n", nm, ga, img ? img : "?");
        } else dprintf(fd, "      %s+%#lx\n", nm ? nm : "?", off);
        if (++shown >= 40) { dprintf(fd, "      ...\n"); break; }
    }
    if (!t->nbt) dprintf(fd, "      (no stack: the thread did not answer)\n");
}
/* "f_00405100+0x74 (game code: function 00405100, DungeonSiege.exe)" for a host address */
static int describe_host(char *out, size_t cap, uint64_t pc)
{
    Dl_info di;
    if (!pc || !dladdr((void *)pc, &di) || !di.dli_sname) { snprintf(out, cap, "?"); return 0; }
    long off = (long)((char *)pc - (char *)di.dli_saddr);
    if (!strncmp(di.dli_sname, "f_", 2) || !strncmp(di.dli_sname, "b_", 2)) {
        uint32_t ga = (uint32_t)strtoul(di.dli_sname + 2, 0, 16); const char *img = image_of(ga);
        snprintf(out, cap, "%s+%#lx (game code: function %08x, %s)", di.dli_sname, off, ga, img ? img : "?");
    } else snprintf(out, cap, "%s+%#lx", di.dli_sname, off);
    return 1;
}
/* The return addresses above the failing instruction, by the frame pointers it had: the link register first (a function
 * that calls nothing has no frame of its own, and a stack taken from the handler leaves it out). */
static int fault_frames(const W32Fault *f, uint64_t *out, int cap)
{
    int n = 0; uint64_t fp = f->fp, rec[2];
    if (n < cap) out[n++] = f->lr;
    while (n < cap && fp && !(fp & 7) && safe_read((void *)fp, rec, sizeof rec) && rec[1]) {
        if (rec[1] != out[n - 1]) out[n++] = rec[1];
        if (rec[0] <= fp) break;                              /* frames only go up the stack */
        fp = rec[0];
    }
    return n;
}
static void write_fault(int fd, const W32Fault *f)
{
    char d[256]; uint64_t up[24]; int n = fault_frames(f, up, 24);
    dprintf(fd, "FAILED CODE (the instruction that failed, before any handler ran)\n");
    describe_host(d, sizeof d, f->pc); dprintf(fd, "  at %s\n", d);
    if (f->guest) dprintf(fd, "  %s of x86 address %08x\n", f->write ? "write" : "read", f->ga);
    else dprintf(fd, "  address %#llx\n", (unsigned long long)f->addr);
    dprintf(fd, "  called from:\n");
    for (int i = 0; i < n; i++) { describe_host(d, sizeof d, up[i]); dprintf(fd, "    %s\n", d); }
    dprintf(fd, "  processor registers (the game's x86 registers are among them):");
    for (int i = 0; i < 29; i++) dprintf(fd, "%sx%d %llx", i % 6 ? "  " : "\n    ", i, (unsigned long long)f->x[i]);
    dprintf(fd, "\n    fp %llx  lr %llx  sp %llx  pc %llx\n", (unsigned long long)f->fp, (unsigned long long)f->lr, (unsigned long long)f->sp, (unsigned long long)f->pc);
    dprintf(fd, "  instructions (the failing one marked):");      /* finds the place in another build of the same source */
    for (int i = -24; i < 8; i++) {
        uint32_t v; if (!safe_read((void *)(f->pc + 4 * (int64_t)i), &v, 4)) continue;
        dprintf(fd, "%s%s%08x", (i + 24) % 8 ? " " : "\n    ", i ? "" : ">", v);
    }
    dprintf(fd, "\n\n");
}
static void write_wait(int fd, ThreadInfo *t, uint64_t now)
{
    uint64_t since = t->wsince; double secs = since && since < now ? (now - since) / 1e9 : 0;   /* may change under us */
    switch (t->wkind) {
    case W_HANDLE: dprintf(fd, "    waiting on Windows handle %#x for %.1f s (timeout %s)\n", t->wobj, secs, t->wms == 0xffffffffu ? "none" : "set"); break;
    case W_CS: {
        uint32_t owner = 0, count = 0; g32(t->wobj + 12, &owner); g32(t->wobj + 8, &count);
        dprintf(fd, "    waiting for critical section %08x for %.1f s; held by Windows thread %#x (lock count %u)\n", t->wobj, secs, owner, count);
        break; }
    case W_SLEEP: dprintf(fd, "    in Sleep(%u ms)\n", t->wms); break;
    case W_MSG: dprintf(fd, "    waiting for window messages (idle)\n"); break;
    default: dprintf(fd, "    running\n");
    }
}
/* does the word look like the address after a call? (safe: guest code may be unreadable) */
static int after_call(uint32_t v)
{
    uint8_t b[6]; uint32_t f = image_of(v) ? nearest_fn(v) : 0;
    if (!f || v == f || v - f > 0x4000) return 0;
    return !safe_read(G_MEM + v - 6, b, 6) || b[1] == 0xe8 || b[0] == 0xff || b[3] == 0xff || b[4] == 0xff;
}
static void write_locks(int fd)
{
    uint32_t a, o, d; int at = 0, n = 0;
    while (w32_lock_held(&at, 0, &a, &o, &d)) {
        if (!n++) dprintf(fd, "\nLOCKS HELD (and the code that took each level, outermost first)\n");
        if (n > 16) { dprintf(fd, "  (more not listed)\n"); break; }
        dprintf(fd, "  critical section %08x: held %u deep by Windows thread %#x\n", a, d, o);
        uint32_t s[5], k = 0, pret = 0, pfrom = 0, same = 0, f0 = 0, f1 = 0;
        for (; k < d && w32_lock_site(at, k, s); k++) {       /* levels taken by the same code are folded, with the frames they span */
            uint32_t from = after_call(s[1]) ? s[1] : 0;      /* the word a wrapper function's own return address would be in */
            if (k && s[0] == pret && from == pfrom) { if (!same++) f0 = s[4]; f1 = s[4]; continue; }
            if (same) dprintf(fd, "    (and %u more the same, frames %u to %u)\n", same, f0, f1);
            same = 0; pret = s[0]; pfrom = from;
            char g[160]; describe_guest(g, sizeof g, s[0]); dprintf(fd, "    %u: %s, frame %u", k + 1, g, s[4]);
            const char *lead = "; maybe from"; for (int j = 1; j < 4; j++) if (after_call(s[j])) { dprintf(fd, "%s %08x", lead, s[j]); lead = ","; }
            dprintf(fd, "\n");
        }
        if (same) dprintf(fd, "    (and %u more the same, frames %u to %u)\n", same, f0, f1);
        if (k < d) dprintf(fd, "    (levels above %u not recorded)\n", k);
    }
}
int w32_crash_caught(void) { return nswallowed; }                         /* how many different errors the game caught itself */
static void write_swallowed(int fd)
{
    int n = nswallowed; if (!n) return;
    dprintf(fd, "\nERRORS SWALLOWED (caught by the game's own handlers, which carried on)\n");
    for (int k = 0; k < n; k++) {
        const Swallowed *s = &swallowed[k]; char d[256];
        if (s->pc) describe_host(d, sizeof d, s->pc); else describe_guest(d, sizeof d, s->addr);
        dprintf(fd, "  error %08x in %s; %d time%s, frames %u to %u, %s\n", s->code, d, s->count, s->count == 1 ? "" : "s", s->first, s->last, s->thread);
        dprintf(fd, "    carried on at x86 %08x", s->target);
        if (s->pc) dprintf(fd, "; %s %s of x86 address %08x", s->count == 1 ? "it was a" : "the last was a", s->info[0] ? "write" : "read", s->info[1]);
        if (s->nested) dprintf(fd, "; %d inside the handler of another error", s->nested);
        if (s->lock) dprintf(fd, "; critical section %08x was held (%u deep)", s->lock, s->depth);
        dprintf(fd, "\n");
    }
    if (swallowed_dropped) dprintf(fd, "  (%d earlier ones not listed)\n", swallowed_dropped);
}
static void write_calls(int fd, ThreadInfo *t)
{
    uint32_t end = t->rpos, n = end < 32 ? end : 32; if (!n) return;   /* a snapshot: the thread may still be running */
    uint16_t ring[32]; memcpy(ring, t->ring, sizeof ring);
    const char *w32_thunk_name(uint32_t index);
    dprintf(fd, "    last Windows calls (oldest first):");
    const char *prev = 0; int rep = 0, col = 0;
    for (uint32_t k = 0; k <= n; k++) {                   /* runs of the same call are folded: "Sleep x12" */
        const char *nm = k < n ? w32_thunk_name(ring[(end - n + k) & 31]) : 0;
        if (prev && nm && !strcmp(nm, prev)) { rep++; continue; }
        if (prev) { dprintf(fd, "%s %s", col++ % 4 ? "," : "\n      ", prev); if (rep > 1) dprintf(fd, " x%d", rep); }
        prev = nm; rep = 1;
    }
    dprintf(fd, "\n");
}
static void sysstr(const char *name, char *out, size_t cap) { size_t n = cap; if (sysctlbyname(name, out, &n, 0, 0)) snprintf(out, cap, "?"); }

/* Writes a report and returns its path. kind: "crash", "hang". */
const char *w32_crash_report(const char *kind, const char *reason, Ctx *c, uint32_t guest_pc)
{
    if (!inited || writing) return 0;
    writing = 1;
    time_t tt = time(0); struct tm tm; localtime_r(&tt, &tm);
    char stamp[32]; strftime(stamp, sizeof stamp, "%Y-%m-%d_%H-%M-%S", &tm);
    snprintf(last_report, sizeof last_report, "%s/%s-%s.txt", report_dir, kind, stamp);
    int fd = open(last_report, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (fd < 0) { writing = 0; return 0; }
    collect_stacks();
    uint64_t now = now_ns();
    char when[64]; strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S %Z", &tm);
    int hang = !strcmp(kind, "hang");
    dprintf(fd, "Dungeon Siege Native - %s report\n%s\n\n", hang ? "not responding" : "crash", when);
    dprintf(fd, "WHAT HAPPENED\n  %s\n", reason);
    const W32Fault *fault = hang ? 0 : w32_fault;
    if (fault) {
        char d[256]; describe_host(d, sizeof d, fault->pc);
        dprintf(fd, "  failed in: %s", d);
        if (fault->guest) dprintf(fd, ", %s of x86 address %08x", fault->write ? "write" : "read", fault->ga);
        dprintf(fd, "\n");
    }
    if (guest_pc && !(fault && fault->ga == guest_pc)) { char d[160]; describe_guest(d, sizeof d, guest_pc); dprintf(fd, "  where: %s\n", d); }
    dprintf(fd, "  %.0f s after launch; %llu frames presented (last %.1f s ago); messages last pumped %.1f s ago\n\n",
            (now - t_start) / 1e9, (unsigned long long)hb_count[0], hb[0] ? (now - hb[0]) / 1e9 : -1.0, hb[1] ? (now - hb[1]) / 1e9 : -1.0);

    char os[64], osb[64], model[64]; uint64_t mem = 0; size_t ms = sizeof mem;
    sysstr("kern.osproductversion", os, sizeof os); sysstr("kern.osversion", osb, sizeof osb); sysstr("hw.model", model, sizeof model);
    sysctlbyname("hw.memsize", &mem, &ms, 0, 0);
    extern int w32_screen_w, w32_screen_h; extern double w32_screen_scale; void dsr_mode_size(uint32_t *, uint32_t *);
    uint32_t mw = 0, mh = 0; dsr_mode_size(&mw, &mh);
    dprintf(fd, "SYSTEM\n  build %s; macOS %s (%s); %s, %.0f GB; screen %dx%d @%.0fx; game display mode %ux%u\n",
            build_id, os, osb, model, mem / 1073741824.0, w32_screen_w, w32_screen_h, w32_screen_scale, mw, mh);
    dprintf(fd, "  compiled with %s\n", __clang_version__);
    dprintf(fd, "  settings:");
    extern char **environ; int any = 0;
    for (char **e = environ; *e; e++) if (!strncmp(*e, "DS_", 3) || !strncmp(*e, "W32_", 4) || !strncmp(*e, "DSR_", 4)) { dprintf(fd, " %s", *e); any = 1; }
    dprintf(fd, "%s\n\n", any ? "" : " (defaults)");

    if (fault) write_fault(fd, fault);
    if (c) {
        dprintf(fd, "GAME REGISTERS (x86, thread that failed%s)\n  eax %08x ebx %08x ecx %08x edx %08x esi %08x edi %08x ebp %08x esp %08x\n",
                fault ? ": as last stored, maybe by its exception handler" : "",
                c->eax, c->ebx, c->ecx, c->edx, c->esi, c->edi, c->ebp, c->esp);
        dprintf(fd, "  stack (code addresses annotated):\n");
        for (int i = 0; i < 64; i++) {
            uint32_t v; if (!g32(c->esp + 4u * (uint32_t)i, &v)) { dprintf(fd, "    [esp+%02x] (unreadable)\n", 4 * i); break; }
            char d[160] = ""; if (image_of(v) && nearest_fn(v) && v - nearest_fn(v) < 0x4000) describe_guest(d, sizeof d, v);
            dprintf(fd, "    [esp+%02x] %08x  %s\n", 4 * i, v, d);
        }
        dprintf(fd, "\n");
    }

    dprintf(fd, "THREADS (the one that failed or is stuck is usually the game main thread)\n");
    for (int k = 0; k < 256; k++) {
        ThreadInfo *t = &threads[k]; if (!t->used) continue;
        Ctx *tc = t->ctxp ? *t->ctxp : 0; uint32_t tid = 0;
        if (tc && tc->fs_base) g32(tc->fs_base + 0x24, &tid);
        dprintf(fd, "  [%s]\n", t->name);
        if (tid) dprintf(fd, "    Windows thread id %#x%s\n", tid, t == w32_ti ? " (this thread wrote the report)" : "");
        write_wait(fd, t, now);
        write_stack(fd, t);
        write_calls(fd, t);
    }
    write_locks(fd);
    write_swallowed(fd);
    dprintf(fd, "\nLOADED GAME CODE\n");
    for (unsigned k = 0; k < rt_images_n; k++) dprintf(fd, "  %08x  %s\n", rt_images[k].base, *rt_images[k].name ? rt_images[k].name : "DungeonSiege.exe");

    /* for developers: host addresses, to map onto exact x86 instructions with tools/symbolize-report.py (atos) */
    const struct mach_header *mh0 = 0; intptr_t slide = 0;
    for (uint32_t i = 0; i < _dyld_image_count(); i++) if (strstr(_dyld_get_image_name(i), "DungeonSiegeNative")) { mh0 = _dyld_get_image_header(i); slide = _dyld_get_image_vmaddr_slide(i); break; }
    dprintf(fd, "\nHOST ADDRESSES (load address %p, slide %#lx)\n", (void *)mh0, (long)slide);
    if (fault) {
        uint64_t up[24]; int n = fault_frames(fault, up, 24);
        dprintf(fd, "  failed code: %#llx", (unsigned long long)fault->pc); for (int i = 0; i < n; i++) dprintf(fd, " %#llx", (unsigned long long)up[i]); dprintf(fd, "\n");
    }
    for (int k = 0; k < 256; k++) {
        ThreadInfo *t = &threads[k]; if (!t->used || !t->nbt) continue;
        dprintf(fd, "  %s:", t->name); for (int i = 0; i < t->nbt && i < 40; i++) dprintf(fd, " %p", t->bt[i]); dprintf(fd, "\n");
    }

    int lf = open(log_path, O_RDONLY);                       /* the end of the log */
    if (lf >= 0) {
        off_t end = lseek(lf, 0, SEEK_END), from = end > 12000 ? end - 12000 : 0; static char buf[12001];
        lseek(lf, from, SEEK_SET); ssize_t n = read(lf, buf, 12000); close(lf);
        if (n > 0) {
            buf[n] = 0; char *p = buf; if (from) { char *nl = strchr(p, '\n'); if (nl) p = nl + 1; }
            dprintf(fd, "\nLOG (end of %s)\n%s\n", log_path, p);
        }
    }
    close(fd);
    fprintf(stderr, "DungeonSiegeNative: %s report written to %s\n", kind, last_report);
    last_written = now_ns(); writing = 0;
    return last_report;
}
const char *w32_crash_last_path(void) { return last_report[0] ? last_report : 0; }

/* rt.c: a fault in game code (called before it is turned into "game ended") */
void rt_fault_hook(Ctx *c, uint32_t pc, const char *what)
{
    if (!inited) return;
    char r[300]; snprintf(r, sizeof r, "The game's code stopped: %s.", what);
    w32_crash_report("crash", r, c, pc);
}

/* ---- signals: runtime or host crashes ---- */
static void crash_signal(int sig, siginfo_t *si, void *uc)
{
    static volatile int in; if (in++) { signal(sig, SIG_DFL); raise(sig); return; }
    if (now_ns() - last_written > 3000000000ull) {          /* not already explained by a report just written */
        extern __thread const char *fault_what;
        char r[300];
        if (sig == SIGABRT) snprintf(r, sizeof r, "The program stopped itself (abort)%s%s.", fault_what ? ": " : "", fault_what ? fault_what : "");
        else snprintf(r, sizeof r, "The macOS side of the program crashed: %s at address %p.", strsignal(sig), si ? si->si_addr : 0);
        W32Fault here; if (sig != SIGABRT && uc && !w32_fault) { w32_fault_state(&here, uc, si ? si->si_addr : 0); w32_fault = &here; }
        w32_crash_report("crash", r, w32_cur_ctx, 0);
    }
    signal(sig, SIG_DFL); raise(sig);
}
void w32_crash_signal_from_seh(int sig, siginfo_t *si, void *uc) { crash_signal(sig, si, uc); }   /* seh.c: faults that are not the game's */
void w32_crash_runtime_fault(Ctx *c, const char *what)
{
    char r[300]; snprintf(r, sizeof r, "The runtime (not the game's code) crashed: %s.", what);
    w32_crash_report("crash", r, c, 0);
}

/* ---- the watchdog ---- */
/* seconds since a sign of life at `t`; one newer than `now` (it came after the clock was read) is 0 seconds old */
static double age(uint64_t now, uint64_t t) { return now > t ? (now - t) / 1e9 : 0; }
static void *watchdog(void *arg)
{
    (void)arg; w32_crash_thread("crash watchdog");
    const char *e = getenv("DS_HANG_SECONDS"); double limit = e ? atof(e) : 20;
    char hang_path[1300] = ""; uint64_t hang_since = 0; int ui_reported = 0;
    for (;;) {
        sleep(1);
        if (limit <= 0 || modal) continue;
        uint64_t now = now_ns();
        int started = hb_count[0] > 0;
        double frame_age = age(now, hb[0]), pump_age = age(now, hb[1]), ui_age = hb[2] ? age(now, hb[2]) : 0;
        int stuck = started && frame_age > limit && pump_age > limit;
        if (stuck && !hang_since) {
            hang_since = hb[0] > hb[1] ? hb[0] : hb[1];            /* the last sign of life */
            char r[300]; snprintf(r, sizeof r, "The game stopped responding: no frame for %.0f s and no window messages handled for %.0f s.", frame_age, pump_age);
            const char *p = w32_crash_report("hang", r, 0, 0); snprintf(hang_path, sizeof hang_path, "%s", p ? p : "");
        } else if (!stuck && hang_since) {
            double secs = (now - hang_since) / 1e9;
            int fd = open(hang_path, O_WRONLY | O_APPEND);
            if (fd >= 0) { dprintf(fd, "\nRECOVERED: the game responded again after about %.0f s.\n", secs); close(fd); }
            char np[1400]; const char *b = strrchr(hang_path, '/');
            if (b) { snprintf(np, sizeof np, "%.*s/hang-recovered-%s", (int)(b - hang_path), hang_path, b + 6); rename(hang_path, np); }
            fprintf(stderr, "DungeonSiegeNative: the game responded again after %.0f s\n", secs);
            hang_since = 0;
        }
        double shown_age = hb[3] ? age(now, hb[3]) : 0;     /* the game draws, but nothing reaches the screen */
        static int shown_reported;
        if (started && frame_age < 2 && shown_age > limit && !shown_reported) {
            shown_reported = 1;
            char r[200]; snprintf(r, sizeof r, "The game is running but nothing has been shown on screen for %.0f s (the display path is stuck).", shown_age);
            w32_crash_report("hang", r, 0, 0);
        }
        if (shown_age < 2) shown_reported = 0;
        if (ui_age > 10 && !ui_reported) { ui_reported = 1; w32_crash_report("hang", "The macOS window (UI thread) stopped responding for 10 s.", 0, 0); }
        if (ui_age < 2) ui_reported = 0;
    }
    return 0;
}

void w32_crash_init(const char *data_dir, const char *build)
{
    snprintf(report_dir, sizeof report_dir, "%s/CrashReports", data_dir); mkdir(report_dir, 0755);
    if (getenv("DS_LOG_FILE")) snprintf(log_path, sizeof log_path, "%s", getenv("DS_LOG_FILE"));   /* the launcher's (Nightly has its own) */
    else snprintf(log_path, sizeof log_path, "%s/DungeonSiegeNative.log", data_dir);
    snprintf(build_id, sizeof build_id, "%s", build ? build : "?");
    pthread_key_create(&tkey, on_thread_exit);
    pthread_mutex_lock(&tlock); for (int k = 0; k < 256; k++) if (threads[k].used && threads[k].pt == pthread_self()) pthread_setspecific(tkey, &threads[k]); pthread_mutex_unlock(&tlock);
    t_start = now_ns(); inited = 1;
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_sigaction = crash_signal; sa.sa_flags = SA_SIGINFO | SA_ONSTACK; sigemptyset(&sa.sa_mask);
    sigaction(SIGABRT, &sa, 0); sigaction(SIGILL, &sa, 0); sigaction(SIGFPE, &sa, 0); sigaction(SIGTRAP, &sa, 0);
    pthread_t t; pthread_create(&t, 0, watchdog, 0); pthread_detach(t);
}
/* Ctrl-T / kill -INFO: a report on demand (also printed to the log) */
static void on_info(int sig) { (void)sig; w32_crash_report("snapshot", "Requested (Ctrl-T / SIGINFO): the state of every thread.", 0, 0); }
void w32_dbg_on_siginfo(void) { signal(SIGINFO, on_info); }
void w32_dbg_dump_threads(void) { w32_crash_report("snapshot", "Requested: the state of every thread.", 0, 0); }
