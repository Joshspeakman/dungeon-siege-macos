/* Saves made in another language: a loaded game's stored text, put into the language the game is played in.
 *
 * The engine translates an object's name, description and class when the object is made, and a save keeps the result: a
 * sword found in the English game stays "Long Sword" when the save is opened in the French one. The journal is the same.
 *
 * What a save also keeps is where each text came from: the object's template (or its placement in the map) and the names
 * of the enchantments on it. So when a save is loaded, every object's text is made again by the engine's own steps, as
 * for a new object, and needs only the text of the language installed: any language to any other, English included.
 * The journal's text is read again from the map's quests, as when a game starts.
 *
 * Only memory changes. The file keeps its text until the player saves again, and before the first change it is copied to
 * "Save Backups" (w32_save_backup, files.c); if that fails, the save stays in the language it was made in. A hero's name is the player's own, and is
 * left alone. An enchantment that no longer exists (a mod taken out) leaves its item's name as it was.
 *
 * DS_SAVE_LANGUAGE=0 leaves everything as saved; DS_SAVELANG_LOG=1 prints what was changed.
 * Addresses are the GOG 1.11.1 executable's, which the build verifies by checksum. */
#include "ext.h"
#include <strings.h>

#define FX(name) ({ static uint32_t _a; if (!_a) _a = ext_export(name); _a; })
#define G32(a) rt_r32(G_MEM, (a))
#define GO_XFER          0x5b0a1bu   /* bool Go::XferComponents(FuBi::PersistContext&): one object's components */
#define VICTORY_XFER     0x5bb38eu   /* bool Victory::Xfer(FuBi::PersistContext&): quests and chapters */
#define PERSIST_RESTORE  8           /* PersistContext: nonzero while a save is read */
#define TEMPLATE_NAME    0x536285u   /* GoCommon: gpwstring (out) of the template's translated name; sets the word gender */
#define COLUMN_GET       0x534eb2u   /* column key {next, name, index}: gpstring& of a component record */
#define WIDEN            0x411fe5u   /* gpwstring& (out, const gpstring&, 0) */
#define WASSIGN          0x402410u   /* gpwstring::assign(const wchar_t*, size_t) */
#define WFREE            0x402cb6u   /* ~gpwstring */
#define SHARED_SET       0x53a597u   /* shared wide string = const gpwstring& */
#define FIND_MODIFIER    0x5f118au   /* PContentDb: Modifier* by name */
#define GENDER_FIND      0x5f7a0du   /* Modifier's names by word gender: map::find(iterator& out, const gpwstring&) */
#define SET_CLASS        0x5ab841u   /* Rules: an actor's class name from its skills (Goid) */
#define TRANSLATE        0x42d2a6u   /* gpwstring& (out, const wchar_t* English) */
#define FUEL_GET_WIDE    0x45d816u   /* FuelHandle::Get(const char* key, gpwstring&, bool) */
#define FUEL_GET_INT     0x445ae1u
#define FUEL_NAME        0x443853u
#define FUEL_CHILDREN    0x43b69cu   /* child blocks (vector<FuelHandle>&, depth) */
#define FUEL_CHILDREN_FREE 0x43c169u
#define WORLD_MAP        0x7a0634u
#define PCONTENT_DB      0x7a09a8u
#define RULES            0x7a077cu
#define HAS_TRANSLATION  0x79d890u   /* names carry word genders */
#define EMPTY_W          0x72067cu   /* L"" */

#define SHARED(at) ({ uint32_t _s = G32(at); _s ? G32(_s) : 0; })   /* a shared string: a pointer to the string object */
static int logging(void) { static int v = -1; if (v < 0) v = getenv("DS_SAVELANG_LOG") != 0; return v; }
static uint32_t wlen(uint32_t p) { uint32_t n = 0; if (p) while (n < 65536 && rt_r16(G_MEM, p + 2 * n)) n++; return n; }
static int same(uint32_t a, uint32_t b)                /* two guest wide strings (0 = empty) */
{
    uint32_t n = wlen(a); return n == wlen(b) && (!n || !memcmp(GP(a), GP(b), 2 * n));
}
static void show(const char *what, uint32_t from, const uint16_t *to, uint32_t n)
{
    if (!logging()) return;
    fprintf(stderr, "savelang: %s \"", what);
    for (uint32_t i = 0, m = wlen(from); i < m && i < 90; i++) { uint16_t u = rt_r16(G_MEM, from + 2 * i); if (u < 0x80) fputc(u, stderr); else fprintf(stderr, "\\u%04x", u); }
    fprintf(stderr, "\" -> \"");
    for (uint32_t i = 0; i < n && i < 90; i++) { if (to[i] < 0x80) fputc(to[i], stderr); else fprintf(stderr, "\\u%04x", to[i]); }
    fprintf(stderr, "\"\n");
}

int w32_save_backup(void), w32_save_backup_failed(void);     /* files.c: the original is copied before the first change */

/* ---- one object ---- */
/* the shared string at `at` becomes the gpwstring at `now`, if it differs */
static void set_shared(Ctx *c, const char *what, uint32_t at, uint32_t now)
{
    if (same(SHARED(at), G32(now)) || !w32_save_backup()) return;
    show(what, SHARED(at), (const uint16_t *)GP(G32(now) ? G32(now) : EMPTY_W), wlen(G32(now)));
    ext_thiscall(c, SHARED_SET, at, 1, &now);
}
/* a modifier's name, in the form that agrees with the item's word gender (PContentDb::ApplyPContentRequest's rule) */
static uint32_t modifier_name(Ctx *c, uint32_t mod, uint32_t gender, uint32_t tmp)
{
    uint32_t name = SHARED(mod + 0x18);
    if (rt_r32(G_MEM, HAS_TRANSLATION) && wlen(G32(gender))) {
        uint32_t a[2] = {tmp, gender}; ext_thiscall(c, GENDER_FIND, mod + 0x1c, 2, a);
        uint32_t node = G32(tmp); if (node != G32(mod + 0x20)) name = G32(node + 0x14);
    }
    return name ? name : EMPTY_W;
}
static void object_loaded(Ctx *c, uint32_t go)
{
    uint32_t common = ext_thiscall(c, FX("?GetCommon@Go@@QAEPAVGoCommon@@XZ"), go, 0, 0);
    uint32_t actor = ext_thiscall(c, FX("?GetActor@Go@@QAEPAVGoActor@@XZ"), go, 0, 0);
    uint32_t magic = ext_thiscall(c, FX("?GetMagic@Go@@QAEPAVGoMagic@@XZ"), go, 0, 0);
    if (!common || !G32(common + 8) || !G32(G32(common + 8)) || !G32(G32(G32(common + 8)) + 0x20)) return;
    if (actor && (ext_thiscall(c, FX("?GetIsHero@GoActor@@QBE_NXZ"), actor, 0, 0) & 0xff)) goto hero;

    uint32_t record = G32(G32(G32(common + 8)) + 0x20), esp = c->esp, m[2] = {0, 0}; int known = 1;
    for (int k = 0; k < 2 && magic; k++) {             /* the enchantments in its name: prefix, suffix */
        uint32_t name = SHARED(magic + 0x24u + 4u * (uint32_t)k);
        if (!name || !rt_r8(G_MEM, name)) continue;
        m[k] = G32(PCONTENT_DB) ? ext_thiscall(c, FIND_MODIFIER, G32(PCONTENT_DB), 1, &name) : 0;
        if (!m[k]) known = 0;
    }
    c->esp -= 64; uint32_t base = c->esp, tmp = base + 8, out = base + 16, key = base + 24, word = base + 40;
    memset(GP(base), 0, 64);
    uint32_t gl = wlen(G32(common + 0x1c)), was_gender = c->esp - ((2 * gl + 2 + 15) & ~15u); c->esp = was_gender;
    if (gl) memcpy(GP(was_gender), GP(G32(common + 0x1c)), 2 * gl);
    rt_w16(G_MEM, was_gender + 2 * gl, 0);
    if (known) {
        uint32_t e[2] = {EMPTY_W, 0}; ext_thiscall(c, WASSIGN, common + 0x1c, 2, e);    /* TEMPLATE_NAME sets it when there is one */
        ext_thiscall(c, TEMPLATE_NAME, common, 1, &base);
        uint32_t part[3], n = 0, b = G32(base) ? G32(base) : EMPTY_W;
        uint32_t pre = m[0] ? modifier_name(c, m[0], common + 0x1c, tmp) : 0, suf = m[1] ? modifier_name(c, m[1], common + 0x1c, tmp) : 0;
        int pre_first = G32(PCONTENT_DB) && rt_r8(G_MEM, G32(PCONTENT_DB) + 0xb4u);     /* "Fine Sword", "Epee fine" */
        if (pre && pre_first) part[n++] = pre;
        part[n++] = b;
        if (pre && !pre_first) part[n++] = pre;
        if (suf) part[n++] = suf;
        if (n == 1) { if (wlen(b)) set_shared(c, "name", common + 0x14, base); }      /* no name in the template: the saved one stays */
        else {
            uint32_t len = n - 1, at = 0; for (uint32_t k = 0; k < n; k++) len += wlen(part[k]);
            uint32_t buf = c->esp - ((2 * len + 2 + 15) & ~15u); c->esp = buf;
            for (uint32_t k = 0; k < n; k++) {
                uint32_t l = wlen(part[k]); if (k) rt_w16(G_MEM, buf + 2 * at++, ' ');
                memcpy(GP(buf + 2 * at), GP(part[k]), 2 * l); at += l;
            }
            rt_w16(G_MEM, buf + 2 * at, 0);
            uint32_t a[2] = {buf, at}; ext_thiscall(c, WASSIGN, out, 2, a);
            set_shared(c, "enchanted name", common + 0x14, out);
            ext_thiscall(c, WFREE, out, 0, 0);
        }
        ext_thiscall(c, WFREE, base, 0, 0);
    }
    /* its description: the template's too, through a column key of our own (index -1: look the name up) */
    memcpy(GP(word), "description", 12); rt_w32(G_MEM, key + 4, word); rt_w32(G_MEM, key + 8, 0xffffffffu); rt_w32(G_MEM, tmp, 0);
    { uint32_t col = ext_thiscall(c, COLUMN_GET, key, 1, &record), a[3] = {tmp, col, 0};
      if (col) { ext_thiscall(c, WIDEN, 0, 3, a); set_shared(c, "description", common + 0x18, tmp); ext_thiscall(c, WFREE, tmp, 0, 0); } }
    if (w32_save_backup_failed()) { uint32_t a[2] = {was_gender, gl}; ext_thiscall(c, WASSIGN, common + 0x1c, 2, a); }     /* all as saved */
    c->esp = esp;
hero:
    if (actor && G32(RULES) && wlen(SHARED(actor + 0x44))) {
        uint32_t held = G32(actor + 0x44), was = SHARED(actor + 0x44), id = G32(go + 0x4c);      /* shared strings are never freed (one table) */
        ext_thiscall(c, SET_CLASS, G32(RULES), 1, &id);
        uint32_t now = SHARED(actor + 0x44);
        if (!same(was, now) && !w32_save_backup()) rt_w32(G_MEM, actor + 0x44, held);
        else if (!same(was, now)) show("class", was, (const uint16_t *)GP(now ? now : EMPTY_W), wlen(now));
    }
}

/* ---- the journal ---- */
/* Victory's quests and chapters {name, title, events, ...}; a vector is {allocator, begin, end, capacity} */
typedef struct { uint32_t list, size, name, title, events, esize, desc, speaker, active, blocks; const char *what; } Kind;
#define NO 0xffffffffu
static const Kind kinds[2] = {
    {0x2c, 0x54, 0x1c, 0x34, 0x00, 0x20, 0x04, 0x0c, 0x4c, 0x583b3cu, "quest"},      /* blocks: WorldMap's list of their blocks */
    {0x44, 0x30, 0x00, 0x08, 0x20, 0x14, 0x04, NO,   NO,   0x583b98u, "chapter"},
};
static uint32_t count(uint32_t vec, uint32_t size) { uint32_t b = G32(vec + 4), e = G32(vec + 8); return b && e > b && (e - b) / size < 4096 ? (e - b) / size : 0; }
static uint32_t cstr(Ctx *c, const char *t) { uint32_t n = (uint32_t)strlen(t) + 1; c->esp -= (n + 15) & ~15u; memcpy(GP(c->esp), t, n); return c->esp; }
/* the wide string at `at` = a block's text, translated as the map loader does it; what the map lacks stays as saved */
static void put(Ctx *c, const char *what, uint32_t block, const char *key, uint32_t at)
{
    uint32_t esp = c->esp, k = cstr(c, key); c->esp -= 16; uint32_t raw = c->esp, now = raw + 8; memset(GP(raw), 0, 16);
    uint32_t g[3] = {k, raw, 1}; ext_thiscall(c, FUEL_GET_WIDE, block, 3, g);
    if (wlen(G32(raw))) {
        uint32_t t[2] = {now, G32(raw)}; ext_thiscall(c, TRANSLATE, 0, 2, t);
        uint32_t n = wlen(G32(now)), a[2] = {G32(now), n};
        if (n && !same(G32(at), G32(now)) && w32_save_backup()) { show(what, G32(at), (const uint16_t *)GP(G32(now)), n); ext_thiscall(c, WASSIGN, at, 2, a); }
        ext_thiscall(c, WFREE, now, 0, 0);
    }
    ext_thiscall(c, WFREE, raw, 0, 0); c->esp = esp;
}
static uint32_t block_order(Ctx *c, uint32_t block)
{
    uint32_t esp = c->esp, k = cstr(c, "order"); c->esp -= 16; uint32_t v = c->esp, a[3] = {k, v, 1}; rt_w32(G_MEM, v, 0);
    ext_thiscall(c, FUEL_GET_INT, block, 3, a); v = G32(v); c->esp = esp; return v;
}
static void journal_loaded(Ctx *c, uint32_t victory)
{
    uint32_t map = G32(WORLD_MAP), esp = c->esp; if (!map || !G32(map + 4)) return;
    c->esp -= 32; uint32_t list = c->esp, events = list + 16; int seen = 0;
    for (const Kind *k = kinds; k < kinds + 2; k++) {
        memset(GP(list), 0, 16); ext_thiscall(c, k->blocks, map, 1, &list);
        for (uint32_t i = 0, m = count(list, 8); i < m; i++) {
            uint32_t block = G32(list + 4) + 8 * i, nm = ext_thiscall(c, FUEL_NAME, block, 0, 0), q = 0;
            for (uint32_t x = 0, n = count(victory + k->list, k->size); x < n && !q; x++) {
                uint32_t e = G32(victory + k->list + 4) + x * k->size, s = G32(e + k->name);
                if (nm && s && !strcasecmp(GS(nm), GS(s))) q = e;
            }
            if (!q) continue;
            seen++; put(c, k->what, block, "screen_name", q + k->title);
            memset(GP(events), 0, 16); uint32_t a[2] = {events, 1}; ext_thiscall(c, FUEL_CHILDREN, block, 2, a);
            for (uint32_t j = 0, ne = count(events, 8); j < ne; j++) {
                uint32_t eb = G32(events + 4) + 8 * j, order = block_order(c, eb);
                for (uint32_t x = 0, n = count(q + k->events, k->esize); x < n; x++) {
                    uint32_t e = G32(q + k->events + 4) + x * k->esize; if (G32(e) != order) continue;
                    if (k->active != NO && wlen(G32(q + k->active)) && same(G32(q + k->active), G32(e + k->desc))) put(c, "quest text", eb, "description", q + k->active);
                    put(c, "journal entry", eb, "description", e + k->desc);
                    if (k->speaker != NO) put(c, "speaker", eb, "speaker", e + k->speaker);
                    break;
                }
            }
            ext_thiscall(c, FUEL_CHILDREN_FREE, events, 0, 0);
        }
        ext_thiscall(c, FUEL_CHILDREN_FREE, list, 0, 0);
    }
    c->esp = esp; if (logging()) fprintf(stderr, "savelang: journal: %d quests and chapters found in the map\n", seen);
}

/* lift.py OVERRIDES: both functions are run as they are, with this work around them while a save is read */
int savelang_override(Ctx *c, uint32_t addr)
{
    static int off = -1; static __thread int inside;
    if (off < 0) { const char *e = getenv("DS_SAVE_LANGUAGE"); off = e && !strcmp(e, "0"); }
    uint32_t self = c->ecx, ctx = ARG(0);
    if (off || inside || !G32(ctx + PERSIST_RESTORE)) return 0;
    uint32_t ebx = c->ebx, esi = c->esi, edi = c->edi, ebp = c->ebp, r;
    inside = 1; r = ext_thiscall(c, addr, self, 1, &ctx);
    if (w32_save_backup_failed()) ;                        /* no safe copy of this save: it stays as it is */
    else if (addr == GO_XFER) object_loaded(c, self); else journal_loaded(c, self);
    inside = 0;
    c->ebx = ebx; c->esi = esi; c->edi = edi; c->ebp = ebp; c->eax = r; c->esp += 4 + 4; return 1;
}
