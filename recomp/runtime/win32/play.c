/* Playing the world with a controller: whom the hero goes for, attacking and talking, spells, weapons, the companions and
 * their orders. Walking is pad.c, the camera view.c; the host (host/controller.h) counts the buttons.
 *
 * One character is played, the one that is selected. The nearest enemy ahead of it is its target, and without one the
 * nearest thing or person there. The game marks it as it marks what is under the pointer, because for the time a frame is
 * drawn it is on the game's list of those (mark()): the ring and the glow are its own. A gives the order a click on
 * it would give (UICommands, 0x5116be), a spell button the order of the game's cast command.
 *
 * The others guard the one that is played (GoMind::RSGuard), and fight by the orders they have, which are the game's own
 * three settings. The one that is played does what it is told: what its own brain would start, an attack on somebody out of
 * its reach or a walk, is turned down (play_unasked). Nothing is added to anybody, so a save made this way is an ordinary
 * save. The mouse takes over whenever it is moved (pad_state.hands), with no controller connected none of this runs. */
#include "view.h"
#include <stdarg.h>

volatile PadHud pad_hud;
extern uint32_t pad_hero;                                            /* pad.c: the one being played */
void pad_ordered(void);                                              /* pad.c: an order was given: walking waits for it until the stick turns away */
int camera_forward(Ctx *c, V3 *fwd);
void w32_camera_turn(double points);                                 /* hooks.c: 360 are the rotate key held for a second */

enum { MELEE, RANGED, SPELL_1, SPELL_2 };                            /* eInventoryLocation: the four slots beside a portrait */
#define MIND(go) rt_r32(G_MEM, (go) + 0x34)
#define ASPECT(go) rt_r32(G_MEM, (go) + 4)
#define INVENTORY(go) rt_r32(G_MEM, (go) + 0x2c)
#define GOID(go) rt_r32(G_MEM, (go) + 0x4c)
#define HAS(go, fn) (ext_thiscall(c, FX(fn), (go), 0, 0) & 0xff)

/* ---------------------------------------------------------------- names and numbers of the game */
static struct { int looked; uint32_t guard, follow, patrol, flee, attack[6], cast, cast_at, reflex, move[3], fight[3], pick[4]; } k;
static void constants(Ctx *c)
{
    if (k.looked) return;
    k.looked = 1;
    static const char *const attacks[] = {"jat_attack_object", "jat_attack_object_melee", "jat_attack_object_ranged", "jat_attack_position", "jat_attack_position_melee", "jat_attack_position_ranged"};
    static const char *const moves[] = {"mo_free", "mo_limited", "mo_hold"}, *const fights[] = {"co_free", "co_limited", "co_hold"}, *const picks[] = {"fo_closest", "fo_farthest", "fo_weakest", "fo_strongest"};
    int ok = 1;
#define FIND(type, name, to) do { if (!enum_lookup(c, type, name, &(to))) { (to) = 0xfffffffeu; ok = 0; LOG("%s is unknown\n", name); } } while (0)
    FIND("eJobAbstractType", "jat_guard", k.guard); FIND("eJobAbstractType", "jat_follow", k.follow); FIND("eJobAbstractType", "jat_patrol", k.patrol);
    FIND("eJobAbstractType", "jat_flee_from_object", k.flee); FIND("eJobAbstractType", "jat_cast", k.cast); FIND("eJobAbstractType", "jat_cast_position", k.cast_at);
    FIND("eActionOrigin", "ao_reflex", k.reflex);
    for (int i = 0; i < 6; i++) FIND("eJobAbstractType", attacks[i], k.attack[i]);
    for (int i = 0; i < 3; i++) { FIND("eMovementOrders", moves[i], k.move[i]); FIND("eCombatOrders", fights[i], k.fight[i]); }
    for (int i = 0; i < 4; i++) FIND("eFocusOrders", picks[i], k.pick[i]);
#undef FIND
    LOG("guard %u, cast %u, reflex %u, attack %u-%u (%s)\n", k.guard, k.cast, k.reflex, k.attack[0], k.attack[5], ok ? "all found" : "some are missing");
}
static int is_attack(uint32_t jat) { for (int i = 0; i < 6; i++) if (jat == k.attack[i]) return 1; return 0; }
static uint32_t go_of(Ctx *c, uint32_t goid) { return goid ? ext_thiscall(c, FX("?GetGo@Goid_@@ABEPAVGo@@XZ"), goid, 0, 0) : 0; }   /* 0: it is gone */
static void say(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt); vsnprintf((char *)pad_hud.say, sizeof pad_hud.say, fmt, ap); va_end(ap);
    pad_hud.say_until = now_s() + 2.0; pad_hud.seq++; LOG("says: %s\n", (const char *)pad_hud.say);
}
static int name_of(Ctx *c, uint32_t go, char *out, size_t cap)        /* 0: it has none, that is its template's */
{
    uint32_t cm = go_comp(go, "?GetCommon@Go@@QAEPAVGoCommon@@XZ"); snprintf(out, cap, "%s", "");
    if (cm) {
        uint32_t esp = c->esp, g = scratch(c, 16); ext_thiscall(c, 0x42aea8u, g, 0, 0);          /* gpstring::gpstring() */
        ext_thiscall(c, FX("?GetScreenName@GoCommon@@QBEXAAV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@@Z"), cm, 1, &g);
        uint32_t t = rt_r32(G_MEM, g); if (t) snprintf(out, cap, "%s", GS(t));
        ext_thiscall(c, 0x48899au, g, 0, 0); c->esp = esp;                                     /* ~gpstring */
    }
    if (*out) return 1;
    snprintf(out, cap, "%s", GS(ext_thiscall(c, FX("?GetTemplateName@Go@@QBEPBDXZ"), go, 0, 0))); return 0;
}
static void voice(Ctx *c, uint32_t go, const char *what)
{
    static uint32_t text; if (!text) { text = heap_alloc(w32_process_heap, 8, 32); snprintf((char *)GP(text), 32, "%s", what); }
    uint32_t a[2] = {text, 0}; ext_thiscall(c, FX("?PlayVoiceSound@Go@@QAEKPBD_N@Z"), go, 2, a);
}

/* ---------------------------------------------------------------- who and what is near */
typedef struct { uint32_t go; float dist, ahead, right, score; int item; } Near;   /* metres; cosine and sine, as it were, of where it is: 1 ahead, 1 to the right */
static uint32_t target, thing;                                       /* their goids; 0: none */
static int chosen;                                                   /* the target was picked with LB or RB: it stays until it is dead or far away */
static double looked;

static V3 facing(Ctx *c, uint32_t go)
{
    uint32_t p = go_pos(c, go), pl = rt_r32(G_MEM, go + 0x40), q = pl ? ext_thiscall(c, FX("?GetOrientation@GoPlacement@@QBEABUQuat@@XZ"), pl, 0, 0) : 0; if (!p || !q) return (V3){0, 0, 1};
    float x = rt_rf32(G_MEM, q), y = rt_rf32(G_MEM, q + 4), z = rt_rf32(G_MEM, q + 8), w = rt_rf32(G_MEM, q + 12); V3 h = r_v3(p); uint32_t n = rt_r32(G_MEM, p + 12);
    V3 f = sub(world_of(c, n, h.x + 2 * (x * z + w * y), h.y, h.z + 1 - 2 * (x * x + y * y)), world_of(c, n, h.x, h.y, h.z)); float l = len2(f);
    return l > 0.01f ? (V3){f.x / l, 0, f.z / l} : (V3){0, 0, 1};
}
static V3 ahead(Ctx *c, uint32_t go)                                 /* where the player means: the way they look, else walk, else the hero stands */
{
    V3 f; float x = pad_state.x, y = pad_state.y, l = sqrtf(x * x + y * y);
    if (camera_forward(c, &f)) {
        if (view_on()) return f;
        if (l > 0.1f) { x /= l; y /= l; return (V3){f.x * y - f.z * x, 0, f.z * y + f.x * x}; }
    }
    return facing(c, go);
}
/* where a place is on the screen, -1..1 to the right and up, by the camera as it is now (the inverse of the ray the game
 * makes of the pointer, 0x672701); 0: behind it */
static int on_screen(Ctx *c, V3 p, float *sx, float *sy)
{
    uint32_t eng = ENGINE(), cam = eng ? rt_r32(G_MEM, eng + 0x3c) : 0; if (!cam) return 0;
    V3 a = world(c, cam + 0x128), f = sub(world(c, cam + 0x138), a), d = sub(p, a); float l = sqrtf(dot(f, f)), g = len2(f); if (l < 1e-4f || g < 1e-4f) return 0;
    f = mad((V3){0, 0, 0}, f, 1 / l); V3 r = {-f.z * l / g, 0, f.x * l / g}, u = {r.y * f.z - r.z * f.y, r.z * f.x - r.x * f.z, r.x * f.y - r.y * f.x}; float deep = dot(d, f); if (deep < 0.1f) return 0;
    float t = deep * tanf(rt_rf32(G_MEM, cam + 0x124) / 2), w = (float)ext_thiscall(c, 0x661d74u, cam, 0, 0), h = (float)ext_thiscall(c, 0x661d9bu, cam, 0, 0); if (!(h > 0)) return 0;
    *sx = dot(d, r) / t; *sy = dot(d, u) / t * w / h; return 1;
}
static float half_height(Ctx *c, uint32_t go) { float r = ASPECT(go) ? (float)ext_thiscall_f(c, FX("?GetBoundingSphereRadius@GoAspect@@QBEMXZ"), ASPECT(go), 0, 0) : 0; return r > 0.05f && r < 4 ? r * 0.75f : 0.8f; }

static int sphere(Ctx *c, uint32_t mind, const char *fn, float radius, uint32_t *out, int max)
{
    uint32_t q = rt_r32(G_MEM, 0x7a08ecu), coll = q ? ext_thiscall(c, FX("?GetTempGopColl2@AIQuery@@QAEAAUGopColl@@XZ"), q, 0, 0) : 0; if (!coll) return 0;
    ext_thiscall(c, FX("?Clear@GopColl@@AAEXXZ"), coll, 0, 0);
    uint32_t a[2] = {fbits(radius), coll}; ext_thiscall(c, ext_export(fn), mind, 2, a);
    int n = (int)ext_thiscall(c, FX("?Size@GopColl@@ABEHXZ"), coll, 0, 0), m = 0;
    for (int i = 0; i < n && m < max; i++) { uint32_t j = (uint32_t)i, g = ext_thiscall(c, FX("?Get@GopColl@@ABEPAVGo@@H@Z"), coll, 1, &j); if (g) out[m++] = g; }
    ext_thiscall(c, FX("?Clear@GopColl@@AAEXXZ"), coll, 0, 0); return m;
}
static void place_near(Ctx *c, Near *e, V3 h, V3 f)
{
    V3 d = sub(world(c, go_pos(c, e->go)), h); float l = len2(d); e->dist = l; e->ahead = l > 0.05f ? dot2(d, f) / l : 1; e->right = l > 0.05f ? (d.z * f.x - d.x * f.z) / l : 0;
}
static void sorted(Near *a, int n) { for (int i = 1; i < n; i++) for (int j = i; j > 0 && a[j].score < a[j - 1].score; j--) { Near t = a[j]; a[j] = a[j - 1]; a[j - 1] = t; } }
static int in_sight(Ctx *c, uint32_t mind, uint32_t go) { return ext_thiscall(c, FX("?IsLosClear@GoMind@@QBE_NPAVGo@@@Z"), mind, 1, &go) & 0xff; }
#define FAR 14.0f
static int foes(Ctx *c, uint32_t hero, V3 f, Near *out, int max)      /* living enemies one could go for, the likeliest first */
{
    static uint32_t got[64]; int n = sphere(c, MIND(hero), "?GetEnemiesInSphere@GoMind@@QBE_NMPAUGopColl@@@Z", FAR * 1.3f, got, 64), m = 0; V3 h = world(c, go_pos(c, hero)); int walks = pad_state.x || pad_state.y;
    for (int i = 0; i < n && m < max; i++) {
        uint32_t g = got[i]; if (g == hero || !is_alive(c, g) || !HAS(g, "?IsSelectable@Go@@QBE_NXZ") || !ext_thiscall(c, FX("?GetIsVisible@GoAspect@@QBE_NXZ"), ASPECT(g), 0, 0)) continue;
        Near e = {g}; place_near(c, &e, h, f); int cur = GOID(g) == target; if (e.dist > (cur ? FAR * 1.25f : FAR)) continue;
        if (view_on()) { if (e.ahead < 0.45f && e.dist > 3) continue; }
        else { float x, y; V3 p = world(c, go_pos(c, g)); p.y += half_height(c, g); if (!on_screen(c, p, &x, &y) || fabsf(x) > 0.97f || fabsf(y) > 0.97f) continue; }
        e.score = e.dist * (1 + (view_on() ? 3.0f : walks ? 1.2f : 0.5f) * (1 - e.ahead)) * (cur ? 0.7f : 1); out[m++] = e;
    }
    sorted(out, m); return m;
}
/* people to talk to, doors, chests, levers, things on the ground, barrels: what a click would do something with */
static int things(Ctx *c, uint32_t hero, V3 f, Near *out, int max)
{
    static uint32_t got[128]; int n = sphere(c, MIND(hero), "?GetOccupantsInSphere@GoMind@@QBE_NMAAUGopColl@@@Z", 6, got, 128), m = 0; V3 h = world(c, go_pos(c, hero)); uint32_t p[16]; int np = party_members(c, p, 16);
    for (int i = 0; i < n && m < max; i++) {
        uint32_t g = got[i]; int ours = g == hero; for (int j = 0; j < np; j++) ours |= p[j] == g;
        if (ours || !ASPECT(g) || !HAS(g, "?IsSelectable@Go@@QBE_NXZ") || HAS(g, "?IsInsideInventory@Go@@QBE_NXZ") || !ext_thiscall(c, FX("?GetIsVisible@GoAspect@@QBE_NXZ"), ASPECT(g), 0, 0)) continue;
        int actor = rt_r32(G_MEM, g) != 0, item = !actor && rt_r32(G_MEM, g + 0x28), use = HAS(g, "?IsUsable@Go@@QBE_NXZ"), breaks = !actor && !use && !item && is_alive(c, g) && HAS(g, "?IsBreakable@Go@@QBE_NXZ");
        if (actor && !use && (!is_alive(c, g) || !HAS(g, "?HasConversation@Go@@QBE_NXZ"))) continue;
        if (!actor && !item && !use && !breaks) continue;
        if (actor && !in_sight(c, MIND(hero), g)) continue;
        Near e = {g}; e.item = item; place_near(c, &e, h, f); if (e.dist > (actor ? 6 : 4.5f) || (e.ahead < (view_on() ? 0.4f : 0) && e.dist > 1.2f)) continue;
        e.score = (e.dist + (breaks ? 1.2f : 0)) * (1 + (view_on() ? 2.5f : 1) * (1 - e.ahead)) * (GOID(g) == thing ? 0.75f : 1); out[m++] = e;
    }
    sorted(out, m); return m;
}
static void look_about(Ctx *c, uint32_t hero, double now)            /* ten times a second */
{
    uint32_t t = go_of(c, target), was = target, had = thing; int lost = target && (!t || !is_alive(c, t));
    if (!lost && now - looked < 0.1) return;
    looked = now; V3 f = ahead(c, hero); Near e[24]; int n = foes(c, hero, f, e, 24), i = 0; if (lost) chosen = 0;
    if (chosen) { for (i = 0; i < n && GOID(e[i].go) != target; i++) {} if (i == n) chosen = 0; }
    if (!chosen) { target = 0; for (i = 0; i < n && i < 6; i++) if (in_sight(c, MIND(hero), e[i].go)) { target = GOID(e[i].go); break; } }
    float foe = target ? e[i].dist : 1e9f; thing = 0;
    if (foe > 7) {                                                   /* with an enemy that near nothing else counts */
        n = things(c, hero, f, e, 24);
        if (n && (!target || e[0].dist < 2.5f)) { thing = GOID(e[0].go); if (target) target = 0, chosen = 0; }
    }
    if (logging() && (target != was || thing != had)) {
        char nm[48] = "nobody"; uint32_t g = go_of(c, target ? target : thing); if (g) name_of(c, g, nm, sizeof nm);
        V3 d = g ? sub(world(c, go_pos(c, g)), world(c, go_pos(c, hero))) : (V3){0, 0, 0}; LOG("%s %s, %.1f m\n", target ? "target" : thing ? "thing" : "nothing", nm, len2(d));
    }
}
static void show_target(Ctx *c)                                      /* its name, and what A would do with it */
{
    static uint32_t was; static double at; uint32_t is = pad_state.pointer ? 0 : target ? target : thing, go = go_of(c, is); double now = now_s();
    if (go && target) pad_hud.life = (float)ext_thiscall_f(c, FX("?GetLifeRatio@GoAspect@@QBEMXZ"), ASPECT(go), 0, 0);
    if (is == was && (!go || now - at < 1)) return;
    was = is; at = now; char nm[48] = "", t[64] = ""; int named = go && name_of(c, go, nm, sizeof nm);
    if (go) {
        const char *does = target ? "" : rt_r32(G_MEM, go) ? "Talk to " : rt_r32(G_MEM, go + 0x28) ? "Pick up " : HAS(go, "?IsUsable@Go@@QBE_NXZ") ? HAS(go, "?IsContainer@Go@@QBE_NXZ") ? "Open " : "Use " : "Break ";
        snprintf(t, sizeof t, "%s%s", does, named ? nm : target ? "Enemy" : "");
    }
    if (strcmp(t, (const char *)pad_hud.target) || pad_hud.foe != (target != 0)) { snprintf((char *)pad_hud.target, sizeof pad_hud.target, "%s", t); pad_hud.foe = target != 0; pad_hud.seq++; }
}
static void next_target(Ctx *c, uint32_t hero, int by)               /* from the one there is, to the left or to the right */
{
    V3 f; if (!camera_forward(c, &f)) return;
    Near e[24]; int n = foes(c, hero, f, e, 24), m = 0, at = -1; float a[24];
    for (int i = 0; i < n; i++) if (GOID(e[i].go) == target || in_sight(c, MIND(hero), e[i].go)) { e[m] = e[i]; e[m].score = a[m] = atan2f(e[i].right, e[i].ahead); m++; }
    if (!m) { say("No enemy in sight"); return; }
    sorted(e, m); for (int i = 0; i < m; i++) if (GOID(e[i].go) == target) at = i;
    if (at < 0) { at = 0; for (int i = 1; i < m; i++) if (e[i].dist < e[at].dist) at = i; } else at = (at + by + m) % m;
    target = GOID(e[at].go); thing = 0; chosen = 1; looked = now_s();
    if (logging()) { char nm[48]; name_of(c, e[at].go, nm, sizeof nm); LOG("target %d of %d: %s, %.1f m, %.0f degrees\n", at + 1, m, nm, e[at].dist, e[at].score * 57.29578f); }
}

/* ---------------------------------------------------------------- what is marked while a frame is drawn */
static struct { int on; float was_x, was_y; uint32_t cursor, ring, red; } drawn;
#define NOWHERE 5.0f                                                 /* AppModule +0x154, +0x158: the pointer, -1..1; there is nothing up there */
#define RED 0xe0                                                     /* UIGame: the colour of the ring under an enemy */
static void mark(Ctx *c)                                             /* the game's own marks: for this frame it is under the pointer, and has a ring as the party have */
{
    uint32_t go = go_of(c, target ? target : thing), db = rt_r32(G_MEM, 0x7a05c8u), game = rt_r32(G_MEM, 0x7a0608u), one = 1; if (!go || !db || !ASPECT(go)) return;
    if (!(rt_r8(G_MEM, go + 0x95) & 0x40)) {                         /* GoDb: what is under the pointer; whoever isn't really there is taken off again after every frame (0x53ed72) */
        ext_thiscall(c, 0x5f926fu, db + 0x20, 1, &one); rt_w32(G_MEM, rt_r32(G_MEM, db + 0x24) - 4, go); rt_w8(G_MEM, go + 0x95, rt_r8(G_MEM, go + 0x95) | 0x40);
    }
    if (!(rt_r32(G_MEM, ASPECT(go) + 0x30) & 8)) { rt_w32(G_MEM, ASPECT(go) + 0x30, rt_r32(G_MEM, ASPECT(go) + 0x30) | 8); drawn.ring = GOID(go); }
    if (target && game) { drawn.red = rt_r32(G_MEM, game + RED); rt_w32(G_MEM, game + RED, 0xffd41c1cu); }   /* a clearer red than the pointer needs */
}
static void aim(Ctx *c)                                              /* and the pointer itself is out of the way */
{
    uint32_t app = rt_r32(G_MEM, 0x79cf74u), ui = rt_r32(G_MEM, 0x7a065cu), cursor = ui ? rt_r32(G_MEM, ui + 0x100) : 0; if (!app) return;
    if (cursor && rt_r8(G_MEM, cursor + 0x108)) { rt_w8(G_MEM, cursor + 0x108, 0); drawn.cursor = cursor; }
    drawn.was_x = rt_rf32(G_MEM, app + 0x154); drawn.was_y = rt_rf32(G_MEM, app + 0x158); drawn.on = 1;
    rt_wf32(G_MEM, app + 0x154, 0); rt_wf32(G_MEM, app + 0x158, NOWHERE); mark(c);
}
void play_draw(Ctx *c) { if (pad_state.connected && pad_state.hands && !pad_state.pointer && pad_state.in_game == 1 && pad_hero) aim(c); }   /* view.c: right before a frame is drawn */
void play_drawn(Ctx *c)                                              /* and at the start of the next one: the pointer is the player's again */
{
    if (drawn.cursor) { uint32_t ui = rt_r32(G_MEM, 0x7a065cu); if (ui && rt_r32(G_MEM, ui + 0x100) == drawn.cursor) rt_w8(G_MEM, drawn.cursor + 0x108, 1); drawn.cursor = 0; }   /* (whatever was loaded or left since) */
    if (drawn.ring) { uint32_t go = go_of(c, drawn.ring); if (go) rt_w32(G_MEM, ASPECT(go) + 0x30, rt_r32(G_MEM, ASPECT(go) + 0x30) & ~8u); drawn.ring = 0; }
    if (drawn.red) { uint32_t game = rt_r32(G_MEM, 0x7a0608u); if (game) rt_w32(G_MEM, game + RED, drawn.red); drawn.red = 0; }
    if (!drawn.on) return;
    drawn.on = 0; uint32_t app = rt_r32(G_MEM, 0x79cf74u);
    if (app && rt_rf32(G_MEM, app + 0x158) == NOWHERE) { rt_wf32(G_MEM, app + 0x154, drawn.was_x); rt_wf32(G_MEM, app + 0x158, drawn.was_y); }
}

/* ---------------------------------------------------------------- what the buttons do */
static uint32_t slot(Ctx *c, uint32_t hero, uint32_t which) { uint32_t inv = INVENTORY(hero); return inv ? ext_thiscall(c, FX("?GetItem@GoInventory@@QBEPAVGo@@W4eInventoryLocation@@@Z"), inv, 1, &which) : 0; }
static uint32_t selected_slot(uint32_t hero) { uint32_t inv = INVENTORY(hero); return inv ? rt_r32(G_MEM, inv + 0x74) : 0; }
static double ordered_at; static uint32_t facing_at;                 /* the last order, and the enemy it was for: face() */
static void command(Ctx *c, uint32_t goid, double now)               /* as a click on it would */
{
    uint32_t game = rt_r32(G_MEM, 0x7a0608u), ui = game ? rt_r32(G_MEM, game + 0x1c) : 0, a[3] = {goid, 0, 3}; if (!ui) return;
    ext_thiscall(c, 0x5116beu, ui, 3, a); pad_ordered(); ordered_at = now; if (goid == target) facing_at = goid; LOG("order on %08x\n", goid);
}
static int can_act(Ctx *c, uint32_t hero) { uint32_t j = front_job(c, MIND(hero)); return is_alive(c, hero) && j != 0xd && !HAS(hero, "?IsGhost@Go@@QBE_NXZ"); }
static uint32_t cast_on;                                             /* the enemy the last spell was for */
static void cast(Ctx *c, uint32_t hero, uint32_t which, double now)
{
    uint32_t spell = slot(c, hero, which), magic = spell ? rt_r32(G_MEM, spell + 0x30) : 0, mind = MIND(hero); cast_on = 0;
    if (!magic) { say(which == SPELL_1 ? "No spell in the first slot" : "No spell in the second slot"); return; }
    if (!can_act(c, hero)) return;
    char nm[48]; name_of(c, spell, nm, sizeof nm);
    /* on the enemy if it is a spell for enemies; else on the one of the party who needs it most, the caster last among equals */
    uint32_t on = 0, foe = go_of(c, target), m[16]; int n = party_members(c, m, 16), poor = 0; float least = 2;
#define CASTABLE(go, mana) ({ uint32_t _a[2] = {(go), (mana)}; ext_thiscall(c, 0x5ce14au, magic, 2, _a) & 0xff; })
    if (foe && CASTABLE(foe, 0)) on = foe;
    if (!on) for (int i = 0; i < n; i++) {
        if (!CASTABLE(m[i], 0)) continue;
        V3 d = sub(world(c, go_pos(c, m[i])), world(c, go_pos(c, hero))); if (m[i] != hero && len2(d) > 20) continue;
        float life = (float)ext_thiscall_f(c, FX("?GetLifeRatio@GoAspect@@QBEMXZ"), ASPECT(m[i]), 0, 0); if (m[i] == hero && life > 0.98f) life = 0.98f;
        if (life < least) { least = life; on = m[i]; }
    }
    if (!on && !foe) {                                               /* else on what lies about: the fallen, things to transmute */
        static uint32_t got[128]; int near = sphere(c, mind, "?GetOccupantsInSphere@GoMind@@QBE_NMAAUGopColl@@@Z", 8, got, 128); float best = 1e9f;
        for (int i = 0; i < near; i++) { if (!ASPECT(got[i]) || HAS(got[i], "?IsInsideInventory@Go@@QBE_NXZ") || !CASTABLE(got[i], 0)) continue; float d = len2(sub(world(c, go_pos(c, got[i])), world(c, go_pos(c, hero)))); if (d < best) { best = d; on = got[i]; } }
    }
    uint32_t kinds = rt_r32(G_MEM, magic + 0x18); int place = !on && (kinds & 0x10000000u) && !(kinds & 0x2000u);   /* tt_terrain; tt_conscious_enemy: not thrown at the ground */
    if (!on && !place) { say(foe ? "%s has no use here" : kinds & 0x2000u ? "No enemy in sight for %s" : "No target for %s", nm); return; }
    { uint32_t a[3] = {hero, on ? on : hero, 0}; poor = rt_rf32(G_MEM, ASPECT(hero) + 0x8c) < (float)ext_thiscall_f(c, 0x5cde38u, magic, 3, a); }
    if (poor) { voice(c, hero, "order_out_of_mana"); say("Not enough mana for %s", nm); return; }
    uint32_t esp = c->esp, req = 0;
    if (on) { uint32_t a[6] = {k.cast, 1, en.clear, en.human, GOID(on), GOID(spell)}; req = w32_callback(c, 0x5e8419u, 6, a); }
    else {                                                           /* at a place: a few steps ahead */
        uint32_t hp = go_pos(c, hero), at = scratch(c, 16), ref = rt_r32(G_MEM, rt_r32(G_MEM, ENGINE() + 0x38)); V3 p = mad(world(c, hp), ahead(c, hero), 5); w_v3(at, p); rt_w32(G_MEM, at + 12, ref);
        uint32_t g[4] = {at, fbits(3.0f), 1, 0}; if (!(ext_thiscall(c, 0x663232u, ENGINE(), 4, g) & 0xff)) memcpy(GP(at), GP(hp), 16);
        uint32_t a[6] = {k.cast_at, 1, en.clear, en.human, at, GOID(spell)}; req = w32_callback(c, 0x5e8460u, 6, a);
    }
    if (req) { ext_thiscall(c, FX("?RSDoJob@GoMind@@QAEXABUJobReq@@@Z"), mind, 1, &req); pad_ordered(); ordered_at = now; if (on && on == foe) cast_on = facing_at = target; LOG("casts %s on %08x\n", nm, on); }
    c->esp = esp;
#undef CASTABLE
}
static void swap_weapon(Ctx *c, uint32_t hero)                       /* the buttons beside the portrait do it: they also see to what is in the hands */
{
    static uint32_t weapon; uint32_t now = selected_slot(hero), bars = rt_r32(G_MEM, 0x7a060cu), ui = rt_r32(G_MEM, 0x7a0944u); if (!bars || !ui || !can_act(c, hero)) return;
    uint32_t to = now == MELEE ? RANGED : now == RANGED ? MELEE : weapon; if (now <= RANGED) weapon = now;
    if (to == RANGED && !slot(c, hero, RANGED)) { if (now == MELEE) { say("No ranged weapon"); return; } to = MELEE; }
    uint32_t i = 0; while (i < 8 && !(rt_r32(G_MEM, bars + 4 * i) && rt_r32(G_MEM, rt_r32(G_MEM, bars + 4 * i) + 0x78) == GOID(hero))) i++;
    if (i == 8) return;
    ext_thiscall(c, to == RANGED ? 0x500f61u : 0x500da8u, ui, 1, &i);
    char nm[48]; uint32_t w = slot(c, hero, to); if (w) name_of(c, w, nm, sizeof nm); say("%s", w ? nm : "Bare hands"); LOG("weapon slot %u, was %u, is %u\n", to, now, selected_slot(hero));
}
static void select_only(Ctx *c, uint32_t go, const uint32_t *m, int n)
{
    uint32_t on = 1, off = 0; if (!is_selected(c, go)) ext_thiscall(c, FX("?Select@Go@@QAE_N_N@Z"), go, 1, &on);
    for (int i = 0; i < n; i++) if (m[i] != go && is_selected(c, m[i])) ext_thiscall(c, FX("?Select@Go@@QAE_N_N@Z"), m[i], 1, &off);
}

/* ---------------------------------------------------------------- the others: they guard the one that is played, by their orders */
static uint32_t orders_of(Ctx *c, uint32_t go)                       /* as bits of ORDERS */
{
    uint32_t mind = MIND(go), v = 0, a = ext_thiscall(c, FX("?GetMovementOrders@GoMind@@QBE?AW4eMovementOrders@@XZ"), mind, 0, 0), b = ext_thiscall(c, FX("?GetCombatOrders@GoMind@@QBE?AW4eCombatOrders@@XZ"), mind, 0, 0),
             f = ext_thiscall(c, FX("?GetFocusOrders@GoMind@@QBE?AW4eFocusOrders@@XZ"), mind, 0, 0);
    for (int i = 0; i < 3; i++) { if (a == k.move[i]) v |= 1u << i; if (b == k.fight[i]) v |= 8u << i; }
    for (int i = 0; i < 4; i++) if (f == k.pick[i]) v |= 64u << i;
    return v;
}
static uint32_t guards[16];                                          /* who was told to guard whom */
static void give_order(Ctx *c, uint32_t go, int which)
{
    uint32_t mind = MIND(go), v = which < 3 ? k.move[which] : which < 6 ? k.fight[which - 3] : k.pick[which - 6];
    ext_thiscall(c, which < 3 ? FX("?RSSetMovementOrders@GoMind@@QAEXW4eMovementOrders@@@Z") : which < 6 ? FX("?RSSetCombatOrders@GoMind@@QAEXW4eCombatOrders@@@Z") : FX("?RSSetFocusOrders@GoMind@@QAEXW4eFocusOrders@@@Z"), mind, 1, &v);
    if (which == 2) {                                                /* hold ground: here */
        if (front_job(c, mind) == k.guard) ext_thiscall(c, FX("?RSStop@GoMind@@QAEXW4eActionOrigin@@@Z"), mind, 1, &en.human);
        for (int i = 0; i < 16; i++) if (guards[i] == go) guards[i] = 0;
    }
}
static void show_orders(Ctx *c) { ext_thiscall(c, 0x4a88e5u, rt_r32(G_MEM, 0x7a060cu), 0, 0); }   /* the game's own panel follows */
static void companions(Ctx *c, uint32_t hero, const uint32_t *m, int n, double now)
{
    static double last; static uint32_t whom; if (now - last < 0.75 && whom == hero) return; if (whom != hero) memset(guards, 0, sizeof guards); last = now; whom = hero;
    for (int i = 0; i < n && i < 16; i++) {
        uint32_t g = m[i], mind = MIND(g); if (g == hero || !mind || !is_alive(c, g) || is_selected(c, g) || (orders_of(c, g) & 4)) { guards[i] = 0; continue; }
        if (guards[i] == g && (front_job(c, mind) == k.guard || is_busy(c, mind))) continue;
        uint32_t a[3] = {hero, en.clear, en.human}; ext_thiscall(c, FX("?RSGuard@GoMind@@QAEXPAVGo@@W4eQPlace@@W4eActionOrigin@@@Z"), mind, 3, a);
        guards[i] = g; LOG("%08x guards %08x\n", g, hero);
    }
}
static int others(Ctx *c, uint32_t hero, uint32_t *o)
{
    uint32_t m[16]; int n = party_members(c, m, 16), j = 0; for (int i = 0; i < n; i++) if (m[i] != hero && MIND(m[i]) && is_alive(c, m[i])) o[j++] = m[i];
    return j;
}
static void next_stance(Ctx *c, uint32_t hero)
{
    static const struct { const char *say; int move, fight; } all[] = {{"Defend: they stay close and fight back", 1, 1}, {"Attack: they move and fight freely", 0, 0}, {"Hold: they stand still and hold their fire", 2, 2}};
    uint32_t o[16]; int n = others(c, hero, o), at = 0; if (!n) { say("Nobody else to give orders to"); return; }
    uint32_t v = orders_of(c, o[0]); for (int i = 0; i < 3; i++) if ((v & 63) == (1u << all[i].move | 8u << all[i].fight)) at = (i + 1) % 3;
    for (int i = 0; i < n; i++) { give_order(c, o[i], all[at].move); give_order(c, o[i], 3 + all[at].fight); }
    show_orders(c); say("%s", all[at].say);
}
/* the orders wheel: D-pad up held; the game stands still while it is open (not with others in the game) */
static struct { int open, who, paused; } wheel;
static void show_wheel(Ctx *c, uint32_t hero)
{
    uint32_t o[16], v = ~0u; int n = others(c, hero, o); char nm[48] = "Everybody";
    if (wheel.who > n) wheel.who = 0;
    if (n == 1) wheel.who = 1;
    for (int i = 0; i < n; i++) if (!wheel.who || wheel.who == i + 1) v &= orders_of(c, o[i]);
    if (wheel.who) name_of(c, o[wheel.who - 1], nm, sizeof nm);
    snprintf((char *)pad_hud.who, sizeof pad_hud.who, "%s", nm); pad_hud.set = n ? v : 0; pad_hud.many = n > 1; pad_hud.orders = wheel.open; pad_hud.seq++;
}
static void close_wheel(Ctx *c)
{
    if (!wheel.open) return;
    wheel.open = 0; pad_hud.orders = 0; pad_hud.seq++; uint32_t app = rt_r32(G_MEM, 0x79cf74u), no = 0; if (wheel.paused && app) ext_thiscall(c, FX("?UserPause@AppModule@@QAEX_N@Z"), app, 1, &no);
    wheel.paused = 0; LOG("orders closed\n");
}
static void open_wheel(Ctx *c, uint32_t hero)
{
    uint32_t o[16], app = rt_r32(G_MEM, 0x79cf74u), yes = 1; if (!others(c, hero, o)) { say("Nobody else to give orders to"); return; }
    wheel.open = 1; wheel.who = 0; pad_hud.at = -1;
    if (app && !rt_r8(G_MEM, app + 0x7c) && !(w32_callback(c, 0x575afau, 0, 0) & 0xff)) { ext_thiscall(c, FX("?UserPause@AppModule@@QAEX_N@Z"), app, 1, &yes); wheel.paused = 1; }
    show_wheel(c, hero); LOG("orders open\n");
}
static void use_wheel(Ctx *c, uint32_t hero, const int *hit)
{
    uint32_t o[16]; int n = others(c, hero, o); if (!n) { close_wheel(c); return; }
    float x = pad_state.point_x, y = pad_state.point_y; int at = pad_hud.at;
    if (x * x + y * y > 0.25f) { float t = atan2f(x, y) * 57.29578f + 36 + 18; if (t < 0) t += 360; at = (int)(t / 36) % ORDERS; }
    if (at != pad_hud.at) { pad_hud.at = at; pad_hud.seq++; }
    if ((hit[8] || hit[9]) && n > 1) { wheel.who = (wheel.who + (hit[9] ? 1 : n)) % (n + 1); show_wheel(c, hero); }
    if (hit[0] && at >= 0) { for (int i = 0; i < n; i++) if (!wheel.who || wheel.who == i + 1) give_order(c, o[i], at); show_orders(c); show_wheel(c, hero); LOG("order %d for %d\n", at, wheel.who); }
    if (hit[1] || hit[6] || hit[10]) close_wheel(c);
}

/* Over the shoulder and through its eyes: the camera comes round to the enemy the hero was sent at, unless the player walks
 * or turns it. The game's own view sees all round. */
static void face(Ctx *c, uint32_t hero, double now)
{
    static double last; static int turning; double dt = now - last; last = now; uint32_t go = go_of(c, facing_at); V3 f;
    if (!go || facing_at != target || !is_alive(c, go) || !view_on() || pad_state.pointer || pad_state.x || pad_state.y || pad_state.turn || pad_state.look || !camera_forward(c, &f)) { facing_at = 0; turning = 0; return; }
    Near e = {go}; place_near(c, &e, world(c, go_pos(c, hero)), f); if (e.dist < 0.3f || !(dt > 0) || dt > 0.1) return;
    float off = atan2f(e.right, e.ahead), by = fabsf(off); if (by > 0.4f && !turning) { turning = 1; LOG("comes round to it, %.0f degrees\n", off * 57.29578f); }
    if (turning && by < 0.1f) { turning = 0; LOG("is round\n"); }
    if (turning) w32_camera_turn((off > 0 ? 1 : -1) * fminf(by * 5, 5.0f) * 150 * dt);   /* fast at first, then slower */
}

/* What the played one's own brain starts: turned down (GoMind::SDoJob, this = the mind, a JobReq {jat, jq, qp, origin, ... +0x1c goid}).
 * It goes on defending itself where it stands. */
int play_unasked(Ctx *c)
{
    uint32_t mind = c->ecx, req = ARG(0); if (!pad_state.connected || !pad_state.hands || !k.looked || !pad_hero || !req || pad_state.in_game != 1 || MIND(pad_hero) != mind) return 0;
    if (rt_r32(G_MEM, req + 0xc) != k.reflex) return 0;
    uint32_t jat = rt_r32(G_MEM, req), eax = c->eax, edx = c->edx, top = c->top; int no = jat == en.move || jat == k.guard || jat == k.follow || jat == k.patrol || jat == k.flee, one = 1;
    uint32_t m[16]; int n = party_members(c, m, 16); for (int i = 0; i < n; i++) if (m[i] != pad_hero && is_selected(c, m[i])) one = 0;
    if (one && is_attack(jat)) {
        uint32_t t = go_of(c, rt_r32(G_MEM, req + 0x1c)); no = 1;
        if (t && !pad_state.x && !pad_state.y) { V3 d = sub(world(c, go_pos(c, t)), world(c, go_pos(c, pad_hero))); no = len2(d) > (selected_slot(pad_hero) == MELEE ? 3.0f : 14.0f); }
    }
    c->eax = eax; c->ecx = mind; c->edx = edx; c->top = top; if (!one || !no) return 0;
    { static double said; double t = now_s(); if (t - said > 2) { said = t; LOG("job %u of its own turned down\n", jat); } }
    c->eax = 0; c->esp += 8; return 1;
}

/* ---------------------------------------------------------------- once a frame (pad.c), before it walks */
static uint32_t seen[16], played, world_was; static int down[16]; static double since[16];   /* down: pressed in the world, and still held */
static int buttons(Ctx *c, int state, uint32_t *m, int n)
{
    double now = now_s(); int hit[16], up[16]; constants(c); uint32_t held = pad_state.held;
    for (int b = 0; b < 16; b++) {
        hit[b] = pad_state.press[b] != seen[b]; seen[b] = pad_state.press[b]; up[b] = down[b] == 1 && !(held >> b & 1);
        if (hit[b]) { down[b] = 1; since[b] = now; if (!(held >> b & 1)) up[b] = 1; }   /* (pressed and let go between two frames) */
        if (!(held >> b & 1)) down[b] = 0;
    }
    if (!pad_hero || !n) return state;
    uint32_t hero = pad_hero, ws = rt_r32(G_MEM, rt_r32(G_MEM, 0x7a05c0u) + 0x20); int sel = 0; for (int i = 0; i < n; i++) sel += is_selected(c, m[i]) != 0;
    if (wheel.open && (state != 3 && state != 1)) close_wheel(c);
    if (wheel.open) { use_wheel(c, hero, hit); return wheel.open ? 4 : 1; }
    if (state != 1) { memset(down, 0, sizeof down); target = thing = 0; chosen = 0; return state; }
    if (!pad_state.hands) { target = thing = 0; chosen = 0; played = hero; return state; }
    if (world_was != ws) { world_was = ws; played = 0; }
    if (!played) {                                                   /* the controller's first use here: one of them is played */
        if (sel != 1) { select_only(c, hero, m, n); sel = 1; }
        played = hero;
    } else if (played != hero) {
        played = hero; target = thing = 0; chosen = 0;
        if (sel == 1) { char nm[48]; name_of(c, hero, nm, sizeof nm); say("%s", nm); if (front_job(c, MIND(hero)) == k.guard) ext_thiscall(c, FX("?RSStop@GoMind@@QAEXW4eActionOrigin@@@Z"), MIND(hero), 1, &en.human); }
    }
    if (sel == 1) companions(c, hero, m, n, now);
    static uint32_t clicks; uint32_t click = pad_state.pointer ? held & (PAD_A | PAD_X) : 0; if (click & ~clicks) pad_ordered(); clicks = click;   /* the walk waits for what is clicked, too */
    if (!pad_state.pointer) look_about(c, hero, now);
    if ((hit[4] || hit[5]) && !pad_state.pointer) next_target(c, hero, hit[4] ? -1 : 1);
    if (hit[0] && (target || thing)) command(c, target ? target : thing, now);
    if (hit[2]) cast(c, hero, SPELL_1, now);
    if (hit[3]) cast(c, hero, SPELL_2, now);
    if (hit[1]) swap_weapon(c, hero);
    if (hit[6] && up[6]) next_stance(c, hero);
    else if (up[6] && now - since[6] < 0.35) next_stance(c, hero);
    else if (down[6] == 1 && now - since[6] > 0.35) { down[6] = 2; open_wheel(c, hero); if (wheel.open) return 4; }
    face(c, hero, now);
    if (up[13] && now - since[13] < 0.5) { static const char *const names[] = {"The game's view", "Over the shoulder", "First person"}; pad_state.view = view_next(); say("%s", names[pad_state.view]); }
    else if (down[13] == 1 && now - since[13] > 0.5) {
        down[13] = 2; ext_thiscall(c, 0x4eba6bu, rt_r32(G_MEM, 0x7a0608u), 0, 0); played = hero; say(n > 1 ? "The whole party" : "Nobody else is here");
    }
    /* a button that stays down goes on: at the next enemy, with the next thing on the ground, with the spell */
    if (!hit[0] && down[0] && now - ordered_at > 0.35 && now - since[0] > 0.3) {
        uint32_t j = front_job(c, MIND(hero)), t = go_of(c, thing); int busy = is_busy(c, MIND(hero)) && j != en.move && j != en.fidget;
        if (target && !(busy && is_attack(j))) command(c, target, now); else if (!target && t && !busy && !rt_r32(G_MEM, t) && rt_r32(G_MEM, t + 0x28)) command(c, thing, now);
    }
    for (int b = 2; b < 4; b++) if (!hit[b] && down[b] && cast_on && target && now - ordered_at > 0.5) {
        uint32_t j = front_job(c, MIND(hero)); if (!is_busy(c, MIND(hero)) || j == en.move || j == en.fidget) cast(c, hero, b == 2 ? SPELL_1 : SPELL_2, now);
    }
    return state;
}
int play_frame(Ctx *c, int state, uint32_t *m, int n)                 /* state as PadState.in_game; what it is after this */
{
    uint32_t app = rt_r32(G_MEM, 0x79cf74u); if (app) { pad_state.at_x = rt_rf32(G_MEM, app + 0x154); pad_state.at_y = rt_rf32(G_MEM, app + 0x158); }
    if (logging()) { static int was; if (was != pad_state.pointer) { was = pad_state.pointer; LOG("pointer %s at %.2f %.2f\n", was ? "held" : "let go", pad_state.at_x, pad_state.at_y); } }
    state = buttons(c, state, m, n); show_target(c); return state;
}
/* the world was left, or is loaded again: nobody in it is there any more */
void play_left(void) { if (pad_hud.target[0]) { pad_hud.target[0] = 0; pad_hud.seq++; } target = thing = played = 0; chosen = 0; memset(guards, 0, sizeof guards); memset(down, 0, sizeof down); if (wheel.open) { wheel.open = wheel.paused = 0; pad_hud.orders = 0; pad_hud.seq++; } }
