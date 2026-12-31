/* A save's safe copy (files.c, w32_save_backup), on a stand-in data folder in a temporary directory:
 * - the save opened last for reading is copied whole, under its own name, beside the Save folder, and is itself unchanged;
 * - the same file isn't copied twice, a changed one gets a folder of its own, and no copy is ever replaced;
 * - with no room for a copy, or no save opened, the answer is no, and it is asked again for the next save;
 * - each version of a save the game replaces is kept in Automatic, the newest five of a name, and nothing else there is touched. */
#define main thread_lifecycle_main
#include "thread_lifecycle_test.c"
#undef main
#include <sys/stat.h>
#include <dirent.h>
#include <fcntl.h>
#include <ftw.h>
extern char w32_drive_c[1024], w32_game_dir[1024];
void imp_kernel32_CreateFileA(Ctx *), imp_kernel32_CloseHandle(Ctx *), imp_kernel32_MoveFileA(Ctx *), imp_kernel32_DeleteFileA(Ctx *);
static int rm_one(const char *p, const struct stat *st, int flag, struct FTW *f) { (void)st; (void)flag; (void)f; return remove(p); }
static uint32_t str_at;
static uint32_t gstr(const char *s) { static uint32_t off; uint32_t a = str_at + off; strcpy((char *)G_MEM + a, s); off += (uint32_t)strlen(s) + 1; return a; }
static uint32_t call(Ctx *c, void (*f)(Ctx *), int n, const uint32_t *a)
{
    c->esp = sp; memset(G_MEM + sp, 0, 64); for (int k = 0; k < n; k++) rt_w32(G_MEM, sp + 4 + 4 * k, a[k]);
    f(c); return c->eax;
}
#define CALL(c, f, ...) call(c, f, (int)(sizeof((uint32_t[]){__VA_ARGS__}) / 4), (uint32_t[]){__VA_ARGS__})
static void put(const char *p, const char *s) { FILE *f = fopen(p, "wb"); assert(f); fputs(s, f); assert(!fclose(f)); }
int w32_save_backup(void), w32_save_backup_failed(void);
#define SAVES "C:\\Users\\player\\Documents\\Dungeon Siege\\Save\\"
static char docs[1200];
static void open_save(Ctx *c, const char *name, uint32_t access, uint32_t disp)
{
    char w[300]; snprintf(w, sizeof w, SAVES "%s", name); uint32_t h = CALL(c, imp_kernel32_CreateFileA, gstr(w), access, 1, 0, disp, 0, 0);
    assert(h != 0xffffffffu); CALL(c, imp_kernel32_CloseHandle, h);
}
/* the copies of `name`: how many, and how many of them hold `text` */
static int copies(const char *name, const char *text, int *holding)
{
    char root[1300], p[2000], got[64]; snprintf(root, sizeof root, "%s/Save Backups", docs); DIR *d = opendir(root); int n = 0; *holding = 0;
    for (struct dirent *e; d && (e = readdir(d)); ) {
        if (e->d_name[0] == '.') continue;
        snprintf(p, sizeof p, "%s/%s/%s", root, e->d_name, name); FILE *f = fopen(p, "rb"); if (!f) continue;
        got[fread(got, 1, 63, f)] = 0; fclose(f); n++; *holding += !strcmp(got, text);
    }
    if (d) closedir(d);
    return n;
}
/* the game's way of saving: <name>.tmp, the old file to <name>.bak, the new one into place */
static void game_saves(Ctx *c, const char *save, const char *name, const char *text, time_t when)
{
    char p[1600], w[300], tmp[320], bak[320]; snprintf(p, sizeof p, "%s/%s.tmp", save, name); put(p, text);
    struct timespec t[2] = {{when, 0}, {when, 0}}; assert(!utimensat(AT_FDCWD, p, t, 0));
    snprintf(w, sizeof w, SAVES "%s", name); snprintf(tmp, sizeof tmp, "%s.tmp", w); snprintf(bak, sizeof bak, "%s.bak", w);
    CALL(c, imp_kernel32_DeleteFileA, gstr(bak)); CALL(c, imp_kernel32_MoveFileA, gstr(w), gstr(bak));
    assert(CALL(c, imp_kernel32_MoveFileA, gstr(tmp), gstr(w)));
}
static int versions(const char *name, char *texts, size_t cap)          /* the texts kept in Automatic, oldest first */
{
    char root[1300], p[2000]; snprintf(root, sizeof root, "%s/Save Backups/Automatic", docs); struct dirent **l = 0; int n = scandir(root, &l, 0, alphasort), k = 0; texts[0] = 0;
    for (int i = 0; i < n; i++) {
        snprintf(p, sizeof p, "%s/%s/%s", root, l[i]->d_name, name); FILE *f = fopen(p, "rb"); free(l[i]); if (!f) continue;
        size_t at = strlen(texts); texts[at + fread(texts + at, 1, cap - at - 1, f)] = 0; fclose(f); k++;
    }
    free(l); return k;
}
int main(void)
{
    G_MEM = mmap(0, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0); assert(G_MEM != MAP_FAILED);
    w32_process_heap = heap_create(0, 0); sp = vm_alloc(0, 1 << 20, 0x3000, 4); str_at = vm_alloc(0, 1 << 16, 0x3000, 4);
    Ctx c = {.fs_base = w32_new_thread_teb(sp, sp + (1 << 20))};
    char root[] = "/tmp/native-save-backup-XXXXXX", save[1300], p[1400]; assert(mkdtemp(root)); int h;
    snprintf(w32_drive_c, 1024, "%s/drive_c", root); snprintf(w32_game_dir, 1024, "%s/game-files", root);
    snprintf(docs, sizeof docs, "%s/Users/player/Documents/Dungeon Siege", w32_drive_c); snprintf(save, sizeof save, "%s/Save", docs);
    char *mk = p; snprintf(p, sizeof p, "%s/", save); for (mk = p + 1; *mk; mk++) if (*mk == '/') { *mk = 0; mkdir(p, 0755); *mk = '/'; }
    snprintf(p, sizeof p, "%s/Quick-Save.dsqsave", save); put(p, "first"); struct timespec old[2] = {{1000000000, 0}, {1000000000, 0}}; assert(!utimensat(AT_FDCWD, p, old, 0));

    assert(!w32_save_backup() && w32_save_backup_failed());                       /* nothing opened: no */
    open_save(&c, "Quick-Save.dsqsave", 0x80000000u, 3); assert(!w32_save_backup_failed() && copies("Quick-Save.dsqsave", "first", &h) == 0);   /* opening alone copies nothing */
    assert(w32_save_backup() && w32_save_backup() && copies("Quick-Save.dsqsave", "first", &h) == 1 && h == 1);
    struct stat st; assert(!stat(p, &st) && st.st_mtime == 1000000000 && st.st_size == 5);
    open_save(&c, "Quick-Save.dsqsave", 0x80000000u, 3); assert(w32_save_backup() && copies("Quick-Save.dsqsave", "first", &h) == 1);        /* the same file again */
    put(p, "other"); open_save(&c, "Quick-Save.dsqsave", 0x80000000u, 3);                                                                    /* changed, same size, same second */
    assert(w32_save_backup() && copies("Quick-Save.dsqsave", "first", &h) == 2 && h == 1 && copies("Quick-Save.dsqsave", "other", &h) == 2 && h == 1);
    open_save(&c, "Quick-Save.dsqsave", 0x40000000u, 2); assert(!stat(p, &st) && !st.st_size && copies("Quick-Save.dsqsave", "first", &h) == 2 && h == 1);   /* the game saves over it */

    snprintf(p, sizeof p, "%s/Hero (0-01-02).dssave", save); put(p, "hero");
    char kept[1300], away[1300]; snprintf(kept, sizeof kept, "%s/Save Backups", docs); snprintf(away, sizeof away, "%s/away", docs);
    assert(!rename(kept, away)); put(kept, "a file in the way");
    open_save(&c, "Hero (0-01-02).dssave", 0x80000000u, 3); assert(!w32_save_backup() && w32_save_backup_failed());
    assert(!unlink(kept) && !rename(away, kept)); assert(!w32_save_backup());      /* one answer for one load */
    open_save(&c, "Hero (0-01-02).dssave", 0x80000000u, 3); assert(!w32_save_backup_failed() && w32_save_backup() && copies("Hero (0-01-02).dssave", "hero", &h) == 1);
    /* older versions: v1..v8 saved a minute apart; v8 is the save, v7 its .bak, v3..v7 are kept */
    char got[256], mine[1700]; const char *q = "Auto-Save.dsasave";
    for (int k = 1; k <= 8; k++) { char v[8]; snprintf(v, sizeof v, "v%d ", k); game_saves(&c, save, q, v, 1700000000 + 60 * k); }
    snprintf(p, sizeof p, "%s/%s", save, q); FILE *f = fopen(p, "rb"); got[fread(got, 1, 9, f)] = 0; fclose(f); assert(!strcmp(got, "v8 "));
    assert(versions(q, got, sizeof got) == 5 && !strcmp(got, "v3 v4 v5 v6 v7 "));
    /* two saves replaced in the same second share a folder; the same second twice for one name gets a folder of its own */
    game_saves(&c, save, "Hero (0-01-02).dssave", "h1 ", 1700000480); game_saves(&c, save, "Hero (0-01-02).dssave", "h2 ", 1700000480); game_saves(&c, save, "Hero (0-01-02).dssave", "h3 ", 1700000480);
    assert(versions("Hero (0-01-02).dssave", got, sizeof got) == 3 && strstr(got, "h1 h2 ")); assert(versions(q, got, sizeof got) == 5);
    /* the player's own folder there stays, however old its files */
    snprintf(mine, sizeof mine, "%s/Save Backups/Automatic/0 my copies", docs); assert(!mkdir(mine, 0755)); snprintf(mine + strlen(mine), 64, "/%s", q); put(mine, "mine ");
    game_saves(&c, save, q, "v9 ", 1700000600); assert(!access(mine, F_OK) && versions(q, got, sizeof got) == 6 && !strcmp(got, "mine v4 v5 v6 v7 v8 "));
    /* deleting a save is the player's choice: no copy; a folder that can't be made doesn't stop the save */
    CALL(&c, imp_kernel32_DeleteFileA, gstr(SAVES "Auto-Save.dsasave")); assert(versions(q, got, sizeof got) == 6);
    nftw(root, rm_one, 16, FTW_DEPTH | FTW_PHYS);
    puts("save backup: whole copies, none repeated or replaced, refused when impossible; the newest five older versions of a save");
    return 0;
}
