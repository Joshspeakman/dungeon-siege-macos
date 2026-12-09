/* CloseHandle racing waits and signals on the same handle: one thread creates and closes events and mutexes while
 * others wait on, signal, reset, release and duplicate whatever handle is current, and others open and close named
 * objects. Under ASan a lookup that outlives the object it found is a use-after-free; the named list must
 * stay consistent (one object per name, gone once its last handle closes). The link fixture (guest memory, stubs) is
 * the thread lifecycle test's. */
#define main thread_lifecycle_main
#include "thread_lifecycle_test.c"
#undef main
#include <pthread.h>
#include <time.h>
void imp_kernel32_CreateEventA(Ctx *), imp_kernel32_CreateMutexA(Ctx *), imp_kernel32_OpenMutexA(Ctx *),
     imp_kernel32_SetEvent(Ctx *), imp_kernel32_ResetEvent(Ctx *), imp_kernel32_ReleaseMutex(Ctx *),
     imp_kernel32_DuplicateHandle(Ctx *), imp_kernel32_CloseHandle(Ctx *), imp_kernel32_GetLastError(Ctx *);
int w32_event_set(uint32_t h);
static uint32_t names;                                 /* guest strings: "race-e", "race-m" */
static _Atomic uint32_t current[2];                    /* the event and mutex handles in use now (0: none) */
static atomic_int stop; static atomic_ulong waits, signals, named_ops, closes;
typedef struct { Ctx c; uint32_t sp; } T;
static void tnew(T *t) { t->sp = vm_alloc(0, 1 << 16, 0x3000, 4); assert(t->sp); t->c = (Ctx){.fs_base = w32_new_thread_teb(t->sp, t->sp + (1 << 16))}; assert(t->c.fs_base); }
static uint32_t call(T *t, void (*f)(Ctx *), uint32_t a, uint32_t b, uint32_t d, uint32_t e)
{
    uint32_t s = t->sp + (1 << 15); t->c.esp = s; memset(G_MEM + s, 0, 64);
    rt_w32(G_MEM, s + 4, a); rt_w32(G_MEM, s + 8, b); rt_w32(G_MEM, s + 12, d); rt_w32(G_MEM, s + 16, e); f(&t->c); return t->c.eax;
}
static uint32_t dup_handle(T *t, uint32_t h)
{
    uint32_t s = t->sp + (1 << 15), out = s + 100; t->c.esp = s; memset(G_MEM + s, 0, 128);
    rt_w32(G_MEM, s + 4, 0xffffffffu); rt_w32(G_MEM, s + 8, h); rt_w32(G_MEM, s + 12, 0xffffffffu); rt_w32(G_MEM, s + 16, out);
    imp_kernel32_DuplicateHandle(&t->c); return t->c.eax ? rt_r32(G_MEM, out) : 0;
}
static void *maker(void *p)                            /* creates and closes the objects the others use */
{
    T t; tnew(&t); (void)p; unsigned n = 0;
    while (!stop) {
        int k = n++ % 2;
        uint32_t h = k == 0 ? call(&t, imp_kernel32_CreateEventA, 0, n & 1, 0, 0) : call(&t, imp_kernel32_CreateMutexA, 0, 0, 0, 0);
        assert(h); current[k] = h;
        for (volatile int spin = 0; spin < (int)(n % 64); spin++) {}
        current[k] = 0; assert(call(&t, imp_kernel32_CloseHandle, h, 0, 0, 0) == 1); closes++;
    }
    return 0;
}
static void *waiter(void *p)
{
    T t; tnew(&t); (void)p; unsigned n = 0;
    while (!stop) {
        uint32_t h = current[n++ % 2]; if (!h) continue;
        int r = w32_wait_one(&t.c, h, n & 7 ? 0 : 1);    /* mostly polls, sometimes waits a millisecond */
        assert(r == 0 || r == 0x102 || r == -1);
        waits++;
    }
    return 0;
}
static void *signaller(void *p)
{
    T t; tnew(&t); (void)p; unsigned n = 0;
    while (!stop) {
        uint32_t e = current[0], m = current[1];
        switch (n++ % 5) {
        case 0: if (e) call(&t, imp_kernel32_SetEvent, e, 0, 0, 0); break;
        case 1: if (e) call(&t, imp_kernel32_ResetEvent, e, 0, 0, 0); break;
        case 2: if (e) w32_event_set(e); break;
        case 3: if (m) call(&t, imp_kernel32_ReleaseMutex, m, 0, 0, 0); break;
        case 4: if (e) { uint32_t d = dup_handle(&t, e); if (d) call(&t, imp_kernel32_CloseHandle, d, 0, 0, 0); } break;
        }
        signals++;
    }
    return 0;
}
static void *namer(void *p)                            /* opens and closes named objects: same name, same object */
{
    T t; tnew(&t); (void)p;
    while (!stop) {
        uint32_t a = call(&t, imp_kernel32_CreateEventA, 0, 1, 0, names), b = call(&t, imp_kernel32_CreateEventA, 0, 1, 0, names);
        assert(a && a == b && call(&t, imp_kernel32_GetLastError, 0, 0, 0, 0) == 183);
        uint32_t m = call(&t, imp_kernel32_CreateMutexA, 0, 0, names + 8, 0), o = call(&t, imp_kernel32_OpenMutexA, 0x1f0001, 0, names + 8, 0);
        assert(m && (o == m || o == 0));               /* (another namer may have closed its own reference in between: still m) */
        if (o) call(&t, imp_kernel32_CloseHandle, o, 0, 0, 0);
        call(&t, imp_kernel32_CloseHandle, m, 0, 0, 0);
        call(&t, imp_kernel32_CloseHandle, b, 0, 0, 0); call(&t, imp_kernel32_CloseHandle, a, 0, 0, 0);
        named_ops++;
    }
    return 0;
}
int main(void)
{
    G_MEM = mmap(0, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0); assert(G_MEM != MAP_FAILED);
    w32_process_heap = heap_create(0, 0); names = vm_alloc(0, 4096, 0x3000, 4); assert(names);
    strcpy((char *)G_MEM + names, "race-e"); strcpy((char *)G_MEM + names + 8, "race-m");
    void *(*role[])(void *) = {maker, waiter, waiter, waiter, signaller, signaller, namer, namer};
    pthread_t th[8]; for (int k = 0; k < 8; k++) assert(!pthread_create(&th[k], 0, role[k], 0));
    const char *s = getenv("HANDLE_RACE_SECONDS"); struct timespec d = {s ? atoi(s) : 3, 0}; nanosleep(&d, 0);
    stop = 1; for (int k = 0; k < 8; k++) pthread_join(th[k], 0);
    /* afterwards: each name is gone with its last handle, so a new object of that name is a fresh one */
    T t; tnew(&t);
    uint32_t e = call(&t, imp_kernel32_CreateEventA, 0, 1, 0, names); assert(e && call(&t, imp_kernel32_GetLastError, 0, 0, 0, 0) == 0);
    assert(call(&t, imp_kernel32_OpenMutexA, 0x1f0001, 0, names + 8, 0) == 0);
    call(&t, imp_kernel32_CloseHandle, e, 0, 0, 0);
    assert(closes > 1000 && waits > 1000 && signals > 1000 && named_ops > 100);
    printf("handle_race: %lu closes against %lu waits, %lu signals and %lu named opens: no use after free, names consistent\n",
           (unsigned long)closes, (unsigned long)waits, (unsigned long)signals, (unsigned long)named_ops);
}
