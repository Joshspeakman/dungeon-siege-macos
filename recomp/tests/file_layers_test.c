/* The game folder seen through the overlay, on a stand-in game folder in a temporary directory:
 * - a copy-up is whole or not there (no cut-off file hiding the original, no temporary file left behind);
 * - a game file the game deletes stays deleted (listings too) until it is made again, and the game folder is untouched;
 * - file mappings live while a handle or a view has them, names included, and views are checked against their size.
 * The link fixture (guest memory, stubs) is the thread lifecycle test's. */
#define main thread_lifecycle_main
#include "thread_lifecycle_test.c"
#undef main
#include <sys/stat.h>
#include <dirent.h>
#include <ftw.h>
#include <signal.h>
#include <sys/resource.h>
static int rm_one(const char *p, const struct stat *st, int flag, struct FTW *f) { (void)st; (void)flag; (void)f; return remove(p); }
extern char w32_drive_c[1024], w32_game_overlay[1024], w32_game_layer[1024], w32_game_dir[1024];
void imp_kernel32_CreateFileA(Ctx *), imp_kernel32_WriteFile(Ctx *), imp_kernel32_ReadFile(Ctx *), imp_kernel32_CloseHandle(Ctx *),
     imp_kernel32_GetLastError(Ctx *), imp_kernel32_DeleteFileA(Ctx *), imp_kernel32_MoveFileA(Ctx *), imp_kernel32_RemoveDirectoryA(Ctx *),
     imp_kernel32_CreateDirectoryA(Ctx *), imp_kernel32_GetFileAttributesA(Ctx *), imp_kernel32_FindFirstFileA(Ctx *),
     imp_kernel32_FindNextFileA(Ctx *), imp_kernel32_FindClose(Ctx *), imp_kernel32_CreateFileMappingA(Ctx *),
     imp_kernel32_OpenFileMappingA(Ctx *), imp_kernel32_MapViewOfFile(Ctx *), imp_kernel32_UnmapViewOfFile(Ctx *);
static uint32_t str_at, buf_at;
static uint32_t gstr(const char *s) { static uint32_t off; uint32_t a = str_at + off; strcpy((char *)G_MEM + a, s); off += (uint32_t)strlen(s) + 1; return a; }
static uint32_t call(Ctx *c, void (*f)(Ctx *), int n, const uint32_t *a)
{
    c->esp = sp; memset(G_MEM + sp, 0, 64); for (int k = 0; k < n; k++) rt_w32(G_MEM, sp + 4 + 4 * k, a[k]);
    f(c); return c->eax;
}
#define CALL(c, f, ...) call(c, f, (int)(sizeof((uint32_t[]){__VA_ARGS__}) / 4), (uint32_t[]){__VA_ARGS__})
static uint32_t err(Ctx *c) { return CALL(c, imp_kernel32_GetLastError, 0); }
static void put(const char *p, const char *s) { FILE *f = fopen(p, "wb"); assert(f); fputs(s, f); assert(!fclose(f)); }
static int exists(const char *p) { struct stat st; return !stat(p, &st); }
static char *at(const char *dir, const char *name) { static char b[4][2048]; static int i; i = (i + 1) % 4; snprintf(b[i], 2048, "%s/%s", dir, name); return b[i]; }
static uint32_t open_file(Ctx *c, const char *win, uint32_t access, uint32_t disp) { return CALL(c, imp_kernel32_CreateFileA, gstr(win), access, 7, 0, disp, 0x80, 0); }
static int visible(Ctx *c, const char *win) { return CALL(c, imp_kernel32_GetFileAttributesA, gstr(win)) != 0xffffffffu; }
static char got[64];
static const char *read_all(Ctx *c, const char *win)                  /* the file's text as the game reads it ("" if it can't) */
{
    uint32_t h = open_file(c, win, 0x80000000u, 3); got[0] = 0; if (h == 0xffffffffu) return got;
    uint32_t n = 0; assert(CALL(c, imp_kernel32_ReadFile, h, buf_at, 60, buf_at + 100, 0) == 1); n = rt_r32(G_MEM, buf_at + 100);
    memcpy(got, G_MEM + buf_at, n); got[n] = 0; CALL(c, imp_kernel32_CloseHandle, h); return got;
}
static int listed(Ctx *c, const char *pattern, const char *name)    /* FindFirstFile/NextFile show `name` */
{
    uint32_t fd = buf_at + 200, h = CALL(c, imp_kernel32_FindFirstFileA, gstr(pattern), fd), found = 0;
    if (h == 0xffffffffu) return 0;
    do { if (!strcasecmp((char *)G_MEM + fd + 44, name)) found = 1; if (!strncmp((char *)G_MEM + fd + 44, ".wh.", 4)) assert(!"a marker was listed"); }
    while (CALL(c, imp_kernel32_FindNextFileA, h, fd));
    CALL(c, imp_kernel32_FindClose, h); return (int)found;
}
static int tmp_files(const char *dir)                                   /* copy-up temporaries left behind */
{
    DIR *d = opendir(dir); struct dirent *e; int n = 0; if (!d) return 0;
    while ((e = readdir(d))) if (strstr(e->d_name, ".copy-")) n++;
    closedir(d); return n;
}
int main(void)
{
    G_MEM = mmap(0, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0); assert(G_MEM != MAP_FAILED);
    w32_process_heap = heap_create(0, 0); sp = vm_alloc(0, 1 << 20, 0x3000, 4); str_at = vm_alloc(0, 1 << 16, 0x3000, 4); buf_at = vm_alloc(0, 4096, 0x3000, 4);
    Ctx c = {.fs_base = w32_new_thread_teb(sp, sp + (1 << 20))};
    char root[] = "/tmp/native-file-layers-XXXXXX"; assert(mkdtemp(root));
    /* the installed layout: the overlay <data>/game, the game copied into <data>/game-files (one name the other's prefix) */
    snprintf(w32_game_dir, 1024, "%s/game-files", root); snprintf(w32_game_overlay, 1024, "%s/game", root);
    snprintf(w32_game_layer, 1024, "%s/layer", root); snprintf(w32_drive_c, 1024, "%s/drive_c", root);
    assert(!mkdir(w32_game_dir, 0700) && !mkdir(w32_game_overlay, 0700) && !mkdir(w32_game_layer, 0700) && !mkdir(w32_drive_c, 0700));
    assert(!mkdir(at(w32_game_dir, "Data"), 0700));
    put(at(w32_game_dir, "base.txt"), "base"); put(at(w32_game_dir, "keep.txt"), "keep"); put(at(w32_game_layer, "layer.txt"), "layer");
    put(at(w32_game_dir, "Data/inside.txt"), "x"); put(at(w32_game_dir, "stays.txt"), "s");

    /* copy-up: written whole, nothing left beside it; a copy that can't be made fails the open and leaves no file */
    uint32_t h = open_file(&c, "base.txt", 0xc0000000u, 3); assert(h != 0xffffffffu);
    assert(CALL(&c, imp_kernel32_CloseHandle, h) == 1);
    assert(exists(at(w32_game_overlay, "base.txt")) && !strcmp(read_all(&c, "base.txt"), "base") && !tmp_files(w32_game_overlay));
    assert(!mkdir(at(w32_game_overlay, "Data"), 0500));                  /* an overlay folder that can't be written */
    h = open_file(&c, "Data\\inside.txt", 0xc0000000u, 3);
    assert(h == 0xffffffffu && !exists(at(w32_game_overlay, "Data/inside.txt")) && !tmp_files(at(w32_game_overlay, "Data")));
    assert(!strcmp(read_all(&c, "Data\\inside.txt"), "x"));            /* the original still reads */
    assert(!chmod(at(w32_game_overlay, "Data"), 0700));
    {   /* a copy-up that stops part way (the file size limit standing in for a full disk): no cut-off copy */
        FILE *f = fopen(at(w32_game_dir, "big.dat"), "wb"); assert(f); for (int k = 0; k < 200000; k++) fputc('a' + k % 26, f); assert(!fclose(f));
        struct rlimit was, small = {100000, RLIM_INFINITY}; assert(!getrlimit(RLIMIT_FSIZE, &was)); small.rlim_max = was.rlim_max;
        signal(SIGXFSZ, SIG_IGN); assert(!setrlimit(RLIMIT_FSIZE, &small));
        h = open_file(&c, "big.dat", 0xc0000000u, 3);
        assert(!setrlimit(RLIMIT_FSIZE, &was)); signal(SIGXFSZ, SIG_DFL);
        assert(h == 0xffffffffu && !exists(at(w32_game_overlay, "big.dat")) && !tmp_files(w32_game_overlay));
        h = open_file(&c, "big.dat", 0xc0000000u, 3); assert(h != 0xffffffffu); CALL(&c, imp_kernel32_CloseHandle, h);   /* room again: whole */
        struct stat st; assert(!stat(at(w32_game_overlay, "big.dat"), &st) && st.st_size == 200000);
    }

    /* deleting a game file: its overlay copy and the original behind it are both gone for the game */
    h = open_file(&c, "base.txt", 0x40000000u, 2); assert(h != 0xffffffffu);   /* written over */
    assert(CALL(&c, imp_kernel32_WriteFile, h, gstr("changed"), 7, buf_at + 100, 0) == 1); CALL(&c, imp_kernel32_CloseHandle, h);
    assert(!strcmp(read_all(&c, "base.txt"), "changed"));
    assert(CALL(&c, imp_kernel32_DeleteFileA, gstr("base.txt")) == 1);
    assert(!visible(&c, "base.txt") && !strcmp(read_all(&c, "base.txt"), "") && !listed(&c, "*.txt", "base.txt") && listed(&c, "*", "keep.txt"));
    assert(open_file(&c, "base.txt", 0x80000000u, 3) == 0xffffffffu && err(&c) == 2);
    assert(open_file(&c, "base.txt", 0xc0000000u, 3) == 0xffffffffu);   /* OPEN_EXISTING for writing: still not there */
    assert(CALL(&c, imp_kernel32_DeleteFileA, gstr("base.txt")) == 0 && err(&c) == 2);
    assert(exists(at(w32_game_dir, "base.txt")));                        /* the game folder is never changed */
    /* ... made again: the new file, not the original */
    h = open_file(&c, "base.txt", 0x40000000u, 2); assert(h != 0xffffffffu);
    assert(CALL(&c, imp_kernel32_WriteFile, h, gstr("new"), 3, buf_at + 100, 0) == 1); CALL(&c, imp_kernel32_CloseHandle, h);
    assert(!strcmp(read_all(&c, "base.txt"), "new") && listed(&c, "*.txt", "base.txt"));
    /* an original never copied up, and the expansion layer's file: deleted the same way */
    assert(CALL(&c, imp_kernel32_DeleteFileA, gstr("KEEP.TXT")) == 1 && !visible(&c, "keep.txt") && !listed(&c, "*", "keep.txt"));
    assert(exists(at(w32_game_dir, "keep.txt")));                        /* (hidden: the game folder's own file stays) */
    assert(CALL(&c, imp_kernel32_DeleteFileA, gstr("layer.txt")) == 1 && !visible(&c, "layer.txt") && exists(at(w32_game_layer, "layer.txt")));
    /* moving a copied-up file away leaves the original hidden */
    h = open_file(&c, "Data\\inside.txt", 0xc0000000u, 3); assert(h != 0xffffffffu); CALL(&c, imp_kernel32_CloseHandle, h);
    assert(CALL(&c, imp_kernel32_MoveFileA, gstr("Data\\inside.txt"), gstr("Data\\moved.txt")) == 1);
    assert(!visible(&c, "Data\\inside.txt") && !strcmp(read_all(&c, "Data\\moved.txt"), "x") && !listed(&c, "Data\\*", "inside.txt"));
    /* a file only the game folder has is never moved out of it */
    assert(CALL(&c, imp_kernel32_MoveFileA, gstr("stays.txt"), gstr("away.txt")) == 0 && err(&c) == 5);
    assert(exists(at(w32_game_dir, "stays.txt")) && visible(&c, "stays.txt") && !visible(&c, "away.txt"));
    /* a game folder can't be removed from under its files; a folder of the game's own making can */
    assert(CALL(&c, imp_kernel32_RemoveDirectoryA, gstr("Data")) == 0 && err(&c) == 145 && visible(&c, "Data\\moved.txt"));
    assert(CALL(&c, imp_kernel32_CreateDirectoryA, gstr("Mine"), 0) == 1 && CALL(&c, imp_kernel32_RemoveDirectoryA, gstr("Mine")) == 1 && !visible(&c, "Mine"));
    /* files outside the game folder delete as before */
    put(at(w32_drive_c, "save.txt"), "s");
    assert(CALL(&c, imp_kernel32_DeleteFileA, gstr("C:\\save.txt")) == 1 && !exists(at(w32_drive_c, "save.txt")));

    /* mappings: a name lives while a handle or a view has the mapping, and an open gives a handle of its own */
    uint32_t name = gstr("shared-block");
    uint32_t m1 = CALL(&c, imp_kernel32_CreateFileMappingA, 0xffffffffu, 0, 4, 0, 8192, name); assert(m1 && err(&c) == 0);
    uint32_t m2 = CALL(&c, imp_kernel32_CreateFileMappingA, 0xffffffffu, 0, 4, 0, 8192, name); assert(m2 && m2 != m1 && err(&c) == 183);
    uint32_t o1 = CALL(&c, imp_kernel32_OpenFileMappingA, 6, 0, name); assert(o1 && o1 != m1 && o1 != m2);
    uint32_t v = CALL(&c, imp_kernel32_MapViewOfFile, m1, 2, 0, 0, 0); assert(v);
    assert(CALL(&c, imp_kernel32_CloseHandle, m1) == 1 && CALL(&c, imp_kernel32_CloseHandle, m2) == 1 && CALL(&c, imp_kernel32_CloseHandle, o1) == 1);
    uint32_t o2 = CALL(&c, imp_kernel32_OpenFileMappingA, 6, 0, name); assert(o2);   /* the view still has it */
    assert(CALL(&c, imp_kernel32_CloseHandle, o2) == 1 && CALL(&c, imp_kernel32_UnmapViewOfFile, v) == 1);
    assert(CALL(&c, imp_kernel32_OpenFileMappingA, 6, 0, name) == 0 && err(&c) == 2);   /* gone with its last view */
    for (int k = 0; k < 100; k++) {                                    /* names don't run out */
        char nm[32]; snprintf(nm, sizeof nm, "block-%d", k);
        uint32_t mk = CALL(&c, imp_kernel32_CreateFileMappingA, 0xffffffffu, 0, 4, 0, 4096, gstr(nm)); assert(mk);
        uint32_t ok = CALL(&c, imp_kernel32_OpenFileMappingA, 6, 0, gstr(nm)); assert(ok);
        CALL(&c, imp_kernel32_CloseHandle, ok); CALL(&c, imp_kernel32_CloseHandle, mk);
    }
    /* views: checked against the mapping's size; every one can be unmapped, however many */
    put(at(w32_drive_c, "map.bin"), "0123456789");
    h = open_file(&c, "C:\\map.bin", 0x80000000u, 3); assert(h != 0xffffffffu);
    uint32_t fm = CALL(&c, imp_kernel32_CreateFileMappingA, h, 0, 2, 0, 0, 0); assert(fm);
    assert(CALL(&c, imp_kernel32_MapViewOfFile, fm, 4, 0, 0x10000, 0) == 0 && err(&c) == 5);   /* past the end */
    assert(CALL(&c, imp_kernel32_MapViewOfFile, fm, 4, 0, 4, 100) == 0 && err(&c) == 5);       /* beyond it */
    uint32_t whole = CALL(&c, imp_kernel32_MapViewOfFile, fm, 4, 0, 0, 0); assert(whole && !memcmp(G_MEM + whole, "0123456789", 10));
    static uint32_t many[1100];
    for (int k = 0; k < 1100; k++) { many[k] = CALL(&c, imp_kernel32_MapViewOfFile, fm, 4, 0, 0, 10); assert(many[k]); }
    for (int k = 0; k < 1100; k++) assert(CALL(&c, imp_kernel32_UnmapViewOfFile, many[k]) == 1);
    assert(CALL(&c, imp_kernel32_UnmapViewOfFile, whole) == 1 && CALL(&c, imp_kernel32_UnmapViewOfFile, whole) == 0);
    CALL(&c, imp_kernel32_CloseHandle, fm); CALL(&c, imp_kernel32_CloseHandle, h);

    assert(!nftw(root, rm_one, 16, FTW_DEPTH | FTW_PHYS));
    puts("file_layers: whole copy-ups, deletes that stay deleted (listings too), mapping names and views that live as long as their users");
}
