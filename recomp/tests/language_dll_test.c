/* The translated Language.dll (runtime/win32/langdll.c), on resource-only DLLs made here:
 * - French: opened under both names the game uses, its strings, custom resources and languages read, the user's language
 *   follows it, and the executable's own resources still come from the executable;
 * - its language is found the way the game finds it: by enumerating types, names and languages and stopping at the first;
 * - none, an English or Russian (not code page 1252) one, DS_LANGUAGE_DLL=0, and cut-off or damaged files: LoadLibrary
 *   fails and the language is English, as before.
 * An argument is a real DLL to open as well (strings 100 and 117 "Quitter la partie", "Epee a deux mains" with accents).
 * The link fixture (guest memory, stubs) is the thread lifecycle test's. */
#define main thread_lifecycle_main
#include "thread_lifecycle_test.c"
#undef main
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
__thread uint32_t rt_host_rc;                       /* (rt.c's: the arm64 callback code refers to it) */
/* the game's generated tables: no recompiled DLLs, no imports */
const struct rt_image { const char *name; uint32_t base, imp_first, imp_count; } rt_images[1] = {{"DungeonSiege.exe", 0, 0, 0}}; const unsigned rt_images_n = 1;
const struct rt_imp { uint32_t iat; const char *name; } rt_imptab[1] = {{0, 0}}; const unsigned rt_imptab_n = 0;
const struct impdef { const char *name; void (*fn)(Ctx *); } w32_impls[1] = {{0, 0}}; const unsigned w32_nimpls = 0;
#define F(n) void imp_##n(Ctx *)
F(kernel32_LoadLibraryExA); F(kernel32_LoadLibraryA); F(kernel32_FreeLibrary); F(kernel32_GetProcAddress); F(kernel32_FindResourceA); F(kernel32_FindResourceExA);
F(kernel32_LoadResource); F(kernel32_LockResource); F(kernel32_SizeofResource); F(kernel32_EnumResourceTypesA); F(kernel32_EnumResourceNamesA);
F(kernel32_EnumResourceLanguagesA); F(kernel32_GetUserDefaultLangID); F(kernel32_GetUserDefaultLCID); F(kernel32_IsValidLocale); F(user32_LoadStringA);
extern char w32_drive_c[1024], w32_game_overlay[1024], w32_game_dir[1024];
static uint32_t str_at, buf_at, stack; static char file[2048];
static uint32_t gstr(const char *s) { static uint32_t off; uint32_t a = str_at + off; strcpy((char *)G_MEM + a, s); off += (uint32_t)strlen(s) + 1; return a; }
static uint32_t call(Ctx *c, void (*f)(Ctx *), int n, const uint32_t *a)
{
    c->esp = stack; memset(G_MEM + stack, 0, 64); for (int k = 0; k < n; k++) rt_w32(G_MEM, stack + 4 + 4 * k, a[k]);
    f(c); assert(c->esp == stack + 4 + 4 * (uint32_t)n); return c->eax;
}
#define CALL(c, f, ...) call(c, imp_##f, (int)(sizeof((uint32_t[]){__VA_ARGS__}) / 4), (uint32_t[]){__VA_ARGS__})
static uint32_t user_lang(Ctx *c) { c->esp = stack; imp_kernel32_GetUserDefaultLangID(c); uint32_t a = c->eax; c->esp = stack; imp_kernel32_GetUserDefaultLCID(c); assert(c->eax == a); return a; }

/* ---- a PE image with two string blocks (ids 100 and 117), a named "WSTR" resource and version information ---- */
static uint8_t pe[0x3000]; static uint32_t at;
static void w16(uint32_t p, uint32_t v) { pe[p] = (uint8_t)v; pe[p + 1] = (uint8_t)(v >> 8); }
static void w32(uint32_t p, uint32_t v) { w16(p, v & 0xffff); w16(p + 2, v >> 16); }
#define RS 0x1000u                                  /* file offset and RVA of .rsrc: the same here */
static uint32_t dir(int named, int ids) { uint32_t d = at; w16(d + 12, (uint32_t)named); w16(d + 14, (uint32_t)ids); at += 16 + 8 * (uint32_t)(named + ids); return d; }
static void ent(uint32_t d, int k, uint32_t name, uint32_t to) { w32(d + 16 + 8 * (uint32_t)k, name); w32(d + 20 + 8 * (uint32_t)k, to); }
static uint32_t str16(const char *latin1) { uint32_t p = at, n = (uint32_t)strlen(latin1); w16(p, n); for (uint32_t k = 0; k < n; k++) w16(p + 2 + 2 * k, (uint8_t)latin1[k]); at += 2 + 2 * n; return p; }
static uint32_t data(uint32_t p, uint32_t n) { at = (at + 3) & ~3u; uint32_t e = at; w32(e, p); w32(e + 4, n); at += 16; return e; }
static uint32_t leaf(uint32_t lang, uint32_t entry) { at = (at + 3) & ~3u; uint32_t d = dir(0, 1); ent(d, 0, lang, entry - RS); return d; }
static uint32_t block(int slot, const char *s) { uint32_t p = at; for (int k = 0; k < 16; k++) str16(k == slot ? s : ""); uint32_t n = at - p; return data(p, n); }
#define SUB(d) (((d) - RS) | 0x80000000u)
static uint32_t wstr_lang = ~0u;                    /* the first resource's language, when it is not the others' */
static void make(uint32_t lang)
{
    memset(pe, 0, sizeof pe); at = RS;
    w16(0, 0x5a4d); w32(0x3c, 0x80); w32(0x80, 0x4550); w16(0x84, 0x14c); w16(0x86, 1); w16(0x94, 0xe0); w16(0x96, 0x2102);
    w16(0x98, 0x10b); w32(0x98 + 28, 0x10000000); w32(0x98 + 32, 0x1000); w32(0x98 + 36, 0x1000); w32(0x98 + 56, 0x3000); w32(0x98 + 60, 0x1000); w32(0x98 + 92, 16);
    w32(0x98 + 96 + 16, RS); w32(0x98 + 96 + 20, 0x2000);
    uint32_t s = 0x98 + 0xe0; memcpy(pe + s, ".rsrc", 5); w32(s + 8, 0x2000); w32(s + 12, RS); w32(s + 16, 0x2000); w32(s + 20, RS);
    uint32_t root = dir(1, 2), named = dir(0, 1), strs = dir(0, 2), vers = dir(0, 1);
    ent(root, 0, SUB(str16("WSTR")), SUB(named)); ent(root, 1, 6, SUB(strs)); ent(root, 2, 16, SUB(vers)); at = (at + 3) & ~3u;
    uint32_t a = block(4, "Quitter la partie"), b = block(5, "\xc9p\xe9" "e \xe0 deux mains"), raw = at; memcpy(pe + raw, "bonjour", 7); at += 8;
    uint32_t v = data(raw, 7), w = data(raw, 7);
    ent(strs, 0, 7, SUB(leaf(lang, a))); ent(strs, 1, 8, SUB(leaf(lang, b))); ent(named, 0, 1, SUB(leaf(wstr_lang == ~0u ? lang : wstr_lang, w))); ent(vers, 0, 1, SUB(leaf(0x409, v)));
    assert(at < sizeof pe);
}
static void save(const char *name, size_t n) { snprintf(file, sizeof file, "%s/%s", w32_game_dir, name); FILE *f = fopen(file, "wb"); assert(f && fwrite(pe, 1, n, f) == n && !fclose(f)); }

/* guest callback stand-in: EnumResource* call it with (module, type[, name[, language]], param) */
static uint32_t seen[8], nseen, seen_mod;
static void on_enum(Ctx *c, uint32_t fn) { seen_mod = rt_r32(G_MEM, c->esp + 4); if (nseen < 8) seen[nseen++] = rt_r32(G_MEM, c->esp + 4 * (fn - 0x100)); c->eax = 1; }

/* the game's own three callbacks (0x421e34, 0x421e4e, 0x421e6c): each returns what the enumeration inside it returned, and
 * the innermost keeps the language and returns FALSE, which has to end all three */
static uint32_t first_lang;
static void on_first(Ctx *c, uint32_t fn)
{
    uint32_t at = c->esp, a[4]; for (int k = 0; k < 4; k++) a[k] = rt_r32(G_MEM, at + 4 + 4 * (uint32_t)k);
    uint32_t keep = stack; stack -= 0x400;                      /* (nested calls: each its own arguments) */
    if (fn == 0x200) CALL(c, kernel32_EnumResourceNamesA, a[0], a[1], 0x201, a[2]);
    else if (fn == 0x201) CALL(c, kernel32_EnumResourceLanguagesA, a[0], a[1], a[2], 0x202, a[3]);
    else { first_lang = a[3] & 0xffff; c->eax = 0; }
    stack = keep; c->esp = at;
}
static uint32_t game_lang(Ctx *c, uint32_t h)
{
    first_lang = 0; w32_callback_hook = on_first;
    assert(!CALL(c, kernel32_EnumResourceTypesA, h, 0x200, 0)); w32_callback_hook = 0;
    return first_lang;
}
static const char *text(Ctx *c, uint32_t h, uint32_t id) { CALL(c, user32_LoadStringA, h, id, buf_at, 64); return (char *)G_MEM + buf_at; }
static void translated(Ctx *c, uint32_t lang)
{
    assert(user_lang(c) == lang);                            /* asked before the game opens the file */
    assert(CALL(c, kernel32_IsValidLocale, lang, 1) == 1);
    uint32_t h = CALL(c, kernel32_LoadLibraryExA, gstr("LANGUAGE.DLL"), 0, 2), b = h & ~1u; assert(h && (h & 1));
    assert(CALL(c, kernel32_LoadLibraryExA, gstr("..\\LANGUAGE.DLL"), 0, 2) == h && CALL(c, kernel32_LoadLibraryA, gstr("language")) == b);
    assert(!strcmp(text(c, h, 100), "Quitter la partie") && !strcmp(text(c, b, 117), "\xc9p\xe9" "e \xe0 deux mains"));
    assert(!*text(c, h, 101) && !*text(c, h, 5000));
    assert(CALL(c, user32_LoadStringA, h, 100, buf_at, 8) == 7 && !strcmp((char *)G_MEM + buf_at, "Quitter"));
    uint32_t r = CALL(c, kernel32_FindResourceA, h, 7, 6); assert(r > b);
    assert(CALL(c, kernel32_FindResourceExA, h, 6, 7, lang) == r && CALL(c, kernel32_FindResourceExA, h, 6, 7, 0) == r);
    uint32_t p = CALL(c, kernel32_LoadResource, h, r); assert(p > b && CALL(c, kernel32_LockResource, p) == p && CALL(c, kernel32_SizeofResource, h, r) >= 32 + 34);
    w32_callback_hook = on_enum;
    nseen = 0; assert(CALL(c, kernel32_EnumResourceNamesA, h, 6, 0x103, 0) && nseen == 2 && seen[0] == 7 && seen[1] == 8 && seen_mod == h);
    nseen = 0; assert(CALL(c, kernel32_EnumResourceLanguagesA, h, 6, 7, 0x104, 0) && nseen == 1 && seen[0] == lang);
    w32_callback_hook = 0;
    assert(game_lang(c, h) == lang);                         /* (the version information, last, is marked English) */
    assert(!CALL(c, kernel32_GetProcAddress, h, gstr("Anything")));
    assert(!strcmp(text(c, 0, 100), "own text") && !strcmp(text(c, w32_image_base, 100), "own text"));      /* the executable's */
    r = CALL(c, kernel32_FindResourceA, 0, 7, 6); assert(r - w32_image_base < 0x3000 && CALL(c, kernel32_LoadResource, 0, r) - w32_image_base < 0x3000);
    assert(CALL(c, kernel32_FreeLibrary, h) == 1 && !strcmp(text(c, h, 100), "Quitter la partie"));
    assert(!CALL(c, kernel32_LoadLibraryA, gstr("other.dll")));
}
static void english(Ctx *c)
{
    assert(user_lang(c) == 0x409 && !CALL(c, kernel32_IsValidLocale, 0x40c, 1));
    assert(!CALL(c, kernel32_LoadLibraryExA, gstr("LANGUAGE.DLL"), 0, 2) && !CALL(c, kernel32_LoadLibraryExA, gstr("..\\LANGUAGE.DLL"), 0, 2) && !CALL(c, kernel32_LoadLibraryA, gstr("LANGUAGE.DLL")));
    assert(!strcmp(text(c, 0, 100), "own text") && user_lang(c) == 0x409);
}
/* each case in its own process: the file is looked for once */
static void one(Ctx *c, const char *what, void (*check)(Ctx *), const char *opt)
{
    fflush(0); pid_t p = fork(); assert(p >= 0);
    if (!p) { if (opt) setenv("DS_LANGUAGE_DLL", opt, 1); check(c); fflush(0); _exit(0); }
    int st; assert(waitpid(p, &st, 0) == p);
    if (st) { printf("language dll: %s FAILED\n", what); exit(1); }
}
static void french(Ctx *c) { translated(c, 0x40c); }
static void spanish_first(Ctx *c) { assert(user_lang(c) == 0x40a); assert(game_lang(c, CALL(c, kernel32_LoadLibraryExA, gstr("LANGUAGE.DLL"), 0, 2)) == 0x40a); }
static void neutral_first(Ctx *c) { assert(user_lang(c) == 0x40c); assert(game_lang(c, CALL(c, kernel32_LoadLibraryExA, gstr("LANGUAGE.DLL"), 0, 2)) == 0); }   /* (the game then asks for the user's) */
static void forced(Ctx *c) { translated(c, 0x409); }
static void survives(Ctx *c) { user_lang(c); uint32_t h = CALL(c, kernel32_LoadLibraryExA, gstr("LANGUAGE.DLL"), 0, 2); for (uint32_t k = 0; h && k < 200; k++) text(c, h, k); }
static void real(Ctx *c)
{
    assert(user_lang(c) == 0x40c); uint32_t h = CALL(c, kernel32_LoadLibraryExA, gstr("LANGUAGE.DLL"), 0, 2); assert(h);
    assert(!strcmp(text(c, h, 100), "Quitter la partie") && !strcmp(text(c, h, 117), "\xc9p\xe9" "e \xe0 deux mains"));
}
int main(int argc, char **argv)
{
    G_MEM = mmap(0, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0); assert(G_MEM != MAP_FAILED);
    w32_process_heap = heap_create(0, 0); stack = vm_alloc(0, 1 << 20, 0x3000, 4) + 0x8000; str_at = vm_alloc(0, 1 << 16, 0x3000, 4); buf_at = vm_alloc(0, 4096, 0x3000, 4);
    Ctx c = {.fs_base = w32_new_thread_teb(stack, stack + 4096)};
    char top[] = "/tmp/ds-language-XXXXXX"; assert(mkdtemp(top)); snprintf(w32_game_dir, 1024, "%s", top); snprintf(w32_drive_c, 1024, "%s/c", top);
    /* the executable: English, "own text" as string 100 */
    make(0x409); uint32_t p = at; at = RS + 0x1800; uint32_t e = block(4, "own text"); at = p; (void)p;
    w32_image_base = 0x400000; w32_image_size = 0x3000; vm_register(w32_image_base, 0x10000, 0x1000000); memcpy(G_MEM + w32_image_base, pe, sizeof pe);
    { uint32_t c7 = 0; for (uint32_t k = RS; k < RS + 0x1800; k += 4) if (rt_r32(G_MEM, w32_image_base + k) == 7 && rt_r32(G_MEM, w32_image_base + k + 8) == 8) c7 = k; assert(c7);
      uint32_t lf = RS + (rt_r32(G_MEM, w32_image_base + c7 + 4) & 0x7fffffff); rt_w32(G_MEM, w32_image_base + lf + 20, e - RS); }

    one(&c, "no file", english, 0);
    make(0x409); save("Language.dll", sizeof pe); one(&c, "an English file", english, 0); one(&c, "an English file, forced", forced, "1");
    make(0x40c); save("Language.dll", sizeof pe); one(&c, "a French file", french, 0); one(&c, "a French file, turned off", english, "0");
    wstr_lang = 0x40a; make(0x40c); save("Language.dll", sizeof pe); one(&c, "a French file whose first resource is Spanish", spanish_first, 0);
    wstr_lang = 0x409; make(0x40c); save("Language.dll", sizeof pe); one(&c, "a French file whose first resource is English", english, 0);
    wstr_lang = 0; make(0x40c); save("Language.dll", sizeof pe); one(&c, "a French file whose first resource is neutral", neutral_first, 0); wstr_lang = ~0u;
    make(0x419); save("Language.dll", sizeof pe); one(&c, "a Russian file", english, 0);
    for (size_t n = 0; n < sizeof pe; n += 509) { save("Language.dll", n); one(&c, "a cut-off file", english, 0); }
    srand(1);                                                                   /* damaged: refused or harmless, never a crash */
    for (int k = 0; k < 1500; k++) { make(0x40c); for (int j = 0; j < 3; j++) { uint32_t q = rand() % 2 ? RS + (uint32_t)rand() % 0x400 : 0x3c + (uint32_t)rand() % 0x160; pe[q] = (uint8_t)rand(); } save("Language.dll", sizeof pe); one(&c, "a damaged file", survives, 0); }
    if (argc > 1) { FILE *f = fopen(argv[1], "rb"); assert(f); size_t n = fread(pe, 1, sizeof pe, f); assert(n && feof(f)); fclose(f); save("Language.dll", n); one(&c, "the real DLL", real, 0); puts("language dll: real DLL read"); }
    assert(!unlink(file) && !rmdir(top));
    puts("language dll: French text, language, English unchanged and damaged files passed");
    return 0;
}
