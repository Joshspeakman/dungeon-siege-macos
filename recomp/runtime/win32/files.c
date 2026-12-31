/* Files: Windows paths -> host paths (case-insensitive), file handles. */
#include "w32.h"
#include <dirent.h>
#include <sys/stat.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/clonefile.h>

/* Windows lets a program keep thousands of files open. An app opened from the Finder starts with macOS's limit of 256
 * open files (a terminal usually allows far more), and past it CreateFile fails: a game with many mods and saves gets
 * closer to it than one without. Raised before the game runs: to 10240, or the hard limit if that is lower. */
__attribute__((constructor)) static void raise_open_file_limit(void)
{
    struct rlimit r; rlim_t want = 10240;
    if (getrlimit(RLIMIT_NOFILE, &r)) return;
    if (r.rlim_max != RLIM_INFINITY && r.rlim_max < want) want = r.rlim_max;
    if (r.rlim_cur == RLIM_INFINITY || r.rlim_cur >= want) return;
    r.rlim_cur = want; setrlimit(RLIMIT_NOFILE, &r);
}

char w32_drive_c[1024];                /* host directory for C:\ (other than the game folder) */
char w32_cwd[1024] = "C:\\GOG Games\\Dungeon Siege";
static const char GAME_PREFIX[] = "c:\\gog games\\dungeon siege";

/* find `name` in host directory `dir` ignoring case; writes the real name */
static int ci_lookup(const char *dir, const char *name, char *out, size_t cap)
{
    char p[2048]; struct stat st;
    snprintf(p, sizeof p, "%s/%s", dir, name);
    if (!lstat(p, &st)) { snprintf(out, cap, "%s", name); return 1; }
    DIR *d = opendir(dir); if (!d) return 0;
    struct dirent *e; int ok = 0;
    while ((e = readdir(d))) if (!strcasecmp(e->d_name, name)) { snprintf(out, cap, "%s", e->d_name); ok = 1; break; }
    closedir(d); return ok;
}
char w32_game_overlay[1024];          /* writes to the game folder land here ("" = write in place) */
int w32_import_from_ds1;               /* see w32_host_path */
int w32_loa_docs;                      /* the expansion is played: Documents\\Dungeon Siege is Documents\\Dungeon Siege LOA
                                        * (independent of the layer selected during directory enumeration) */
char w32_game_layer[1024];            /* read-only layer between the overlay and the game folder: the expansion's data
                                       * (Resources/, Maps/) when Legends of Aranna is played; "" = none */
static int exists(const char *p) { struct stat st; return !stat(p, &st); }
static void mkdirs(const char *p)          /* create every missing parent of p */
{
    char t[2048]; snprintf(t, sizeof t, "%s", p);
    for (char *s = t + 1; *s; s++) if (*s == '/') { *s = 0; mkdir(t, 0755); *s = '/'; }
}
/* a copy-up into the overlay: written beside the destination and renamed over it only when every byte is there, so a
 * copy that stops part way (a full disk, an I/O error) never leaves a cut-off file hiding the original */
static int copy_file(const char *from, const char *to)
{
    FILE *a = fopen(from, "rb"); if (!a) return -1;
    mkdirs(to);
    char tmp[2100]; snprintf(tmp, sizeof tmp, "%s.copy-XXXXXX", to);
    int fd = mkstemp(tmp); if (fd < 0) { fclose(a); return -1; }
    fchmod(fd, 0644);
    FILE *b = fdopen(fd, "wb"); if (!b) { close(fd); unlink(tmp); fclose(a); return -1; }
    char buf[65536]; size_t n; int ok = 1;
    while (ok && (n = fread(buf, 1, sizeof buf, a))) ok = fwrite(buf, 1, n, b) == n;
    if (ferror(a)) ok = 0;
    fclose(a);
    if (fclose(b)) ok = 0;
    if (!ok || rename(tmp, to)) { unlink(tmp); fprintf(stderr, "w32: copying %s failed\n", from); return -1; }
    return 0;
}
/* ---- a save's safe copy ----
 * savelang.c changes the text of a save made in another language as it loads, and the player's next save may replace
 * the file. So the file as it was is copied first, to "Save Backups/<date time>/<its name>" beside the game's Save
 * folder, where the game doesn't list it. The copy is read back and compared; without a good copy the answer is 0 and
 * the save's text is left alone. A file that already has the same copy there isn't copied again. */
static char save_open[2048]; static int save_kept;      /* the save opened last for reading; 0 not asked, 1 kept, -1 not possible */
static pthread_mutex_t save_lock = PTHREAD_MUTEX_INITIALIZER;
static int is_save(const char *p)
{
    const char *e = strrchr(p, '.');
    return e && (!strcasecmp(e, ".dssave") || !strcasecmp(e, ".dsqsave") || !strcasecmp(e, ".dsasave") || !strcasecmp(e, ".dsparty"));
}
static void save_opened(const char *p)
{
    if (!is_save(p)) return;
    pthread_mutex_lock(&save_lock); snprintf(save_open, sizeof save_open, "%s", p); save_kept = 0; pthread_mutex_unlock(&save_lock);
}
static int same_file(const char *x, const char *y)
{
    FILE *a = fopen(x, "rb"), *b = fopen(y, "rb"); int same = a && b; char p[65536], q[65536]; size_t n, m;
    while (same) { n = fread(p, 1, sizeof p, a); m = fread(q, 1, sizeof q, b); same = n == m && !memcmp(p, q, n) && !ferror(a) && !ferror(b); if (!n) break; }
    if (a) fclose(a);
    if (b) fclose(b);
    return same;
}
static int keep_save(const char *save)
{
    const char *name = strrchr(save, '/'), *dir = name; struct stat st;
    if (!name || stat(save, &st) || !S_ISREG(st.st_mode)) return 0;
    while (dir > save && *--dir != '/') ;
    if (dir == save) return 0;
    char root[2048], to[4096]; int n = snprintf(root, sizeof root, "%.*s/Save Backups", (int)(dir - save), save);
    if (n < 0 || (size_t)n >= sizeof root) return 0;
    DIR *d = opendir(root); int have = 0;
    for (struct dirent *e; d && !have && (e = readdir(d)); ) {
        struct stat b; if (e->d_name[0] == '.') continue;
        snprintf(to, sizeof to, "%s/%s%s", root, e->d_name, name);
        have = !stat(to, &b) && b.st_size == st.st_size && same_file(save, to);
    }
    if (d) closedir(d);
    if (have) return 1;
    time_t t = time(0); struct tm tm; char when[40]; localtime_r(&t, &tm); strftime(when, sizeof when, "%Y-%m-%d %H.%M.%S", &tm);
    mkdir(root, 0755);
    for (int k = 1; ; k++) {                             /* a folder of its own: no copy ever replaces another */
        if (k > 1) snprintf(to, sizeof to, "%s/%s (%d)", root, when, k); else snprintf(to, sizeof to, "%s/%s", root, when);
        if (!mkdir(to, 0755)) break;
        if (errno != EEXIST || k == 99) return 0;
    }
    size_t l = strlen(to); snprintf(to + l, sizeof to - l, "%s", name);
    if (copy_file(save, to) || !same_file(save, to)) { unlink(to); to[l] = 0; rmdir(to); return 0; }
    struct timespec ts[2] = {st.st_atimespec, st.st_mtimespec}; utimensat(AT_FDCWD, to, ts, 0);     /* its own date */
    fprintf(stderr, "DungeonSiegeNative: this save was made in another language; the original is kept in %s\n", to);
    return 1;
}
int w32_save_backup(void)
{
    pthread_mutex_lock(&save_lock);
    if (!save_kept) {
        save_kept = *save_open && keep_save(save_open) ? 1 : -1;
        if (save_kept < 0) fprintf(stderr, "DungeonSiegeNative: no safe copy of this save could be made, so its text stays in the language it was saved in\n");
    }
    int ok = save_kept > 0; pthread_mutex_unlock(&save_lock); return ok;
}
int w32_save_backup_failed(void) { pthread_mutex_lock(&save_lock); int f = save_kept < 0; pthread_mutex_unlock(&save_lock); return f; }
/* ---- older versions of a save ----
 * The game writes a save as <name>.tmp, moves the old file to <name>.bak and the new one into place, so only one older
 * version is left. Each version about to be replaced is also copied to "Save Backups/Automatic/<when it was saved>/<name>";
 * the newest AUTO_KEEP of a name stay. Only copies in folders named by a date, as made here, are ever removed. */
enum { AUTO_KEEP = 5 };
static int dated(const char *n)
{
    static const char f[] = "0000-00-00 00.00.00";
    for (int k = 0; f[k]; k++) if (f[k] == '0' ? n[k] < '0' || n[k] > '9' : n[k] != f[k]) return 0;
    return !n[19] || n[19] == ' ';
}
static int newest_first(const void *a, const void *b) { return strcmp(*(char *const *)b, *(char *const *)a); }
static void prune_versions(const char *root, const char *name)
{
    DIR *d = opendir(root); char *have[256], p[4096]; int n = 0; struct stat st; if (!d) return;
    for (struct dirent *e; n < 256 && (e = readdir(d)); ) {
        if (!dated(e->d_name)) continue;
        snprintf(p, sizeof p, "%s/%s%s", root, e->d_name, name);
        if (!lstat(p, &st) && S_ISREG(st.st_mode)) have[n++] = strdup(e->d_name);
    }
    closedir(d); qsort(have, (size_t)n, sizeof *have, newest_first);
    for (int k = 0; k < n; k++) {
        if (k >= AUTO_KEEP) {
            snprintf(p, sizeof p, "%s/%s%s", root, have[k], name); unlink(p);
            snprintf(p, sizeof p, "%s/%s", root, have[k]); rmdir(p);                 /* (stays if another save's copy is in it) */
        }
        free(have[k]);
    }
}
static void keep_version(const char *save)
{
    const char *name = strrchr(save, '/'), *dir = name; struct stat st;
    if (!name || !is_save(save) || lstat(save, &st) || !S_ISREG(st.st_mode) || !st.st_size) return;
    while (dir > save && *--dir != '/') ;
    if (dir == save) return;
    char root[2048], to[4096], when[40]; struct tm tm; int n = snprintf(root, sizeof root, "%.*s/Save Backups", (int)(dir - save), save);
    if (n < 0 || (size_t)n + 16 >= sizeof root) return;
    mkdir(root, 0755); snprintf(root + n, sizeof root - (size_t)n, "/Automatic"); mkdir(root, 0755);
    localtime_r(&st.st_mtimespec.tv_sec, &tm); strftime(when, sizeof when, "%Y-%m-%d %H.%M.%S", &tm);
    for (int k = 1; ; k++) {
        if (k > 1) n = snprintf(to, sizeof to, "%s/%s (%d)", root, when, k); else n = snprintf(to, sizeof to, "%s/%s", root, when);
        if (mkdir(to, 0755) && errno != EEXIST) return;
        snprintf(to + n, sizeof to - (size_t)n, "%s", name);
        if (access(to, F_OK)) break;                     /* (another save's copy may be in the folder; this name's isn't replaced) */
        if (same_file(save, to)) return;
        if (k == 99) return;
    }
    if (clonefile(save, to, CLONE_NOFOLLOW) && copy_file(save, to)) { unlink(to); to[n] = 0; rmdir(to); return; }
    struct timespec ts[2] = {st.st_atimespec, st.st_mtimespec}; utimensat(AT_FDCWD, to, ts, 0);
    prune_versions(root, name);
}

/* A game file the game deleted: its overlay copy is gone, and the copy below (expansion layer, game folder) would show
 * through again, so an empty marker ".wh.<name>" beside it in the overlay hides it. Making the file again (an overlay
 * copy) shows it; the marker is a host dotfile, which listings leave out. */
static int whited_out(const char *ov)
{
    const char *sl = strrchr(ov, '/'); if (!sl) return 0;
    char dir[2048], name[600], real[600]; snprintf(dir, sizeof dir, "%.*s", (int)(sl - ov), ov); snprintf(name, sizeof name, ".wh.%s", sl + 1);
    return ci_lookup(dir, name, real, sizeof real);
}
static int mark_deleted(const char *ov)
{
    const char *sl = strrchr(ov, '/'); if (!sl) return -1;
    char w[2100]; snprintf(w, sizeof w, "%.*s/.wh.%s", (int)(sl - ov), ov, sl + 1);
    if (whited_out(ov)) return 0;
    mkdirs(w); int fd = open(w, O_WRONLY | O_CREAT, 0644); if (fd < 0) return -1;
    close(fd); return 0;
}
/* resolve path components below `root` case-insensitively; missing components are kept as given */
static void resolve(const char *root, char **parts, int from, int np, char *out, size_t cap)
{
    char cur[2048]; snprintf(cur, sizeof cur, "%s", root);
    for (int j = from; j < np; j++) {
        char real[512]; size_t l = strlen(cur);
        if (ci_lookup(cur, parts[j], real, sizeof real)) snprintf(cur + l, sizeof cur - l, "/%s", real);
        else snprintf(cur + l, sizeof cur - l, "/%s", parts[j]);
    }
    snprintf(out, cap, "%s", cur);
}
/* Windows path -> host path. mode 0: read (overlay if present, else base); 1: create/write (overlay, copied up);
 * 2: where it is or would be in the overlay (nothing looked up or made) */
static int host_path(const char *win, char *out, size_t cap, int mode, const char *overlay, const char *layer)
{
    char full[2048], norm[2048];
    if (((win[0] | 32) >= 'a' && (win[0] | 32) <= 'z') && win[1] == ':') snprintf(full, sizeof full, "%s", win);
    else if (win[0] == '\\' || win[0] == '/') snprintf(full, sizeof full, "C:%s", win);
    else snprintf(full, sizeof full, "%s\\%s", w32_cwd, win);
    if ((full[0] | 32) != 'c') return -1;
    char *parts[256]; int np = 0; size_t k;
    for (char *s = full; *s; s++) if (*s == '/') *s = '\\';
    char *save, *tok = strtok_r(full + 2, "\\", &save);
    while (tok) {
        if (!strcmp(tok, "..")) { if (np) np--; }
        else if (strcmp(tok, ".") && *tok) { if (np == 256) return -1; parts[np++] = tok; }   /* too deep: no such path */
        tok = strtok_r(0, "\\", &save);
    }
    norm[0] = 'c'; norm[1] = ':'; norm[2] = 0; k = 2;
    for (int j = 0; j < np; j++) k += (size_t)snprintf(norm + k, sizeof norm - k, "\\%s", parts[j]);
    size_t gl = strlen(GAME_PREFIX);
    /* Legends of Aranna keeps its settings, characters and saves in Documents\Dungeon Siege LOA, as the original does
     * (the base engine names the folder "Dungeon Siege"); its "Import DS Character" list reads Dungeon Siege's own saves */
    extern int w32_import_from_ds1;
    if (w32_loa_docs && np >= 4 && !strcasecmp(parts[0], "Users") && !strcasecmp(parts[2], "Documents") && !strcasecmp(parts[3], "Dungeon Siege") &&
        !(w32_import_from_ds1 && np >= 5 && !strcasecmp(parts[4], "Save")))
        parts[3] = (char *)"Dungeon Siege LOA";
    if (!(np >= 2 && !strncasecmp(norm, GAME_PREFIX, gl) && (norm[gl] == 0 || norm[gl] == '\\'))) {
        resolve(w32_drive_c, parts, 0, np, out, cap);
        if (mode == 1) mkdirs(out);
        return 0;
    }
    char base[2048] = {0};
    if (!*overlay) { resolve(w32_game_dir, parts, 2, np, out, cap); return 0; }
    char ov[2048]; resolve(overlay, parts, 2, np, ov, sizeof ov);
    if (exists(ov) || mode == 2) { snprintf(out, cap, "%s", ov); return 0; }
    if (whited_out(ov)) { if (mode) mkdirs(ov); snprintf(out, cap, "%s", ov); return 0; }   /* deleted: not found, or made anew */
    if (*layer) {                       /* the expansion layer: read where it has the file */
        char ly[2048]; resolve(layer, parts, 2, np, ly, sizeof ly);
        struct stat lst;
        if (!stat(ly, &lst) && (!mode || S_ISDIR(lst.st_mode))) { if (!mode) { snprintf(out, cap, "%s", ly); return 0; } }
        else if (!stat(ly, &lst) && mode) { snprintf(base, sizeof base, "%s", ly); }   /* written: copied up from the layer */
    }
    if (!*base) resolve(w32_game_dir, parts, 2, np, base, sizeof base);
    if (!mode) { snprintf(out, cap, "%s", base); return 0; }
    struct stat st;
    if (!stat(base, &st) && S_ISREG(st.st_mode)) { if (copy_file(base, ov)) return -1; }   /* (no copy: the open fails) */
    else mkdirs(ov);
    snprintf(out, cap, "%s", ov);
    return 0;
}
int w32_host_path(const char *win, char *out, size_t cap, int mode)
{
    return host_path(win, out, cap, mode, w32_game_overlay, w32_game_layer);
}
/* every host directory behind a game-folder directory (overlay, expansion layer, game folder); returns how many exist */
int w32_host_dirs(const char *win, char dirs[3][2048])
{
    const char *layers[] = { w32_game_overlay, w32_game_layer, "" };
    int n = 0;
    for (int pass = 0; pass < 3; pass++) {
        if (pass < 2 && !*layers[pass]) continue;
        char d[2048];
        if (!host_path(win, d, sizeof d, 0, layers[pass], "") && exists(d)) {
            int dup = 0; for (int j = 0; j < n; j++) if (!strcmp(dirs[j], d)) dup = 1;
            if (!dup) snprintf(dirs[n++], 2048, "%s", d);
        }
    }
    return n;
}

IMPL(kernel32, GetFileType)
{
    HObj *o = h_get(ARG(0), H_FILE);
    if (!o) { w32_set_last_error(c, 6); RET(0, 1); }
    RET(1, 1);                                              /* FILE_TYPE_DISK */
}

/* ---- path queries ---- */
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <fnmatch.h>
extern char w32_cwd[1024];
static uint32_t copy_out(Ctx *c, const char *s, uint32_t buf, uint32_t cap)   /* returns length, or needed size */
{
    uint32_t n = (uint32_t)strlen(s);
    if (n + 1 > cap) return n + 1;
    memcpy(GP(buf), s, n + 1); (void)c; return n;
}
static void full_win_path(const char *in, char *out, size_t cap)
{
    char tmp[2048];
    if (((in[0] | 32) >= 'a' && (in[0] | 32) <= 'z') && in[1] == ':') snprintf(tmp, sizeof tmp, "%s", in);
    else if (in[0] == '\\' || in[0] == '/') snprintf(tmp, sizeof tmp, "C:%s", in);
    else snprintf(tmp, sizeof tmp, "%s\\%s", w32_cwd, in);
    char *parts[256]; int np = 0;
    for (char *s = tmp; *s; s++) if (*s == '/') *s = '\\';
    char drive = (char)(tmp[0] & ~32), *save, *tok = strtok_r(tmp + 2, "\\", &save);
    while (tok) { if (!strcmp(tok, "..")) { if (np) np--; } else if (strcmp(tok, ".") && *tok && np < 256) parts[np++] = tok; tok = strtok_r(0, "\\", &save); }
    size_t k = (size_t)snprintf(out, cap, "%c:", drive);
    for (int j = 0; j < np && k < cap; j++) k += (size_t)snprintf(out + k, cap - k, "\\%s", parts[j]);   /* stops when full */
    if (k >= cap) return;
    if (!np) snprintf(out + k, cap - k, "\\");
    size_t l = strlen(in);
    if (l && (in[l - 1] == '\\' || in[l - 1] == '/') && np) snprintf(out + strlen(out), cap - strlen(out), "\\");
}
IMPL(kernel32, GetLongPathNameA) { RET(copy_out(c, GS(ARG(0)), ARG(1), ARG(2)), 3); }
IMPL(kernel32, GetFullPathNameA)
{
    char full[2048]; full_win_path(GS(ARG(0)), full, sizeof full);
    uint32_t buf = ARG(2), fp = ARG(3), r = copy_out(c, full, buf, ARG(1));
    if (fp && r < ARG(1)) { const char *s = strrchr(full, '\\'); rt_w32(G_MEM, fp, s && s[1] ? buf + (uint32_t)(s + 1 - full) : 0); }
    RET(r, 4);
}
IMPL(kernel32, GetCurrentDirectoryA) { RET(copy_out(c, w32_cwd, ARG(1), ARG(0)), 2); }
IMPL(kernel32, GetTempPathA) { RET(copy_out(c, "C:\\Temp\\", ARG(1), ARG(0)), 2); }
static int host(Ctx *c, uint32_t win, char *out, int create)
{
    if (w32_host_path(GS(win), out, 2048, create)) { w32_set_last_error(c, 3); return -1; }
    return 0;
}
IMPL(kernel32, GetFileAttributesA)
{
    char p[2048]; struct stat st;
    if (host(c, ARG(0), p, 0) || stat(p, &st)) { if (getenv("W32_DIRLOG")) fprintf(stderr, "w32: GetFileAttributes(%s) missing\n", GS(ARG(0))); w32_set_last_error(c, 2); RET(0xffffffffu, 1); }
    if (getenv("W32_DIRLOG")) fprintf(stderr, "w32: GetFileAttributes(%s) -> %s\n", GS(ARG(0)), p);
    RET(S_ISDIR(st.st_mode) ? 0x10 : (st.st_mode & S_IWUSR) ? 0x20 : 0x21, 1);
}
IMPL(kernel32, SetFileAttributesA) { char p[2048]; struct stat st; RET(!host(c, ARG(0), p, 0) && !stat(p, &st), 2); }
IMPL(kernel32, CreateDirectoryA)
{
    char p[2048]; if (host(c, ARG(0), p, 1)) RET(0, 2);
    if (getenv("W32_DIRLOG")) fprintf(stderr, "w32: CreateDirectory(%s) -> %s\n", GS(ARG(0)), p);
    if (mkdir(p, 0755)) { w32_set_last_error(c, errno == EEXIST ? 183 : 3); RET(0, 2); }
    RET(1, 2);
}
/* deleting or moving only ever touches the data folder: the game folder and the expansion layer are never changed */
static int inside(const char *p, const char *dir)     /* p is dir or below it: a whole folder name, not a prefix of one */
{
    size_t n = strlen(dir);                               /* (the overlay <data>/game is a prefix of <data>/game-files) */
    return n && !strncmp(p, dir, n) && (p[n] == '/' || p[n] == 0);
}
static int writable_path(const char *p)
{
    extern char w32_drive_c[1024];
    if (!*w32_game_overlay) return 1;                     /* no overlay: the game runs from a folder it may change */
    return inside(p, w32_drive_c) || inside(p, w32_game_overlay);
}
/* a game-folder path: where it is or would be in the overlay, and whether the expansion layer or the game folder has
 * it (what shows once the overlay copy is gone); 0 for other paths */
static int lower_copy(const char *win, char *ov, int want_dir)
{
    char lo[2048]; struct stat st;
    if (!*w32_game_overlay || w32_host_path(win, ov, 2048, 2) || !inside(ov, w32_game_overlay)) return 0;
    if (host_path(win, lo, sizeof lo, 0, w32_game_layer, "") || stat(lo, &st)) return 0;   /* (the layer as the top) */
    return want_dir ? S_ISDIR(st.st_mode) : !S_ISDIR(st.st_mode);
}
IMPL(kernel32, RemoveDirectoryA)
{
    char p[2048], ov[2048]; struct stat st;
    if (host(c, ARG(0), p, 0) || stat(p, &st) || !S_ISDIR(st.st_mode)) { w32_set_last_error(c, 2); RET(0, 1); }
    if (lower_copy(GS(ARG(0)), ov, 1)) { w32_set_last_error(c, 145); RET(0, 1); }   /* the game's own folder below: not empty */
    if (!writable_path(p)) { w32_set_last_error(c, 5); RET(0, 1); }
    if (rmdir(p)) { w32_set_last_error(c, errno == ENOTEMPTY || errno == EEXIST ? 145 : 5); RET(0, 1); }
    RET(1, 1);
}
IMPL(kernel32, DeleteFileA)
{
    char p[2048], ov[2048]; struct stat st;
    if (host(c, ARG(0), p, 0) || lstat(p, &st) || S_ISDIR(st.st_mode)) { w32_set_last_error(c, 2); RET(0, 1); }
    int lower = lower_copy(GS(ARG(0)), ov, 0);               /* a game file: marked deleted, or the copy below comes back */
    if (!lower && !writable_path(p)) { w32_set_last_error(c, 5); RET(0, 1); }
    if (lower && mark_deleted(ov)) { w32_set_last_error(c, 5); RET(0, 1); }
    if (writable_path(p) && unlink(p)) { w32_set_last_error(c, 5); RET(0, 1); }
    RET(1, 1);
}
IMPL(kernel32, MoveFileA)
{
    char a[2048], b[2048], ov[2048]; struct stat st;
    if (host(c, ARG(0), a, 0) || host(c, ARG(1), b, 1)) RET(0, 2);
    if (!writable_path(a)) { w32_set_last_error(c, 5); RET(0, 2); }
    if (!stat(b, &st)) { w32_set_last_error(c, 183); RET(0, 2); }
    keep_version(a);                                          /* a save about to be replaced (or moved away) */
    int lower = lower_copy(GS(ARG(0)), ov, 0);               /* moved away: the copy below stays hidden */
    if (lower && mark_deleted(ov)) { w32_set_last_error(c, 5); RET(0, 2); }
    if (rename(a, b)) { w32_set_last_error(c, 2); RET(0, 2); }
    RET(1, 2);
}
IMPL(kernel32, GetDriveTypeA) { RET(3, 1); }                              /* DRIVE_FIXED */
IMPL(kernel32, GetLogicalDriveStringsA)
{
    if (ARG(0) < 5) RET(5, 2);
    memcpy(GP(ARG(1)), "C:\\\0\0", 5); RET(4, 2);
}
IMPL(kernel32, GetVolumeInformationA)
{
    uint32_t name = ARG(1), nsz = ARG(2), serial = ARG(3), maxlen = ARG(4), flags = ARG(5), fs = ARG(6), fsz = ARG(7);
    if (name && nsz) copy_out(c, "MAC", name, nsz);
    if (serial) rt_w32(G_MEM, serial, 0x1234abcd);
    if (maxlen) rt_w32(G_MEM, maxlen, 255);
    if (flags) rt_w32(G_MEM, flags, 0x3);
    if (fs && fsz) copy_out(c, "NTFS", fs, fsz);
    RET(1, 8);
}
IMPL(kernel32, GetDiskFreeSpaceExA)
{
    for (int k = 1; k <= 3; k++) if (ARG(k)) rt_w64(G_MEM, ARG(k), 64ull << 30);
    RET(1, 4);
}
IMPL(kernel32, GetTempFileNameA)
{
    static uint32_t n = 1; uint32_t u = ARG(2) ? ARG(2) : n++;
    char s[2048]; snprintf(s, sizeof s, "%s\\%.3s%X.tmp", GS(ARG(0)), GS(ARG(1)), u & 0xffff);
    copy_out(c, s, ARG(3), 260);
    if (!ARG(2)) { char p[2048]; if (!w32_host_path(s, p, sizeof p, 1)) { int fd = open(p, O_CREAT | O_WRONLY, 0644); if (fd >= 0) close(fd); } }
    RET(u, 4);
}

/* ---- file handles ---- */
typedef struct File { int fd; char path[1024]; int is_dir; } File;
static uint64_t ft_from_ts(struct timespec t)
{
    if (w32_deterministic) return 132000000000000000ull;          /* harness: file times must not differ between runs */
    return ((uint64_t)t.tv_sec + 11644473600ull) * 10000000ull + (uint64_t)t.tv_nsec / 100;
}
IMPL(kernel32, CreateFileA)
{
    uint32_t access = ARG(1), disp = ARG(4), flags = ARG(5); char p[2048]; struct stat st;
    /* only opens that write (or create/truncate) go to the data folder's overlay of the game folder; plain reads use
     * the file where it is, so the game's archives are never copied */
    int writes = (access & (0x40000000u | 0x10000000u)) || disp == 1 || disp == 2 || disp == 5;
    if (host(c, ARG(0), p, writes)) RET(0xffffffffu, 7);
    if (!writes && stat(p, &st) && disp == 4 && host(c, ARG(0), p, 1)) RET(0xffffffffu, 7);   /* OPEN_ALWAYS creating it */
    int exists = !stat(p, &st), isdir = exists && S_ISDIR(st.st_mode);
    if (isdir && !(flags & 0x02000000)) { w32_set_last_error(c, 5); RET(0xffffffffu, 7); }
    int of = (access & 0x40000000) ? ((access & 0x80000000) ? O_RDWR : O_WRONLY) : O_RDONLY;
    if (isdir) of = O_RDONLY;
    switch (disp) {
    case 1: if (exists) { w32_set_last_error(c, 80); RET(0xffffffffu, 7); } of |= O_CREAT | O_EXCL; break;
    case 2: of |= O_CREAT | O_TRUNC; break;
    case 3: if (!exists) { w32_set_last_error(c, 2); RET(0xffffffffu, 7); } break;
    case 4: of |= O_CREAT; break;
    case 5: if (!exists) { w32_set_last_error(c, 2); RET(0xffffffffu, 7); } of |= O_TRUNC; break;
    }
    if ((of & O_CREAT) && !(access & 0x40000000)) of = (of & ~O_ACCMODE) | O_RDWR;
    if ((of & O_TRUNC) && exists && !isdir) keep_version(p);
    int fd = open(p, of, 0644);
    if (fd < 0) { w32_set_last_error(c, errno == ENOENT ? 3 : 5); RET(0xffffffffu, 7); }
    File *f = calloc(1, sizeof *f); f->fd = fd; f->is_dir = isdir; snprintf(f->path, sizeof f->path, "%s", p);
    if (!writes && !isdir) save_opened(p);
    w32_set_last_error(c, (exists && (disp == 2 || disp == 4)) ? 183 : 0);
    uint32_t h = h_new(H_FILE, f);
    if (getenv("W32_FILELOG")) fprintf(stderr, "w32: CreateFileA(%s) -> %x fd %d (%s)\n", GS(ARG(0)), h, fd, p);
    RET(h, 7);
}
typedef struct Mapping Mapping;
static void mapping_release(Mapping *m);
void w32_file_closed(HObj *o)
{
    if (o->type == H_FILE) { File *f = o->p; close(f->fd); free(f); }
    else if (o->type == H_MAPPING) mapping_release(o->p);
}
/* With an OVERLAPPED, the file offset is its Offset/OffsetHigh (+8, +12), not the handle's pointer. The transfer is done at
 * once, as a disk file on a handle opened without FILE_FLAG_OVERLAPPED: Internal (+0) = the status, InternalHigh (+4) =
 * bytes moved, and its event (+16), if any, is set */
int w32_event_set(uint32_t h);
static ssize_t ov_io(uint32_t ov, int fd, void *p, uint32_t n, int write_)
{
    if (!ov) return write_ ? write(fd, p, n) : read(fd, p, n);
    off_t off = (off_t)(((uint64_t)rt_r32(G_MEM, ov + 12) << 32) | rt_r32(G_MEM, ov + 8));
    ssize_t r = write_ ? pwrite(fd, p, n, off) : pread(fd, p, n, off);
    if (r >= 0) lseek(fd, off + r, SEEK_SET);                /* a synchronous handle's pointer moves past it */
    rt_w32(G_MEM, ov, r >= 0 ? 0 : 0xc0000185u); rt_w32(G_MEM, ov + 4, r > 0 ? (uint32_t)r : 0);
    if (rt_r32(G_MEM, ov + 16)) w32_event_set(rt_r32(G_MEM, ov + 16));
    return r;
}
IMPL(kernel32, ReadFile)
{
    HObj *o = h_get(ARG(0), H_FILE); uint32_t buf = ARG(1), n = ARG(2), rd = ARG(3);
    if (!o) { w32_set_last_error(c, 6); RET(0, 5); }
    uint64_t ht = hitch_begin();
    ssize_t r = ov_io(ARG(4), ((File *)o->p)->fd, GP(buf), n, 0);
    if (ht) { hitch_end(HITCH_READ, ht); w32_hitch_n[HITCH_BYTES] += r > 0 ? (uint32_t)r : 0; }
    if (rd) rt_w32(G_MEM, rd, r > 0 ? (uint32_t)r : 0);
    RET(r >= 0, 5);
}
IMPL(kernel32, WriteFile)
{
    HObj *o = h_get(ARG(0), H_FILE); uint32_t buf = ARG(1), n = ARG(2), wr = ARG(3);
    if (!o) { w32_set_last_error(c, 6); RET(0, 5); }
    ssize_t r = ov_io(ARG(4), ((File *)o->p)->fd, GP(buf), n, 1);
    if (wr) rt_w32(G_MEM, wr, r > 0 ? (uint32_t)r : 0);
    RET(r >= 0, 5);
}
IMPL(kernel32, SetFilePointer)
{
    HObj *o = h_get(ARG(0), H_FILE); uint32_t hi = ARG(2), method = ARG(3);
    if (!o) { w32_set_last_error(c, 6); RET(0xffffffffu, 4); }
    int64_t off = hi ? (int64_t)(((uint64_t)rt_r32(G_MEM, hi) << 32) | ARG(1)) : (int64_t)(int32_t)ARG(1);
    off_t r = lseek(((File *)o->p)->fd, off, method == 0 ? SEEK_SET : method == 1 ? SEEK_CUR : SEEK_END);
    if (r < 0) { w32_set_last_error(c, 131); RET(0xffffffffu, 4); }
    if (hi) rt_w32(G_MEM, hi, (uint32_t)((uint64_t)r >> 32));
    w32_set_last_error(c, 0); RET((uint32_t)r, 4);
}
IMPL(kernel32, GetFileSize)
{
    HObj *o = h_get(ARG(0), H_FILE); struct stat st;
    if (!o || fstat(((File *)o->p)->fd, &st)) { w32_set_last_error(c, 6); RET(0xffffffffu, 2); }
    if (getenv("W32_FILELOG")) fprintf(stderr, "w32: GetFileSize(%x) fd %d %s -> %lld\n", ARG(0), ((File *)o->p)->fd, ((File *)o->p)->path, (long long)st.st_size);
    if (ARG(1)) rt_w32(G_MEM, ARG(1), (uint32_t)((uint64_t)st.st_size >> 32));
    RET((uint32_t)st.st_size, 2);
}
IMPL(kernel32, GetFileTime)
{
    HObj *o = h_get(ARG(0), H_FILE); struct stat st;
    if (!o || fstat(((File *)o->p)->fd, &st)) { w32_set_last_error(c, 6); RET(0, 4); }
    if (ARG(1)) rt_w64(G_MEM, ARG(1), ft_from_ts(st.st_birthtimespec));
    if (ARG(2)) rt_w64(G_MEM, ARG(2), ft_from_ts(st.st_atimespec));
    if (ARG(3)) rt_w64(G_MEM, ARG(3), ft_from_ts(st.st_mtimespec));
    RET(1, 4);
}
IMPL(kernel32, FlushFileBuffers) { RET(h_get(ARG(0), H_FILE) != 0, 1); }

/* ---- directory enumeration (case-insensitive name order, "." and ".." first, like NTFS) ---- */
typedef struct Find { char dir[3][1024]; int ndir; char **names; int n, pos, docs; } Find;   /* docs: see FindFirstFileA */
static int ci_cmp(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }
static void fill_find(Find *fd, const char *name, uint32_t out);
static void find_fill(Find *fd, const char *name, uint32_t out)          /* the entry, under the name the game sees */
{
    fill_find(fd, name, out);
    if (fd->docs && !strcasecmp(name, "Dungeon Siege LOA")) snprintf((char *)GP(out + 44), 260, "Dungeon Siege");   /* cFileName */
    if (getenv("W32_DIRLOG")) fprintf(stderr, "w32:   entry %s (attr %x)\n", (char *)GP(out + 44), rt_r32(G_MEM, out));
}
static void fill_find(Find *fd, const char *name, uint32_t out)
{
    char p[2048]; struct stat st; memset(GP(out), 0, 320);
    for (int k = 0; k < fd->ndir; k++) { snprintf(p, sizeof p, "%s/%s", fd->dir[k], name); if (!stat(p, &st)) break; }
    if (!stat(p, &st)) {
        rt_w32(G_MEM, out, S_ISDIR(st.st_mode) ? 0x10 : 0x20);
        rt_w64(G_MEM, out + 4, ft_from_ts(st.st_birthtimespec)); rt_w64(G_MEM, out + 12, ft_from_ts(st.st_atimespec));
        rt_w64(G_MEM, out + 20, ft_from_ts(st.st_mtimespec));
        rt_w32(G_MEM, out + 28, (uint32_t)((uint64_t)st.st_size >> 32)); rt_w32(G_MEM, out + 32, S_ISDIR(st.st_mode) ? 0 : (uint32_t)st.st_size);
    }
    snprintf((char *)GP(out + 44), 260, "%s", name);
}
int w32_hide_seefar;    /* set by the host when its draw distance setting is on */
IMPL(kernel32, FindFirstFileA)
{
    char win[2048], p[2048]; snprintf(win, sizeof win, "%s", GS(ARG(0)));
    for (char *s = win; *s; s++) if (*s == '/') *s = '\\';
    char *sl = strrchr(win, '\\'); const char *pat = sl ? sl + 1 : win;
    char dirwin[2048]; if (sl) snprintf(dirwin, sizeof dirwin, "%.*s", (int)(sl - win), win); else snprintf(dirwin, sizeof dirwin, ".");
    if (!*dirwin) snprintf(dirwin, sizeof dirwin, "\\");
    char dirs[3][2048]; int nd = w32_host_dirs(dirwin, dirs);
    if (!nd) { w32_set_last_error(c, 3); RET(0xffffffffu, 2); }
    (void)p;
    Find *fd = calloc(1, sizeof *fd); fd->ndir = nd; for (int k = 0; k < nd; k++) snprintf(fd->dir[k], sizeof fd->dir[k], "%s", dirs[k]);
    int cap = 64; fd->names = malloc(cap * sizeof *fd->names);
    const char *pt = !strcmp(pat, "*.*") ? "*" : pat;
    /* with the expansion, Documents\Dungeon Siege is Documents\Dungeon Siege LOA (see w32_host_path): a listing of
     * Documents shows that folder under the name "Dungeon Siege" (the game looks for its folder that way) and leaves
     * out the base game's own */
    size_t dl = strlen(dirwin);
    int docs = w32_loa_docs && dl >= 10 && !strcasecmp(dirwin + dl - 10, "\\Documents");
    int is_root = strlen(dirwin) <= 3;
    /* names marked deleted in the overlay (see whited_out): the expansion layer's and the game folder's copies are left out */
    size_t ovl = strlen(w32_game_overlay); char **gone = 0; int ngone = 0;
    for (int di = 0; di < nd; di++) {
        int lower = ovl && !(strncmp(dirs[di], w32_game_overlay, ovl) == 0 && (dirs[di][ovl] == '/' || !dirs[di][ovl]));
        DIR *d = opendir(dirs[di]); if (!d) continue;
        struct dirent *e;
        while ((e = readdir(d))) {
            if (!lower && ovl && !strncmp(e->d_name, ".wh.", 4) && e->d_name[4]) { gone = realloc(gone, (size_t)(ngone + 1) * sizeof *gone); gone[ngone++] = strdup(e->d_name + 4); }
            if (lower) { int g = 0; for (int j = 0; j < ngone && !g; j++) g = !strcasecmp(gone[j], e->d_name); if (g) continue; }
            if (is_root && (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))) continue;
            if (e->d_name[0] == '.' && strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) continue;    /* host dotfiles */
            if (docs && !strcasecmp(e->d_name, "Dungeon Siege")) continue;
            const char *shown = docs && !strcasecmp(e->d_name, "Dungeon Siege LOA") ? "Dungeon Siege" : e->d_name;
            if (fnmatch(pt, shown, FNM_CASEFOLD)) continue;
            if (w32_hide_seefar && !fnmatch("sf_seefar*.dsres", e->d_name, FNM_CASEFOLD)) continue;   /* built-in draw distance replaces it */
            int dup = 0; for (int j = 0; j < fd->n; j++) if (!strcasecmp(fd->names[j], e->d_name)) { dup = 1; break; }
            if (dup) continue;
            if (fd->n == cap) { cap *= 2; fd->names = realloc(fd->names, cap * sizeof *fd->names); }
            fd->names[fd->n++] = strdup(e->d_name);
        }
        closedir(d);
    }
    for (int j = 0; j < ngone; j++) free(gone[j]);
    free(gone);
    qsort(fd->names, (size_t)fd->n, sizeof *fd->names, ci_cmp);       /* "." and ".." sort first */
    if (getenv("W32_DIRLOG")) fprintf(stderr, "w32: FindFirstFile(%s) pattern %s: %d\n", win, pt, fd->n);
    if (!fd->n) { free(fd->names); free(fd); w32_set_last_error(c, 2); RET(0xffffffffu, 2); }
    fd->docs = docs;
    find_fill(fd, fd->names[0], ARG(1)); fd->pos = 1;
    RET(h_new(H_FIND, fd), 2);
}
IMPL(kernel32, FindNextFileA)
{
    HObj *o = h_get(ARG(0), H_FIND); if (!o) { w32_set_last_error(c, 6); RET(0, 2); }
    Find *fd = o->p;
    if (fd->pos >= fd->n) { w32_set_last_error(c, 18); RET(0, 2); }
    find_fill(fd, fd->names[fd->pos++], ARG(1)); RET(1, 2);
}
IMPL(kernel32, FindClose)
{
    HObj *o = h_get(ARG(0), H_FIND); if (!o) RET(0, 1);
    Find *fd = o->p; for (int k = 0; k < fd->n; k++) free(fd->names[k]);
    free(fd->names); free(fd); o->p = 0; h_close(ARG(0)); RET(1, 1);
}

/* ---- file mappings: the host file is mapped straight into guest memory ---- */
/* A mapping lives while a handle or a view has it (refs), as on Windows, and so does its name: OpenFileMappingA gives a
 * new handle to it. map_lock guards refs, the name list and the views; CloseHandle releases under hlock, so the order is
 * hlock, then map_lock, and nothing here makes a handle while holding map_lock. */
struct Mapping { int fd; uint32_t size, writable, refs; char name[64]; };
static pthread_mutex_t map_lock = PTHREAD_MUTEX_INITIALIZER;
static Mapping *mnamed[64]; static int nmnamed;
static void mapping_release(Mapping *m)
{
    pthread_mutex_lock(&map_lock);
    int last = --m->refs == 0;
    if (last) for (int k = 0; k < nmnamed; k++) if (mnamed[k] == m) { mnamed[k] = mnamed[--nmnamed]; break; }
    pthread_mutex_unlock(&map_lock);
    if (last) { if (m->fd >= 0) close(m->fd); free(m); }      /* (a view's pages stay: mmap keeps the file) */
}
void mapping_retain(void *p) { Mapping *m = p; pthread_mutex_lock(&map_lock); m->refs++; pthread_mutex_unlock(&map_lock); }   /* (core.c, under hlock) */
static Mapping *mapping_named(const char *name)              /* the live mapping of that name, one more reference */
{
    pthread_mutex_lock(&map_lock);
    Mapping *m = 0; for (int k = 0; k < nmnamed && !m; k++) if (!strcmp(mnamed[k]->name, name)) m = mnamed[k];
    if (m) m->refs++;
    pthread_mutex_unlock(&map_lock); return m;
}
IMPL(kernel32, CreateFileMappingA)
{
    uint32_t fh = ARG(0), prot = ARG(2), lo = ARG(4), name = ARG(5);
    if (name) {                                             /* that name exists: a handle to it (ERROR_ALREADY_EXISTS) */
        Mapping *e = mapping_named(GS(name));
        if (e) { uint32_t h = h_new(H_MAPPING, e); if (!h) { mapping_release(e); w32_set_last_error(c, 4); RET(0, 6); } w32_set_last_error(c, 183); RET(h, 6); }
    }
    Mapping *m = calloc(1, sizeof *m); m->writable = (prot & 0x0c) != 0; m->refs = 1;
    if (fh == 0xffffffffu) { m->fd = -1; m->size = lo; }              /* pagefile-backed (shared memory) */
    else {
        HObj *o = h_get(fh, H_FILE); struct stat st;
        if (!o) { free(m); w32_set_last_error(c, 6); RET(0, 6); }
        m->fd = dup(((File *)o->p)->fd);
        if (m->fd < 0 || fstat(m->fd, &st)) { if (m->fd >= 0) close(m->fd); free(m); w32_set_last_error(c, 4); RET(0, 6); }   /* out of descriptors */
        m->size = lo ? lo : (uint32_t)st.st_size;
        if (m->writable && (uint64_t)st.st_size < m->size) ftruncate(m->fd, m->size);
    }
    uint32_t h = h_new(H_MAPPING, m);
    if (!h) { mapping_release(m); w32_set_last_error(c, 4); RET(0, 6); }
    if (name) {
        snprintf(m->name, sizeof m->name, "%s", GS(name));
        pthread_mutex_lock(&map_lock);
        if (nmnamed < 64) mnamed[nmnamed++] = m; else fprintf(stderr, "w32: more than 64 named mappings: %s can't be opened by name\n", m->name);
        pthread_mutex_unlock(&map_lock);
    }
    w32_set_last_error(c, 0); RET(h, 6);
}
IMPL(kernel32, OpenFileMappingA)
{
    Mapping *m = mapping_named(GS(ARG(2))); if (!m) { w32_set_last_error(c, 2); RET(0, 3); }
    uint32_t h = h_new(H_MAPPING, m); if (!h) { mapping_release(m); w32_set_last_error(c, 4); RET(0, 3); }
    RET(h, 3);
}
typedef struct View { uint32_t addr, size; Mapping *m; } View;
static View *views; static int nviews, cap_views;           /* (map_lock) */
static uint32_t map_view(Ctx *c, uint32_t h, uint32_t access, uint32_t offlo, uint32_t n, uint32_t want)
{
    extern void *w32_mapping_ref(uint32_t h); Mapping *m = w32_mapping_ref(h);   /* (core.c: looked up under hlock) */
    if (!m) { w32_set_last_error(c, 6); return 0; }
    /* within the mapping, as Windows checks: an offset past the end, or a size beyond it, fails */
    if (offlo > m->size || (n && (uint64_t)offlo + n > m->size) || (!n && offlo == m->size)) { mapping_release(m); w32_set_last_error(c, 5); return 0; }
    if (!n) n = m->size - offlo;
    uint32_t sz = (n + 0xfff) & ~0xfffu;
    uint32_t a = vm_alloc(want, sz, 0x3000, (access & 2) ? 4 : 2);
    if (!a) { mapping_release(m); w32_set_last_error(c, 8); return 0; }
    if (m->fd >= 0) {
        int wr = (access & 2) && m->writable;
        void *r = mmap(G_MEM + a, sz, PROT_READ | PROT_WRITE, MAP_FIXED | (wr ? MAP_SHARED : MAP_PRIVATE), m->fd, offlo);
        if (r == MAP_FAILED) { vm_free(a, 0, 0x8000); mapping_release(m); w32_set_last_error(c, 5); return 0; }
    }
    pthread_mutex_lock(&map_lock);                              /* every view is recorded, so UnmapViewOfFile finds it */
    if (nviews == cap_views) { cap_views = cap_views ? 2 * cap_views : 256; views = realloc(views, (size_t)cap_views * sizeof *views); }
    views[nviews++] = (View){a, sz, m};
    pthread_mutex_unlock(&map_lock);
    return a;
}
IMPL(kernel32, MapViewOfFile) { RET(map_view(c, ARG(0), ARG(1), ARG(3), ARG(4), 0), 5); }
IMPL(kernel32, MapViewOfFileEx) { RET(map_view(c, ARG(0), ARG(1), ARG(3), ARG(4), ARG(5)), 6); }
IMPL(kernel32, UnmapViewOfFile)
{
    uint32_t a = ARG(0); View v = {0};
    pthread_mutex_lock(&map_lock);
    for (int k = 0; k < nviews; k++) if (views[k].addr == a) { v = views[k]; views[k] = views[--nviews]; break; }
    pthread_mutex_unlock(&map_lock);
    if (!v.m) { w32_set_last_error(c, 487); RET(0, 1); }    /* ERROR_INVALID_ADDRESS */
    msync(G_MEM + a, v.size, MS_ASYNC);
    vm_free(a, 0, 0x8000);                                      /* replaces the file pages with fresh zero pages */
    mapping_release(v.m); RET(1, 1);
}
int w32_file_fd(uint32_t h) { HObj *o = h_get(h, H_FILE); return o ? ((File *)o->p)->fd : -1; }
