/* Language.dll: the translated text of the game's non-English editions, a DLL the game opens for its resources only
 * (LoadLibraryEx "LANGUAGE.DLL", then "..\LANGUAGE.DLL"). Without it the game uses the English text in its own executable.
 *
 * It is player's data, not code: it is mapped into guest memory for the resource functions (resources.c) and nothing in
 * it runs.
 *
 * Its language is the game's own rule (0x421c5c): the first language of the first resource, in the file's order, whatever
 * Windows' language is; only when that is neutral (0) the user's (GetUserDefaultLangID). The game takes the strings in
 * exactly that language from it, and the [t:0x040c,n:text] and [t:0x040c,n:ui] blocks of that number from the language
 * folder of its archives (language.dsres; 0x421f8a). The user's language follows it here, as on a Windows of that language.
 *
 * An English Language.dll is left unopened, so English games run as they did before this file existed. So is one in a
 * language outside code page 1252 (Russian, Polish, ...): text is drawn in 1252 (text.c, gdi32.c), which would garble it.
 * DS_LANGUAGE_DLL=0 never opens one; DS_LANGUAGE_DLL=1 opens any. */
#include "w32.h"
#include <strings.h>

#define LANG_EN 0x409u
#define MAX_DLL (64u << 20)
static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
static struct { int looked; uint8_t *img; uint32_t size, base, lang; } L;    /* img: the mapped layout, until it is in guest memory */

static uint32_t r16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t r32(const uint8_t *p) { return r16(p) | r16(p + 2) << 16; }
static int fits(uint32_t at, uint32_t n, uint32_t size) { return at <= size && n <= size - at; }

/* ---- the file, laid out as Windows maps it; 0 if it isn't a 32-bit x86 PE file with everything in bounds ---- */
static uint8_t *map_pe(const char *path, uint32_t *size)
{
    FILE *f = fopen(path, "rb"); if (!f) return 0;
    uint8_t *d = 0, *img = 0; long n = 0;
    if (!fseek(f, 0, SEEK_END) && (n = ftell(f)) >= 0x40 && n <= (long)MAX_DLL && !fseek(f, 0, SEEK_SET) && (d = malloc((size_t)n)) &&
        fread(d, 1, (size_t)n, f) != (size_t)n) { free(d); d = 0; }
    fclose(f); if (!d) return 0;
    uint32_t len = (uint32_t)n, pe = r32(d + 0x3c), opt;
    if (r16(d) != 0x5a4d || !fits(pe, 24 + 96 + 8 * 3, len) || r32(d + pe) != 0x4550 || r16(d + pe + 4) != 0x14c) goto out;
    opt = pe + 24;
    uint32_t nsec = r16(d + pe + 6), sec = opt + r16(d + pe + 20), hdr = r32(d + opt + 60), sz = r32(d + opt + 56);
    if (r16(d + opt) != 0x10b || r32(d + opt + 92) < 3 || !fits(sec, 40 * nsec, len) || !sz || sz > MAX_DLL || hdr < sec + 40 * nsec || hdr > len || hdr > sz) goto out;
    if (!(img = calloc(1, sz))) goto out;
    memcpy(img, d, hdr);
    for (uint32_t k = 0; k < nsec; k++) {
        const uint8_t *s = d + sec + 40 * k;
        uint32_t vs = r32(s + 8), va = r32(s + 12), rs = r32(s + 16), ra = r32(s + 20), cp = vs && vs < rs ? vs : rs;
        if (!cp) continue;
        if (!fits(ra, cp, len) || !fits(va, cp, sz)) { free(img); img = 0; goto out; }
        memcpy(img + va, d + ra, cp);
    }
    *size = sz;
out:
    free(d); return img;
}

/* ---- its resources: every directory, name and entry checked (resources.c walks them unchecked), languages counted ---- */
typedef struct Langs { uint32_t id[32], n[32]; int count; } Langs;
#define NONE 0xffffffffu
static void count_lang(Langs *t, uint32_t id)
{
    int k = 0; while (k < t->count && t->id[k] != id) k++;
    if (k == t->count) { if (k == 32) return; t->id[k] = id; t->n[k] = 0; t->count++; }
    t->n[k]++;
}
static int walk(const uint8_t *img, uint32_t size, uint32_t root, uint32_t dir, int level, uint32_t type, uint32_t *first, Langs *text, Langs *ver)
{
    if (!fits(dir, 16, size)) return 0;
    uint32_t n = r16(img + dir + 12) + r16(img + dir + 14);
    if (!fits(dir + 16, 8 * n, size)) return 0;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t nm = r32(img + dir + 16 + 8 * k), to = r32(img + dir + 20 + 8 * k), off = to & 0x7fffffffu;
        if (nm & 0x80000000u) {
            uint32_t s = nm & 0x7fffffffu;
            if (s > size - root || !fits(root + s, 2, size) || !fits(root + s + 2, 2 * r16(img + root + s), size)) return 0;
        }
        if (off > size - root || !(to & 0x80000000u) != (level == 2)) return 0;       /* type, name, language, then the entry */
        if (level < 2) { if (!walk(img, size, root, root + off, level + 1, level ? type : nm, first, text, ver)) return 0; continue; }
        if (!fits(root + off, 16, size) || !fits(r32(img + root + off), r32(img + root + off + 4), size)) return 0;
        if (*first == NONE) *first = nm & 0xffff;
        count_lang(type == 16 ? ver : text, nm & 0xffff);
    }
    return 1;
}
/* the most used language that isn't English or neutral; 0: none */
static uint32_t foreign(const Langs *t)
{
    uint32_t best = 0, n = 0;
    for (int k = 0; k < t->count; k++) { uint32_t p = t->id[k] & 0x3ff; if (p && p != 9 && t->n[k] > n) { n = t->n[k]; best = t->id[k]; } }
    return best;
}

static int western(uint32_t lang)                             /* its Windows code page is 1252 */
{
    static const uint8_t ids[] = {0x03, 0x06, 0x07, 0x0a, 0x0b, 0x0c, 0x0f, 0x10, 0x13, 0x14, 0x16, 0x1d, 0x21, 0x2d, 0x36, 0x56};
    return memchr(ids, (int)(lang & 0x3ff), sizeof ids) != 0;
}

/* the game folder's own, wherever the game asks for it from; read once (lk held) */
static void look(void)
{
    if (L.looked) return;
    L.looked = 1; L.lang = LANG_EN;
    const char *opt = getenv("DS_LANGUAGE_DLL"); if (opt && !strcmp(opt, "0")) return;
    char path[2048]; uint32_t size = 0;
    if (w32_host_path("C:\\GOG Games\\Dungeon Siege\\Language.dll", path, sizeof path, 0)) return;
    FILE *f = fopen(path, "rb"); if (!f) return;                  /* none: most copies of the game */
    fclose(f);
    uint8_t *img = map_pe(path, &size); uint32_t lang = NONE; Langs text = {.count = 0}, ver = {.count = 0};
    uint32_t pe = img ? r32(img + 0x3c) : 0, rsrc = img ? r32(img + pe + 24 + 96 + 8 * 2) : 0;
    if (!img || !rsrc || rsrc > size || !walk(img, size, rsrc, rsrc, 0, 0, &lang, &text, &ver) || lang == NONE) {
        fprintf(stderr, "w32: Language.dll can't be read: the game's English text is used\n"); free(img); return;
    }
    if (!lang) lang = foreign(&text);                     /* neutral: the game asks for the user's language, so what the file has */
    if (!lang) lang = foreign(&ver);
    if ((lang & 0x3ff) == 9) lang = 0;
    if (!western(lang) && !(opt && !strcmp(opt, "1"))) {
        if (!lang) fprintf(stderr, "w32: Language.dll is marked English: the game's own text is used (DS_LANGUAGE_DLL=1 opens it)\n");
        else fprintf(stderr, "w32: Language.dll is in a language (%x) whose letters can't be drawn yet: the game's English text is used\n", lang);
        free(img); return;
    }
    if (lang) L.lang = lang;
    L.img = img; L.size = size;
}
uint32_t w32_game_lang(void) { pthread_mutex_lock(&lk); look(); uint32_t r = L.lang; pthread_mutex_unlock(&lk); return r; }

uint32_t w32_lang_library(const char *name, uint32_t flags)
{
    const char *s = name; for (const char *p = name; *p; p++) if (*p == '\\' || *p == '/') s = p + 1;
    if (strcasecmp(s, "language.dll") && strcasecmp(s, "language")) return 0;
    pthread_mutex_lock(&lk); look();
    if (L.img && !L.base && (L.base = vm_alloc(0, L.size, 0x3000, 4))) {
        memcpy(G_MEM + L.base, L.img, L.size); free(L.img); L.img = 0;
        fprintf(stderr, "w32: Language.dll opened (language %x)\n", L.lang);
    }
    uint32_t b = L.base; pthread_mutex_unlock(&lk);
    return b ? b | ((flags & 2) != 0) : 0;                        /* LOAD_LIBRARY_AS_DATAFILE handles have bit 0 set */
}
uint32_t w32_lang_module(uint32_t h) { return L.base && (h & ~1u) == L.base ? L.base : 0; }
uint32_t w32_lang_module_at(uint32_t a) { return L.base && a - L.base < L.size ? L.base : 0; }
