/* Many files open at once: an app opened from the Finder starts with a limit of 256 open files. runtime_regressions_macos.py starts this test under that limit; the
 * runtime raises it, and 600 files opened through CreateFileA all stay open. The link fixture (guest memory, stubs) is
 * the thread lifecycle test's. */
#define main thread_lifecycle_main
#include "thread_lifecycle_test.c"
#undef main
#include <sys/resource.h>
#include <sys/stat.h>
extern char w32_drive_c[1024], w32_game_overlay[1024], w32_game_dir[1024];
void imp_kernel32_CreateFileA(Ctx *), imp_kernel32_CloseHandle(Ctx *), imp_kernel32_ReadFile(Ctx *), imp_kernel32_WriteFile(Ctx *);
static uint32_t str_at;
static uint32_t gstr(const char *s) { static uint32_t off; uint32_t a = str_at + off; strcpy((char *)G_MEM + a, s); off += (uint32_t)strlen(s) + 1; return a; }
static uint32_t call(Ctx *c, void (*f)(Ctx *), int n, const uint32_t *a)
{
    c->esp = sp; memset(G_MEM + sp, 0, 64); for (int k = 0; k < n; k++) rt_w32(G_MEM, sp + 4 + 4 * k, a[k]);
    f(c); return c->eax;
}
#define CALL(c, f, ...) call(c, f, (int)(sizeof((uint32_t[]){__VA_ARGS__}) / 4), (uint32_t[]){__VA_ARGS__})
enum { FILES = 600 };
int main(void)
{
    struct rlimit r; assert(!getrlimit(RLIMIT_NOFILE, &r));
    if (getenv("FILE_LIMIT_STARTED")) fprintf(stderr, "file_limit: started at %s, now %llu\n", getenv("FILE_LIMIT_STARTED"), (unsigned long long)r.rlim_cur);
    G_MEM = mmap(0, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0); assert(G_MEM != MAP_FAILED);
    w32_process_heap = heap_create(0, 0); sp = vm_alloc(0, 1 << 20, 0x3000, 4); str_at = vm_alloc(0, 1 << 16, 0x3000, 4);
    Ctx c = {.fs_base = w32_new_thread_teb(sp, sp + (1 << 20))};
    char root[] = "/tmp/native-file-limit-XXXXXX"; assert(mkdtemp(root));
    snprintf(w32_game_dir, 1024, "%s/game-files", root); snprintf(w32_game_overlay, 1024, "%s/game", root); snprintf(w32_drive_c, 1024, "%s/drive_c", root);
    assert(!mkdir(w32_game_dir, 0700) && !mkdir(w32_game_overlay, 0700) && !mkdir(w32_drive_c, 0700));

    static uint32_t h[FILES]; char name[64];
    for (int k = 0; k < FILES; k++) {                                       /* CREATE_ALWAYS, all kept open */
        snprintf(name, sizeof name, "C:\\f%03d.txt", k);
        h[k] = CALL(&c, imp_kernel32_CreateFileA, gstr(name), 0xc0000000u, 7, 0, 2, 0x80, 0);
        if (h[k] == 0xffffffffu) { fprintf(stderr, "file_limit: CreateFileA failed at file %d (open-file limit %llu)\n", k, (unsigned long long)r.rlim_cur); return 1; }
    }
    /* an OVERLAPPED gives the offset, and the handle's pointer goes on from there */
    uint32_t b = gstr("0123456789"), n = gstr("xxxx"), ov = vm_alloc(0, 4096, 0x3000, 4);
    assert(CALL(&c, imp_kernel32_WriteFile, h[0], b, 10, n, 0) == 1 && rt_r32(G_MEM, n) == 10);
    rt_w32(G_MEM, ov + 8, 4); memset(G_MEM + b, 0, 10);
    assert(CALL(&c, imp_kernel32_ReadFile, h[0], b, 3, n, ov) == 1 && rt_r32(G_MEM, n) == 3 && !memcmp(G_MEM + b, "456", 3) && rt_r32(G_MEM, ov + 4) == 3);
    assert(CALL(&c, imp_kernel32_ReadFile, h[0], b, 8, n, 0) == 1 && rt_r32(G_MEM, n) == 3 && !memcmp(G_MEM + b, "789", 3));
    for (int k = 0; k < FILES; k++) assert(CALL(&c, imp_kernel32_CloseHandle, h[k]) == 1);
    for (int k = 0; k < FILES; k++) { char p[1200]; snprintf(p, sizeof p, "%s/f%03d.txt", w32_drive_c, k); unlink(p); }
    rmdir(w32_drive_c); rmdir(w32_game_overlay); rmdir(w32_game_dir); rmdir(root);
    puts("file_limit: 600 files open at once through CreateFileA; reads at an OVERLAPPED's offset");
    return 0;
}
