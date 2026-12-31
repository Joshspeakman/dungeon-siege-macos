/* Every character of the multiplayer game can be chosen for a single player game too.
 *
 * Both games have the same character screen (UICharacterSelect, [0x7a0870]). In multiplayer it offers the characters that
 * config/multiplayer.gas lists (in the original farmboy, farmgirl, dwarf and skeleton_good; in Legends of Aranna the half
 * giant and the Utraeans as well); in a single player game it offers the templates marked "is_hero", and only the two
 * farmers are. The dwarf and the skeleton have their faces and clothes in the single player defaults as well
 * (config/character_defaults.gas): nothing but the mark is missing. So the characters listed for multiplayer are given it, in
 * memory, with the game's own functions, once the game has read its templates. No file is changed, and a mod that lists
 * others has them offered too. One that looks like a character already offered (Legends of Aranna has the farmers twice) is
 * left out.
 *
 * The screen's list is made with the main menu and first used when the screen opens. The game only looks among the
 * descendants of the template "hero", and the dwarf isn't one, so whoever is missing is added to the list in between.
 * DS_ALL_HEROES=0 leaves the game as it is. */
#include "go.h"

#define CONTENT_DB   0x7a05c4u
#define SELECT       0x7a0870u                                       /* UICharacterSelect: heroes in a vector at +0x60, multiplayer +0x74, in use +0xac */
#define FIND         0x5252edu                                       /* ContentDb: a template by its name, kept loaded */
#define COMPONENT    0x5f8ea9u                                       /* a template's component by its name; its values (FuBi::Record) at +0x20 */
#define FIELD        0x45a105u                                       /* (of the record's layout, +4) a value's number by its name, or -1 */
#define GET_TEXT     0x45a1ccu                                       /* Record: (number, gpstring *, 0) */
#define SET_TEXT     0x45a2c0u                                       /* Record: (number, gpstring *) */
#define STRING_FREE  0x402cb6u

static uint32_t text(const char *s) { uint32_t g = heap_alloc(w32_process_heap, 8, (uint32_t)strlen(s) + 1); strcpy((char *)GP(g), s); return g; }   /* (kept) */
static uint32_t record(Ctx *c, uint32_t tmpl, const char *component)
{
    uint32_t n = text(component), p = tmpl ? ext_thiscall(c, COMPONENT, tmpl, 1, &n) : 0, d = p ? rt_r32(G_MEM, p) : 0;
    heap_free(w32_process_heap, n); return d ? rt_r32(G_MEM, d + 0x20) : 0;
}
static uint32_t field(Ctx *c, uint32_t rec, const char *name)
{
    if (!rec) return ~0u;
    uint32_t n = text(name), i = ext_thiscall(c, FIELD, rt_r32(G_MEM, rec + 4), 1, &n); heap_free(w32_process_heap, n); return i;
}
static void value(Ctx *c, uint32_t tmpl, const char *component, const char *name, char *out, size_t size)
{
    *out = 0; uint32_t rec = record(c, tmpl, component), i = field(c, rec, name); if (i == ~0u) return;
    uint32_t esp = c->esp, s = scratch(c, 16), a[3] = {i, s, 0}; memset(GP(s), 0, 16);
    if ((ext_thiscall(c, GET_TEXT, rec, 3, a) & 0xff) && rt_r32(G_MEM, s)) snprintf(out, size, "%s", GS(rt_r32(G_MEM, s)));
    ext_thiscall(c, STRING_FREE, s, 0, 0); c->esp = esp;
}
/* the names in config:multiplayer:characters, read as the character screen reads them (0x4f7c61) */
int heroes_listed(Ctx *c, char (*name)[64], int max)
{
    uint32_t esp = c->esp, s = scratch(c, 64), at = s, it = s + 16, key = s + 32, val = s + 40, path = text("config:multiplayer:characters"); int n = 0;
    memset(GP(s), 0, 64); ext_thiscall(c, 0x44375cu, at, 1, &path); heap_free(w32_process_heap, path);
    if (rt_r32(G_MEM, at)) {
        ext_thiscall(c, 0x42aea8u, it + 8, 0, 0); rt_w32(G_MEM, it, at); rt_w32(G_MEM, it + 4, 0);
        uint32_t a[2] = {key, val};
        if (ext_thiscall(c, 0x4467a5u, it, 0, 0) & 0xff)
            while (n < max && ext_thiscall(c, 0x496307u, it, 2, a)) { uint32_t v = rt_r32(G_MEM, val); if (v) snprintf(name[n++], 64, "%s", GS(v)); }
        ext_thiscall(c, STRING_FREE, val, 0, 0); ext_thiscall(c, STRING_FREE, key, 0, 0); ext_thiscall(c, STRING_FREE, it + 8, 0, 0);
    }
    ext_thiscall(c, 0x43b62bu, at, 0, 0); c->esp = esp; return n;
}
static char offered[34][64]; static int noffered;                    /* the characters, in the order they are offered */
static int mark(Ctx *c, uint32_t db)                                 /* 0: the list isn't there yet */
{
    static char name[32][64]; char looks[34][128]; int n = heroes_listed(c, name, 32); if (!n) return 0;
    static const char *const own[] = {"farmboy", "farmgirl"}; noffered = 0;
    for (int i = -2; i < n; i++) {
        const char *who = i < 0 ? own[i + 2] : name[i]; uint32_t arg = text(who), t = ext_thiscall(c, FIND, db, 1, &arg); heap_free(w32_process_heap, arg); if (!t) continue;
        char model[128], is[16]; value(c, t, "aspect", "model", model, 64); size_t l = strlen(model); model[l] = ' '; value(c, t, "actor", "screen_class", model + l + 1, sizeof model - l - 1);   /* the same body and calling: the same character (the Utraeans have the farmers' bodies) */
        value(c, t, "actor", "is_hero", is, sizeof is);
        int twice = 0; for (int k = 0; k < noffered; k++) twice |= !strcasecmp(looks[k], model);
        if (twice) continue;
        snprintf(looks[noffered], 128, "%s", model); snprintf(offered[noffered++], 64, "%s", who); if (i < 0 || !strcasecmp(is, "true")) continue;
        uint32_t rec = record(c, t, "actor"), f = field(c, rec, "is_hero"), a[2] = {f, gpstr(c, "true")}; if (f == ~0u) continue;
        ext_thiscall(c, SET_TEXT, rec, 2, a); value(c, t, "actor", "is_hero", is, sizeof is);
        if (getenv("DS_HOOKLOG")) fprintf(stderr, "heroes: %s (%s) can be chosen: %s\n", who, model, is);
    }
    return 1;
}
static int place_of(Ctx *c, uint32_t goid)                           /* in that order; a mod's own hero after them */
{
    uint32_t go = w32_callback(c, 0x51ef39u, 1, &goid), t = go ? ext_thiscall(c, FX("?GetTemplateName@Go@@QBEPBDXZ"), go, 0, 0) : 0;
    for (int i = 0; t && i < noffered; i++) if (!strcasecmp(offered[i], GS(t))) return i;
    return 99;
}
static void add(Ctx *c, uint32_t sel, const char *who)               /* as the screen adds one (0x4f7cc8, 0x4f7d1f) */
{
    uint32_t esp = c->esp, db = rt_r32(G_MEM, 0x7a05c8u), nobody = rt_r32(G_MEM, 0x7a1324u), arg = text(who), from = ext_thiscall(c, 0x53ee74u, db, 1, &arg); heap_free(w32_process_heap, arg);
    if (from && from != nobody) {
        uint32_t req = scratch(c, 0x80), a[2] = {from, rt_r32(G_MEM, 0x7a1300u)}, one = 1; memset(GP(req), 0, 0x80);
        ext_thiscall(c, 0x53aa9fu, req, 2, a); G_MEM[req + 0x30] |= 8;
        uint32_t go = ext_thiscall(c, FX("?CloneLocalGo@GoDb@@QAEPBUGoid_@@ABUGoCloneReq@@@Z"), db, 1, &req);
        if (go && go != nobody) { ext_thiscall(c, 0x5f926fu, sel + 0x60, 1, &one); rt_w32(G_MEM, rt_r32(G_MEM, sel + 0x64) - 4, go); }
    }
    c->esp = esp;
}
static void complete(Ctx *c, uint32_t sel)
{
    static uint32_t was[3]; uint32_t now[3] = {sel, rt_r32(G_MEM, sel + 0x60), rt_r32(G_MEM, sel + 0x64)}; if (!memcmp(was, now, 12) || now[1] == now[2]) return;
    char there[34] = {0}; for (uint32_t p = now[1]; p != now[2]; p += 4) { int k = place_of(c, rt_r32(G_MEM, p)); if (k < 34) there[k] = 1; }
    for (int i = 0; i < noffered; i++) if (!there[i]) add(c, sel, offered[i]);
    uint32_t a[2] = {1, 0}; ext_thiscall(c, 0x54547fu, rt_r32(G_MEM, 0x7a05c8u), 2, a);
    now[1] = rt_r32(G_MEM, sel + 0x60); now[2] = rt_r32(G_MEM, sel + 0x64); int n = (int)(now[2] - now[1]) / 4;
    for (int i = 1; i < n; i++) for (int k = i; k > 0; k--) {         /* (a handful) */
        uint32_t p = now[1] + 4 * (uint32_t)k, x = rt_r32(G_MEM, p - 4), y = rt_r32(G_MEM, p); if (place_of(c, x) <= place_of(c, y)) break;
        rt_w32(G_MEM, p - 4, y); rt_w32(G_MEM, p, x);
    }
    memcpy(was, now, 12); if (getenv("DS_HOOKLOG")) fprintf(stderr, "heroes: %d in the list\n", n);
}
float creator_height(Ctx *c, uint32_t go);                           /* creator.c */
static void fit(Ctx *c, uint32_t sel)                                /* the half giant's head is above the screen's upper edge: he is shown smaller */
{
    uint32_t b = rt_r32(G_MEM, sel + 0x60), i = rt_r32(G_MEM, sel + 0x68), m = sel + 0x78; if (b + 4 * i >= rt_r32(G_MEM, sel + 0x64)) return;
    uint32_t goid = rt_r32(G_MEM, b + 4 * i), go = w32_callback(c, 0x51ef39u, 1, &goid); float tall = go ? creator_height(c, go) : 0, want = tall > 1.75f ? 1.6f / tall : 1, x = rt_rf32(G_MEM, m), y = rt_rf32(G_MEM, m + 4), z = rt_rf32(G_MEM, m + 8), is = sqrtf(x * x + y * y + z * z);

    if (tall && is > 0.1f && fabsf(is - want) > 0.002f) { for (uint32_t k = 0; k < 9; k++) rt_wf32(G_MEM, m + 4 * k, rt_rf32(G_MEM, m + 4 * k) * want / is); if (getenv("DS_HOOKLOG")) fprintf(stderr, "heroes: %.2f m high, shown at %.2f\n", tall, want); }
}
void heroes_frame(Ctx *c)
{
    static int off = -1; static uint32_t marked; if (off < 0) { const char *e = getenv("DS_ALL_HEROES"); off = e && !strcmp(e, "0"); }
    uint32_t db = rt_r32(G_MEM, CONTENT_DB), sel = rt_r32(G_MEM, SELECT); if (off || !db || !sel) return;   /* the main menu is there: so are the templates */
    if (db == marked && (G_MEM[sel + 0x74] || (G_MEM[sel + 0xac] && rt_r32(G_MEM, rt_r32(G_MEM, 0x7a05c0u) + 0x20) != 0x14))) return;   /* 0x14: the character screen is open */
    uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, top = c->top;
    if (db != marked && mark(c, db)) marked = db;
    if (db == marked && !G_MEM[sel + 0x74] && !G_MEM[sel + 0xac]) complete(c, sel);
    if (db == marked && !G_MEM[sel + 0x74] && G_MEM[sel + 0xac]) fit(c, sel);
    c->eax = eax; c->ecx = ecx; c->edx = edx; c->top = top;
}
