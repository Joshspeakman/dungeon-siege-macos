/* Errors the game handles itself and carries on from (seh.c, crash.c), with small stand-in guest functions:
 * - one swallowed inside the handler of another leaves the outer one in progress: the next error still gets its record
 *   where the first one did, inside the exception stack;
 * - the same out of a real memory fault, inside the handler that is loading a page (w32_fault still names the outer fault),
 *   and inside a handler that is only cleaning up for another error;
 * - a report lists each with its code, how often it happened and the lock the thread held, and for a lock still held,
 *   the code that took it at each level.
 * Uses the whole runtime: run by tests/freeze_report_test.sh. */
#include "w32.h"
#undef NDEBUG
#include <assert.h>
#include <setjmp.h>
#include <sys/mman.h>
#include <unistd.h>
void imp_kernel32_RaiseException(Ctx *), imp_kernel32_RtlUnwind(Ctx *);
void imp_kernel32_EnterCriticalSection(Ctx *), imp_kernel32_LeaveCriticalSection(Ctx *);
void w32_crash_heartbeat(int); void w32_crash_init(const char *, const char *); const char *w32_crash_report(const char *, const char *, Ctx *, uint32_t);
void w32_seh_init(void), vm_register(uint32_t, uint32_t, uint32_t); extern int w32_protect_memory;
extern __thread Ctx *w32_cur_ctx; extern uint32_t w32_new_thread_teb(uint32_t, uint32_t);

enum { SWALLOW = 0x401000, OUTER = 0x402000, LANDING = 0x403000, PASS = 0x404000, CLEANUP = 0x406000, PAGER = 0x407000 };
enum { RAISE, READ, RAISE_WITH_CLEANUP };
static uint32_t first_rec, last_rec, nest, reserved;
/* named like recompiled code, so its faults count as the game's */
__attribute__((noinline)) void f_test_read(Ctx *c, uint32_t a) { (void)c; (void)*(volatile uint8_t *)(G_MEM + a); }

static void raise_error(Ctx *c, uint32_t code)
{
    c->esp -= 20; rt_w32(G_MEM, c->esp, 0x405010); rt_w32(G_MEM, c->esp + 4, code); rt_w32(G_MEM, c->esp + 8, 0);
    rt_w32(G_MEM, c->esp + 12, 0); rt_w32(G_MEM, c->esp + 16, 0); imp_kernel32_RaiseException(c);
}
/* an exception handler that takes the error: unwinds to its own frame and goes on at LANDING, as _except_handler3 does */
static void f_swallow(Ctx *c)
{
    uint32_t frame = rt_r32(G_MEM, c->esp + 8);
    last_rec = rt_r32(G_MEM, c->esp + 4); if (!first_rec) first_rec = last_rec;
    c->esp -= 20; rt_w32(G_MEM, c->esp, 0); rt_w32(G_MEM, c->esp + 4, frame); rt_w32(G_MEM, c->esp + 8, 0);
    rt_w32(G_MEM, c->esp + 12, 0); rt_w32(G_MEM, c->esp + 16, 0); imp_kernel32_RtlUnwind(c);
    rt_call(c, LANDING); abort();
}
/* raise `code` (or read that address) under a frame whose handler swallows the error */
static void swallow(Ctx *c, uint32_t code, int how)
{
    static const uint32_t handlers[] = {LANDING, 0};
    uint32_t esp = c->esp, prev = rt_r32(G_MEM, c->fs_base); RtSehPad pad;
    c->esp -= 8; rt_w32(G_MEM, c->esp, prev); rt_w32(G_MEM, c->esp + 4, SWALLOW); rt_w32(G_MEM, c->fs_base, c->esp);
    pad.frame = c->esp; pad.handlers = handlers; pad.c = c; rt_seh_push(&pad);
    if (!_setjmp(pad.jb)) {
        if (how == RAISE_WITH_CLEANUP) { uint32_t up = c->esp; c->esp -= 8; rt_w32(G_MEM, c->esp, up); rt_w32(G_MEM, c->esp + 4, CLEANUP); rt_w32(G_MEM, c->fs_base, c->esp); }
        if (how == READ) f_test_read(c, code); else raise_error(c, code);
        abort();
    }
    rt_seh_pop(&pad); rt_w32(G_MEM, c->fs_base, prev); c->esp = esp;
}
static void swallowed(Ctx *c, uint32_t code) { swallow(c, code, RAISE); }
/* a handler that answers "continue" (as the game's archive reader does), after an error of its own that it swallows */
static void f_outer(Ctx *c) { Ctx in = *c; in.esp -= 64; if (nest) swallowed(&in, 0xe0000002u); c->eax = 0; c->esp += 4; }
/* one that acts only when it is asked to clean up, and swallows an error of its own there */
static void f_cleanup(Ctx *c)
{
    static int once; uint32_t rec = rt_r32(G_MEM, c->esp + 4);
    if ((rt_r32(G_MEM, rec + 4) & 2) && !once++) { Ctx in = *c; in.esp -= 64; swallowed(&in, 0xe0000005u); }
    c->eax = 1; c->esp += 4;
}
/* the game's archive reader in small: commits the page and answers "continue", after two swallowed errors */
static void f_pager(Ctx *c)
{
    uint32_t rec = rt_r32(G_MEM, c->esp + 4), addr = rt_r32(G_MEM, rec + 24); W32Fault *outer = w32_fault; Ctx in = *c; in.esp -= 64;
    assert(outer && outer->ga == addr);
    swallow(&in, reserved + 0x20000, READ); assert(w32_fault == outer);
    swallowed(&in, 0xe0000007u); assert(w32_fault == outer);
    vm_alloc(addr & ~0xfffu, 0x1000, 0x1000, 4); c->eax = 0; c->esp += 4;
}
static void f_none(Ctx *c) { (void)c; abort(); }
const struct rt_fn { uint32_t addr; GuestFn fn; } rt_fntab[] = {{SWALLOW, f_swallow}, {OUTER, f_outer}, {LANDING, f_none}, {PASS, f_none}, {0x405000, f_none}, {CLEANUP, f_cleanup}, {PAGER, f_pager}};
const unsigned rt_fntab_n = 7;
const struct rt_image { const char *name; uint32_t base, imp_first, imp_count; } rt_images[1] = {{"", 0x400000, 0, 0}}; const unsigned rt_images_n = 1;
const struct rt_imp { uint32_t iat; const char *name; } rt_imptab[1] = {{0, "kernel32!Sleep"}}; const unsigned rt_imptab_n = 1;

static void lock(Ctx *c, uint32_t cs, uint32_t from, int enter)
{
    c->esp -= 8; rt_w32(G_MEM, c->esp, from); rt_w32(G_MEM, c->esp + 4, cs);
    if (enter) imp_kernel32_EnterCriticalSection(c); else imp_kernel32_LeaveCriticalSection(c);
}
int main(int argc, char **argv)
{
    G_MEM = mmap(0, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0); assert(G_MEM != MAP_FAILED);
    w32_protect_memory = 1; mprotect(G_MEM, 1ull << 32, PROT_NONE); w32_seh_init(); vm_register(PEB_ADDR, 0x10000, 0x20000); vm_register(TEB_BASE, MAX_THREADS * 0x2000, 0x20000);
    w32_process_heap = heap_create(0, 0); uint32_t stack = vm_alloc(0, 1 << 20, 0x3000, 4), cs = vm_alloc(0, 4096, 0x3000, 4);
    Ctx c = {.fs_base = w32_new_thread_teb(stack, stack + (1 << 20))}; c.esp = stack + (1 << 20) - 4096; w32_cur_ctx = &c;
    rt_w32(G_MEM, c.fs_base, 0xffffffffu); reserved = vm_alloc(0, 0x40000, 0x2000, 1); assert(reserved);

    swallowed(&c, 0xe0000001u);                                       /* where a first error's record goes */
    uint32_t prev = rt_r32(G_MEM, c.fs_base), esp = c.esp;
    for (nest = 0; nest < 2; nest++) for (int k = 0; k < 3; k++) {    /* handled by "continue", without and with one swallowed inside */
        c.esp = esp - 8; rt_w32(G_MEM, c.esp, prev); rt_w32(G_MEM, c.esp + 4, OUTER); rt_w32(G_MEM, c.fs_base, c.esp);
        raise_error(&c, 0xe0000003u);
        rt_w32(G_MEM, c.fs_base, prev); c.esp = esp;
    }
    swallowed(&c, 0xe0000001u);
    printf("exception record: first at %08x, last at %08x\n", first_rec, last_rec);
    if (last_rec != first_rec) { printf("FAIL: the exception stack moved by %d bytes\n", (int)(last_rec - first_rec)); return 1; }

    swallow(&c, reserved, READ); assert(!w32_fault);                  /* out of the signal handler */
    c.esp = esp - 8; rt_w32(G_MEM, c.esp, prev); rt_w32(G_MEM, c.esp + 4, PAGER); rt_w32(G_MEM, c.fs_base, c.esp);
    f_test_read(&c, reserved + 0x8000); assert(!w32_fault);
    rt_w32(G_MEM, c.fs_base, prev); c.esp = esp;
    swallow(&c, 0xe0000004u, RAISE_WITH_CLEANUP);
    swallowed(&c, 0xe0000001u); assert(last_rec == first_rec);
    puts("exception record: the same after memory faults and clean-up handlers");
    if (argc < 2) return 0;

    w32_crash_init(argv[1], "test");
    void w32_crash_thread(const char *); w32_crash_thread("game main thread");
    for (int k = 0; k < 40; k++) { lock(&c, cs, 0x404020, 1); lock(&c, cs, 0x404030, 0); }              /* paired: leaves no trace */
    lock(&c, cs, 0x404040, 1); lock(&c, cs, 0x404050, 1); lock(&c, cs, 0x404060, 1);
    lock(&c, cs, 0x404070, 0);                                                                         /* the third is let go */
    for (int k = 0; k < 5; k++) swallowed(&c, 0xc0000094u);
    swallowed(&c, 0x406d1388u);                                                                        /* naming a thread: not an error */
    for (int k = 0; k < 30; k++) { w32_crash_heartbeat(0); lock(&c, cs, 0x404080, 1); }                  /* one a frame */
    if (argc > 2) for (uint32_t k = 0; k < 40; k++) { w32_crash_heartbeat(0); swallowed(&c, 0xe0010000u + k); }   /* more kinds than the list holds */
    const char *p = w32_crash_report("hang", "test", 0, 0); assert(p); puts(p);
    return 0;
}
