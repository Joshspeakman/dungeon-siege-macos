/* Playing the world with a controller: whom the hero goes for, attacking and talking, spells, weapons, the companions and
 * their orders. Walking is pad.c, the camera view.c; the host (host/controller.h) counts the buttons.
 *
 * One character is played, the one that is selected, and one more by every other player who joins in. The nearest enemy
 * ahead of it is its target, and without one the nearest thing or person there. The game marks it as it marks what is under the pointer, because for the time a frame is
 * drawn it is on the game's list of those (mark(), rings()): the ring and the glow are its own. A gives the order a click on
 * it would give (UICommands, 0x5116be), a spell button the order of the game's cast command. A held marks every enemy in
 * range, the stick goes from one to the next, and letting go is the order (attack_button()).
 *
 * The others guard the one that is played (GoMind::RSGuard), and fight by the orders they have, which are the game's own
 * three settings. The one that is played does what it is told: what its own brain would start, an attack on somebody out of
 * its reach or a walk, is turned down (play_unasked). Nothing is added to anybody, so a save made this way is an ordinary
 * save. The mouse takes over whenever it is moved (pad_state.hands), with no controller connected none of this runs. */
#include "view.h"
#include <stdarg.h>

volatile PadHud pad_hud;
extern uint32_t pad_hero;                                            /* pad.c: the one being played */
void pad_ordered(int who);                                           /* pad.c: an order was given: walking waits for it until the stick turns away */
int camera_forward(Ctx *c, V3 *fwd);
void w32_camera_turn(double points);                                 /* hooks.c: 360 are the rotate key held for a second */

/* Who plays at this screen. The first player's character is the selected one, and everything the game does for the selected
 * one is theirs; the others' characters are not selected. */
typedef struct {
    uint32_t go, goid; int in;                                       /* the character, 0: none; it was said that this player is here */
    uint32_t target, thing;                                          /* goids; 0: none */
    int chosen; double looked;                                       /* the target was picked with a button: it stays until it is dead or far away */
    double ordered_at; uint32_t facing_at, cast_on, spell, weapon;          /* the last order, and the enemy it was for: face(); the enemy the last spell was for, and the spell; the hands before a spell was in them */
    uint32_t talks; double talked;                                   /* whom they went to last, to talk or to buy */
    uint32_t seen[16], played, clicks; int down[16]; double since[16];   /* down: pressed in the world, and still held */
    int told;                                                        /* how to drop out */
    int fell;                                                        /* it is dead, or was: when it is up again it is the selected one again */
    int armed, aiming, nrange; uint32_t range[24]; double pressed, flicked; float flick_x, flick_y;   /* A is down; it marks everybody in range; the stick's last step */
} Player;
static Player players[PLAYERS], *P = players;                        /* P: the one being seen to */
#define ME ((int)(P - players))
#define IN (pad_state.p[ME])
static int owner(uint32_t go) { for (int i = 0; go && i < PLAYERS; i++) if (players[i].go == go) return i + 1; return 0; }   /* 0: nobody plays it */
int play_heroes(uint32_t *go) { int n = 0; for (int i = 0; i < PLAYERS; i++) if (players[i].go) go[n++] = players[i].go; return n; }
int multiplayer(Ctx *c);                                             /* returning.c */
static int together(void) { uint32_t g[PLAYERS]; return play_heroes(g) > 1; }
int play_stands(int who) { return players[who].aiming; }
int play_group(Ctx *c, int who, const uint32_t *m, int n, uint32_t *out)   /* the first player's: the selected ones, the one that is played first */
{
    int j = 0; if (players[who].go && can_walk(c, players[who].go)) out[j++] = players[who].go;
    if (!who) for (int i = 0; i < n && j < 16; i++) if (!owner(m[i]) && is_selected(c, m[i]) && can_walk(c, m[i])) out[j++] = m[i];
    return j;
}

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
    char t[80]; va_list ap; va_start(ap, fmt); vsnprintf(t, sizeof t, fmt, ap); va_end(ap);
    if (ME || together()) snprintf((char *)pad_hud.say, sizeof pad_hud.say, "Player %d:  %s", ME + 1, t); else snprintf((char *)pad_hud.say, sizeof pad_hud.say, "%s", t);
    pad_hud.say_until = now_s() + 2.0; pad_hud.seq++; LOG("says: %s\n", (const char *)pad_hud.say);
}
void play_say(int who, const char *text) { Player *was = P; P = &players[who]; say("%s", text); P = was; }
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

static V3 facing(Ctx *c, uint32_t go)
{
    uint32_t p = go_pos(c, go), pl = rt_r32(G_MEM, go + 0x40), q = pl ? ext_thiscall(c, FX("?GetOrientation@GoPlacement@@QBEABUQuat@@XZ"), pl, 0, 0) : 0; if (!p || !q) return (V3){0, 0, 1};
    float x = rt_rf32(G_MEM, q), y = rt_rf32(G_MEM, q + 4), z = rt_rf32(G_MEM, q + 8), w = rt_rf32(G_MEM, q + 12); V3 h = r_v3(p); uint32_t n = rt_r32(G_MEM, p + 12);
    V3 f = sub(world_of(c, n, h.x + 2 * (x * z + w * y), h.y, h.z + 1 - 2 * (x * x + y * y)), world_of(c, n, h.x, h.y, h.z)); float l = len2(f);
    return l > 0.01f ? (V3){f.x / l, 0, f.z / l} : (V3){0, 0, 1};
}
static V3 ahead(Ctx *c, uint32_t go)                                 /* where the player means: the way they look, else walk, else the hero stands */
{
    V3 f; float x = IN.x, y = IN.y, l = sqrtf(x * x + y * y);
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
    float tx = 0, ty = 0; f = mad((V3){0, 0, 0}, f, 1 / l); if (view_camera(c, &a, &f, &tx, &ty)) { d = sub(p, a); g = len2(f); l = 1; if (g < 1e-4f) return 0; }   /* as the last frame was drawn */
    V3 r = {-f.z * l / g, 0, f.x * l / g}, u = {r.y * f.z - r.z * f.y, r.z * f.x - r.x * f.z, r.x * f.y - r.y * f.x}; float deep = dot(d, f); if (deep < 0.1f) return 0;
    if (tx > 0) { *sx = dot(d, r) / (deep * tx); *sy = dot(d, u) / (deep * ty); return 1; }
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
    static uint32_t got[64]; int n = sphere(c, MIND(hero), "?GetEnemiesInSphere@GoMind@@QBE_NMPAUGopColl@@@Z", FAR * 1.3f, got, 64), m = 0; V3 h = world(c, go_pos(c, hero)); int walks = IN.x || IN.y;
    for (int i = 0; i < n && m < max; i++) {
        uint32_t g = got[i]; if (g == hero || !is_alive(c, g) || !HAS(g, "?IsSelectable@Go@@QBE_NXZ") || !ext_thiscall(c, FX("?GetIsVisible@GoAspect@@QBE_NXZ"), ASPECT(g), 0, 0)) continue;
        Near e = {g}; place_near(c, &e, h, f); int cur = GOID(g) == P->target; if (e.dist > (cur ? FAR * 1.25f : FAR)) continue;
        if (view_on()) { if (e.ahead < 0.45f && e.dist > 3) continue; }
        else { float x, y; V3 p = world(c, go_pos(c, g)); p.y += half_height(c, g); if (!on_screen(c, p, &x, &y) || fabsf(x) > 0.97f || fabsf(y) > 0.97f) continue; }
        e.score = e.dist * (1 + (view_on() ? 3.0f : walks ? 1.2f : 0.5f) * (1 - e.ahead)) * (cur ? 0.7f : 1); out[m++] = e;
    }
    sorted(out, m); return m;
}
/* people to talk to, doors, chests, levers, things on the ground, barrels: what a click would do something with */
static int things(Ctx *c, uint32_t hero, V3 f, Near *out, int max)
{
    static uint32_t got[128]; int n = sphere(c, MIND(hero), "?GetOccupantsInSphere@GoMind@@QBE_NMAAUGopColl@@@Z", 6, got, 128), m = 0; V3 h = world(c, go_pos(c, hero)); uint32_t p[16]; int np = party_members(c, p, 16), dead = is_ghost(c, hero);
    for (int i = 0; i < n && m < max; i++) {
        uint32_t g = got[i]; int ours = g == hero; for (int j = 0; j < np; j++) ours |= p[j] == g;
        if (ours || !ASPECT(g) || !HAS(g, "?IsSelectable@Go@@QBE_NXZ") || HAS(g, "?IsInsideInventory@Go@@QBE_NXZ") || !ext_thiscall(c, FX("?GetIsVisible@GoAspect@@QBE_NXZ"), ASPECT(g), 0, 0)) continue;
        if (dead && !HAS(g, "?IsGhostUsable@Go@@QBE_NXZ")) continue;   /* doors, and the people in town who bring a ghost back */
        int actor = rt_r32(G_MEM, g) != 0, item = !actor && rt_r32(G_MEM, g + 0x28), use = HAS(g, "?IsUsable@Go@@QBE_NXZ"), breaks = !actor && !use && !item && is_alive(c, g) && HAS(g, "?IsBreakable@Go@@QBE_NXZ");
        if (actor && !use && (!is_alive(c, g) || !HAS(g, "?HasConversation@Go@@QBE_NXZ"))) continue;
        if (!actor && !item && !use && !breaks) continue;
        if (actor && !in_sight(c, MIND(hero), g)) continue;
        Near e = {g}; e.item = item; place_near(c, &e, h, f); if (e.dist > (actor ? 6 : 4.5f) || (e.ahead < (view_on() ? 0.4f : 0) && e.dist > 1.2f)) continue;
        e.score = (e.dist + (breaks ? 1.2f : 0)) * (1 + (view_on() ? 2.5f : 1) * (1 - e.ahead)) * (GOID(g) == P->thing ? 0.75f : 1); out[m++] = e;
    }
    sorted(out, m); return m;
}
static void look_about(Ctx *c, uint32_t hero, double now)            /* ten times a second */
{
    uint32_t t = go_of(c, P->target), was = P->target, had = P->thing; int lost = P->target && (!t || !is_alive(c, t));
    if (!lost && now - P->looked < 0.1) return;
    P->looked = now; V3 f = ahead(c, hero); Near e[24]; int n = is_ghost(c, hero) ? 0 : foes(c, hero, f, e, 24), i = 0; if (lost) P->chosen = 0;
    if (P->chosen) { for (i = 0; i < n && GOID(e[i].go) != P->target; i++) {} if (i == n) P->chosen = 0; }
    if (!P->chosen) { P->target = 0; for (i = 0; i < n && i < 6; i++) if (in_sight(c, MIND(hero), e[i].go)) { P->target = GOID(e[i].go); break; } }
    float foe = P->target ? e[i].dist : 1e9f; P->thing = 0;
    if (foe > 7) {                                                   /* with an enemy that near nothing else counts */
        n = things(c, hero, f, e, 24);
        if (n && (!P->target || e[0].dist < 2.5f)) { P->thing = GOID(e[0].go); if (P->target) P->target = 0, P->chosen = 0; }
    }
    if (logging() && (P->target != was || P->thing != had)) {
        char nm[48] = "nobody"; uint32_t g = go_of(c, P->target ? P->target : P->thing); if (g) name_of(c, g, nm, sizeof nm);
        V3 d = g ? sub(world(c, go_pos(c, g)), world(c, go_pos(c, hero))) : (V3){0, 0, 0}; LOG("%s %s, %.1f m\n", P->target ? "target" : P->thing ? "thing" : "nothing", nm, len2(d));
    }
}
static void show_target(Ctx *c)                                      /* its name, and what A would do with it */
{
    static uint32_t shown[PLAYERS]; static double shown_at[PLAYERS]; uint32_t is = !ME && pad_state.pointer ? 0 : P->target ? P->target : P->thing, go = go_of(c, is); double now = now_s();
    if (go && P->target) pad_hud.p[ME].life = (float)ext_thiscall_f(c, FX("?GetLifeRatio@GoAspect@@QBEMXZ"), ASPECT(go), 0, 0);
    if (is == shown[ME] && (!go || now - shown_at[ME] < 1)) return;
    shown[ME] = is; shown_at[ME] = now; char nm[48] = "", t[64] = ""; int named = go && name_of(c, go, nm, sizeof nm);
    if (go) {
        const char *does = P->target ? "" : rt_r32(G_MEM, go) ? "Talk to " : rt_r32(G_MEM, go + 0x28) ? "Pick up " : HAS(go, "?IsUsable@Go@@QBE_NXZ") ? HAS(go, "?IsContainer@Go@@QBE_NXZ") ? "Open " : "Use " : "Break ";
        snprintf(t, sizeof t, "%s%s", does, named ? nm : P->target ? "Enemy" : "");
    }
    if (strcmp(t, (const char *)pad_hud.p[ME].target) || pad_hud.p[ME].foe != (P->target != 0)) { snprintf((char *)pad_hud.p[ME].target, sizeof pad_hud.p[ME].target, "%s", t); pad_hud.p[ME].foe = P->target != 0; pad_hud.seq++; }
}
static void next_target(Ctx *c, uint32_t hero, int by)               /* from the one there is, to the left or to the right */
{
    V3 f; if (!camera_forward(c, &f)) return;
    Near e[24]; int n = foes(c, hero, f, e, 24), m = 0, at = -1; float a[24];
    for (int i = 0; i < n; i++) if (GOID(e[i].go) == P->target || in_sight(c, MIND(hero), e[i].go)) { e[m] = e[i]; e[m].score = a[m] = atan2f(e[i].right, e[i].ahead); m++; }
    if (!m) { say("No enemy in sight"); return; }
    sorted(e, m); for (int i = 0; i < m; i++) if (GOID(e[i].go) == P->target) at = i;
    if (at < 0) { at = 0; for (int i = 1; i < m; i++) if (e[i].dist < e[at].dist) at = i; } else at = (at + by + m) % m;
    P->target = GOID(e[at].go); P->thing = 0; P->chosen = 1; P->looked = now_s();
    if (logging()) { char nm[48]; name_of(c, e[at].go, nm, sizeof nm); LOG("target %d of %d: %s, %.1f m, %.0f degrees\n", at + 1, m, nm, e[at].dist, e[at].score * 57.29578f); }
}

/* ---------------------------------------------------------------- what is marked while a frame is drawn */
static struct { int on, half; float was_x, was_y; uint32_t cursor; } drawn;
#define NOWHERE 5.0f                                                 /* AppModule +0x154, +0x158: the pointer, -1..1; there is nothing up there */
static int marks(int k) { return players[k].go && pad_state.in_game == 1 && (k ? pad_state.p[k].joined : pad_state.hands && !pad_state.pointer); }   /* this player's target is shown */
static void mark(Ctx *c, uint32_t goid)                              /* the game's own glow: for this frame it is under the pointer */
{
    uint32_t go = go_of(c, goid), db = rt_r32(G_MEM, 0x7a05c8u), one = 1; if (!go || !db || !ASPECT(go)) return;
    if (!(rt_r8(G_MEM, go + 0x95) & 0x40)) {                         /* GoDb: what is under the pointer; whoever isn't really there is taken off again after every frame (0x53ed72) */
        ext_thiscall(c, 0x5f926fu, db + 0x20, 1, &one); rt_w32(G_MEM, rt_r32(G_MEM, db + 0x24) - 4, go); rt_w8(G_MEM, go + 0x95, rt_r8(G_MEM, go + 0x95) | 0x40);
    }
}
/* With half a screen each the pointer is the first player's. While their half is drawn (0) it is where it is in that half, and
 * nowhere in the other one (1); the interface (2) has it on the whole screen again. */
void play_pointer(Ctx *c, int when)
{
    (void)c; static float x, y; static int on; uint32_t app = rt_r32(G_MEM, 0x79cf74u); if (!app) return;
    if (!when) {
        on = pad_state.split && !drawn.on; if (!on) return;
        x = rt_rf32(G_MEM, app + 0x154); y = rt_rf32(G_MEM, app + 0x158); float h = x * 2 + (pad_state.split == 1 ? 1 : -1);
        drawn.was_x = x; drawn.was_y = y; drawn.half = 1; rt_wf32(G_MEM, app + 0x154, fabsf(h) < 1 ? h : 0); if (!(fabsf(h) < 1)) rt_wf32(G_MEM, app + 0x158, NOWHERE);
    } else if (on) { rt_wf32(G_MEM, app + 0x154, when == 1 ? 0 : x); rt_wf32(G_MEM, app + 0x158, when == 1 ? NOWHERE : y); if (when == 2) on = drawn.half = 0; }
}
void play_draw(Ctx *c)                                               /* view.c: right before a frame is drawn */
{
    int panel = pad_state.in_game == 4;                              /* the orders or the new character, and the pointer would only lie on top of them */
    if (!pad_state.connected || (pad_state.in_game != 1 && !panel) || !pad_hero) return;
    if (panel || marks(0)) {                                                  /* and the pointer itself is out of the way */
        uint32_t app = rt_r32(G_MEM, 0x79cf74u), ui = rt_r32(G_MEM, 0x7a065cu), cursor = ui ? rt_r32(G_MEM, ui + 0x100) : 0; if (!app) return;
        if (cursor && rt_r8(G_MEM, cursor + 0x108)) { rt_w8(G_MEM, cursor + 0x108, 0); drawn.cursor = cursor; }
        drawn.was_x = rt_rf32(G_MEM, app + 0x154); drawn.was_y = rt_rf32(G_MEM, app + 0x158); drawn.on = 1;
        rt_wf32(G_MEM, app + 0x154, 0); rt_wf32(G_MEM, app + 0x158, NOWHERE);
    }
    play_pointer(c, 0);
    for (int k = 0; k < PLAYERS; k++) if (marks(k)) mark(c, players[k].target ? players[k].target : players[k].thing);
}
void play_drawn(Ctx *c)                                              /* and at the start of the next one: the pointer is the player's again */
{
    (void)c;
    if (drawn.cursor) { uint32_t ui = rt_r32(G_MEM, 0x7a065cu); if (ui && rt_r32(G_MEM, ui + 0x100) == drawn.cursor) rt_w8(G_MEM, drawn.cursor + 0x108, 1); drawn.cursor = 0; }   /* (whatever was loaded or left since) */
    uint32_t app = rt_r32(G_MEM, 0x79cf74u); if (app && drawn.half) { rt_wf32(G_MEM, app + 0x154, drawn.was_x); rt_wf32(G_MEM, app + 0x158, drawn.was_y); } drawn.half = 0;
    if (!drawn.on) return;
    drawn.on = 0;
    if (app && rt_rf32(G_MEM, app + 0x158) == NOWHERE) { rt_wf32(G_MEM, app + 0x154, drawn.was_x); rt_wf32(G_MEM, app + 0x158, drawn.was_y); }
}
/* The rings on the ground. The game draws them in one go (0x4ec241), for whom is under the pointer and for the selected
 * ones, in one colour for each kind of character (UIGame +0xdc...). It is called through a pointer the engine keeps
 * (SiegeEngine +0x280); ours calls it, and then again for each of our own colours, with our own list of characters. */
#define RINGS 0x47a1f4u
#define RINGS_AT 0x280u
static const uint32_t colours[PLAYERS] = {0xffc01c1cu, 0xff2870c8u, 0xffc87818u, 0xff9040c0u};   /* the first player's targets are red; the others' are as the ring under their own character. As deep as the game's own (its green is 14b214) */
#define PICKED 0xffdcd2b4u                                            /* the light stone of the game's frames */
static uint32_t list_of(uint32_t *at, const uint32_t *v, int n)      /* a guest copy, with room to spare; where it ends */
{
    if (!*at) *at = heap_alloc(w32_process_heap, 8, 4 * 64); for (int i = 0; i < n; i++) rt_w32(G_MEM, *at + 4 * (uint32_t)i, v[i]);
    return *at + 4 * (uint32_t)n;
}
static void ring(Ctx *c, uint32_t self, const uint32_t *goids, int n, uint32_t colour)   /* 0: the game's own colours */
{
    static uint32_t list; uint32_t db = rt_r32(G_MEM, 0x7a05c8u), game = rt_r32(G_MEM, 0x7a0608u), g[32], flags[32], was[7]; int m = 0; if (!db || !game) return;
    for (int i = 0; i < n && m < 32; i++) { uint32_t go = go_of(c, goids[i]); if (go && ASPECT(go)) { g[m] = go; flags[m++] = rt_r32(G_MEM, ASPECT(go) + 0x30); } }
    if (!m) return;
    uint32_t end = list_of(&list, g, m), from = rt_r32(G_MEM, db + 0x20), to = rt_r32(G_MEM, db + 0x24), chosen_end = rt_r32(G_MEM, db + 4);
    for (int i = 0; i < m; i++) rt_w32(G_MEM, ASPECT(g[i]) + 0x30, flags[i] | 8);
    for (uint32_t i = 0; i < 7; i++) { was[i] = rt_r32(G_MEM, game + 0xdc + 4 * i); if (colour) rt_w32(G_MEM, game + 0xdc + 4 * i, colour); }
    rt_w32(G_MEM, db + 0x20, list); rt_w32(G_MEM, db + 0x24, end); rt_w32(G_MEM, db + 4, rt_r32(G_MEM, db));
    ext_thiscall(c, RINGS, self, 0, 0);
    rt_w32(G_MEM, db + 0x20, from); rt_w32(G_MEM, db + 0x24, to); rt_w32(G_MEM, db + 4, chosen_end);
    for (uint32_t i = 0; i < 7; i++) rt_w32(G_MEM, game + 0xdc + 4 * i, was[i]);
    for (int i = 0; i < m; i++) rt_w32(G_MEM, ASPECT(g[i]) + 0x30, flags[i]);
}
int play_bare;                                                       /* View twice: no ring under anybody who is played or selected. What the players aim at keeps its own */
static void rings(Ctx *c)
{
    uint32_t self = c->ecx, db = rt_r32(G_MEM, 0x7a05c8u), chosen_end = db ? rt_r32(G_MEM, db + 4) : 0; int bare = play_bare && pad_state.connected && db;
    if (bare) rt_w32(G_MEM, db + 4, rt_r32(G_MEM, db));
    ext_thiscall(c, RINGS, self, 0, 0); if (bare) rt_w32(G_MEM, db + 4, chosen_end);
    uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, top = c->top;
    if (pad_state.connected && pad_state.in_game == 1 && pad_hero) for (int k = 0; k < PLAYERS; k++) {
        Player *p = &players[k]; if (!marks(k)) continue;
        if (k && !play_bare) ring(c, self, &p->goid, 1, colours[k]);
        if (p->aiming) { uint32_t v[24]; int n = 0; for (int i = 0; i < p->nrange; i++) if (p->range[i] != p->target) v[n++] = p->range[i]; ring(c, self, v, n, colours[k]); }
        if (p->target) ring(c, self, &p->target, 1, p->aiming ? PICKED : colours[k]); else if (p->thing) ring(c, self, &p->thing, 1, 0);
    }
    c->eax = eax; c->ecx = ecx; c->edx = edx; c->top = top; c->esp += 4;
}
static void hook_rings(void)
{
    static uint32_t ours; uint32_t eng = ENGINE(); if (!eng || rt_r32(G_MEM, eng + RINGS_AT) != RINGS) return;
    if (!ours) ours = w32_thunk_register("play!rings", rings);
    if (ours) { rt_w32(G_MEM, eng + RINGS_AT, ours); uint32_t g = rt_r32(G_MEM, 0x7a0608u); LOG("rings are ours; the game's: item %08x, enemy %08x, other %08x, party %08x, played %08x\n", rt_r32(G_MEM, g + 0xdc), rt_r32(G_MEM, g + 0xe0), rt_r32(G_MEM, g + 0xe4), rt_r32(G_MEM, g + 0xe8), rt_r32(G_MEM, g + 0xec)); }
}

/* ---------------------------------------------------------------- what the buttons do */
static uint32_t slot(Ctx *c, uint32_t hero, uint32_t which) { uint32_t inv = INVENTORY(hero); return inv ? ext_thiscall(c, FX("?GetItem@GoInventory@@QBEPAVGo@@W4eInventoryLocation@@@Z"), inv, 1, &which) : 0; }
static uint32_t selected_slot(uint32_t hero) { uint32_t inv = INVENTORY(hero); return inv ? rt_r32(G_MEM, inv + 0x74) : 0; }
/* What the game does for "the selected ones" it can do for others, too: its list of them (GoDb, Go +0x95 bit 0x20) is ours for
 * the length of one call. Nobody hears of it, so the windows and the portraits stay as they are. */
static struct { uint32_t list, from, to, room, was[16], ours[16]; int nwas, nours; } lent;
static void lend(const uint32_t *g, int n)
{
    uint32_t db = rt_r32(G_MEM, 0x7a05c8u); lent.from = rt_r32(G_MEM, db); lent.to = rt_r32(G_MEM, db + 4); lent.room = rt_r32(G_MEM, db + 8); lent.nwas = lent.nours = 0;
    for (uint32_t a = lent.from; a < lent.to && lent.nwas < 16; a += 4) { uint32_t go = rt_r32(G_MEM, a); lent.was[lent.nwas++] = go; rt_w8(G_MEM, go + 0x95, rt_r8(G_MEM, go + 0x95) & ~0x20); }
    for (int i = 0; i < n && i < 16; i++) { lent.ours[lent.nours++] = g[i]; rt_w8(G_MEM, g[i] + 0x95, rt_r8(G_MEM, g[i] + 0x95) | 0x20); }
    uint32_t end = list_of(&lent.list, g, lent.nours); rt_w32(G_MEM, db, lent.list); rt_w32(G_MEM, db + 4, end); rt_w32(G_MEM, db + 8, lent.list + 4 * 64);
}
static void give_back(void)
{
    uint32_t db = rt_r32(G_MEM, 0x7a05c8u); rt_w32(G_MEM, db, lent.from); rt_w32(G_MEM, db + 4, lent.to); rt_w32(G_MEM, db + 8, lent.room);
    for (int i = 0; i < lent.nours; i++) rt_w8(G_MEM, lent.ours[i] + 0x95, rt_r8(G_MEM, lent.ours[i] + 0x95) & ~0x20);
    for (int i = 0; i < lent.nwas; i++) rt_w8(G_MEM, lent.was[i] + 0x95, rt_r8(G_MEM, lent.was[i] + 0x95) | 0x20);
}
static void as_selected(Ctx *c, uint32_t fn, uint32_t self, int nargs, const uint32_t *args)   /* for this player's own characters */
{
    uint32_t m[16], g[16]; int n = party_members(c, m, 16), k = together() ? play_group(c, ME, m, n, g) : 0;
    if (k) lend(g, k);
    ext_thiscall(c, fn, self, nargs, args); if (k) give_back();
}
static void command(Ctx *c, uint32_t goid, double now)               /* as a click on it would */
{
    uint32_t game = rt_r32(G_MEM, 0x7a0608u), ui = game ? rt_r32(G_MEM, game + 0x1c) : 0, a[3] = {goid, 0, 3}; if (!ui) return;
    as_selected(c, 0x5116beu, ui, 3, a); pad_ordered(ME); P->ordered_at = now; if (goid == P->target) P->facing_at = goid; else { P->talks = goid; P->talked = now; } LOG("player %d: order on %08x\n", ME + 1, goid);
}
static void potion(Ctx *c, uint32_t hero, int mana)                  /* with others at the screen everybody drinks their own; the first player sees to those nobody plays */
{
    static uint32_t at, coll; uint32_t m[16], v[16]; int n = party_members(c, m, 16), k = 0; v[k++] = GOID(hero);
    if (!ME) for (int i = 0; i < n; i++) if (m[i] != hero && !owner(m[i]) && is_alive(c, m[i])) v[k++] = GOID(m[i]);
    if (!coll) coll = heap_alloc(w32_process_heap, 8, 16);
    uint32_t end = list_of(&at, v, k), a[2] = {coll, 1}; rt_w32(G_MEM, coll, at); rt_w32(G_MEM, coll + 4, end); rt_w32(G_MEM, coll + 8, end);
    ext_thiscall(c, mana ? 0x5ea0dau : 0x5ea0b7u, rt_r32(G_MEM, 0x7a05b8u), 2, a); LOG("player %d: %s potion for %d\n", ME + 1, mana ? "mana" : "health", k);
}
static int can_act(Ctx *c, uint32_t hero) { uint32_t j = front_job(c, MIND(hero)); return is_alive(c, hero) && j != 0xd && !HAS(hero, "?IsGhost@Go@@QBE_NXZ"); }
static void cast(Ctx *c, uint32_t hero, uint32_t which, double now)
{
    uint32_t spell = slot(c, hero, which), magic = spell ? rt_r32(G_MEM, spell + 0x30) : 0, mind = MIND(hero); P->cast_on = 0;
    if (!magic) { say(which == SPELL_1 ? "No spell in the first slot" : "No spell in the second slot"); return; }
    if (!can_act(c, hero)) return;
    char nm[48]; name_of(c, spell, nm, sizeof nm);
    /* on the enemy if it is a spell for enemies; else on the one of the party who needs it most, the caster last among equals */
    uint32_t on = 0, foe = go_of(c, P->target), m[16]; int n = party_members(c, m, 16), poor = 0; float least = 2;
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
    if (req) { ext_thiscall(c, FX("?RSDoJob@GoMind@@QAEXABUJobReq@@@Z"), mind, 1, &req); pad_ordered(ME); P->ordered_at = now; P->spell = GOID(spell); if (on && on == foe) P->cast_on = P->facing_at = P->target; LOG("casts %s on %08x\n", nm, on); }
    c->esp = esp;
#undef CASTABLE
}
static void swap_weapon(Ctx *c, uint32_t hero)                       /* the buttons beside the portrait do it: they also see to what is in the hands */
{
    uint32_t now = selected_slot(hero), bars = rt_r32(G_MEM, 0x7a060cu), ui = rt_r32(G_MEM, 0x7a0944u); if (!bars || !ui || !can_act(c, hero)) return;
    uint32_t to = now == MELEE ? RANGED : now == RANGED ? MELEE : P->weapon; if (now <= RANGED) P->weapon = now;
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
static void companions(Ctx *c, const uint32_t *m, int n, double now)
{
    static double last; static uint32_t whom[16], were; uint32_t h[PLAYERS], sum = 0; int nh = play_heroes(h), nth = 0; for (int i = 0; i < nh; i++) sum = sum * 31 + h[i];
    if (!nh || (now - last < 0.75 && were == sum)) return;
    if (were != sum) memset(guards, 0, sizeof guards); last = now; were = sum;
    for (int i = 0; i < n && i < 16; i++) {
        uint32_t g = m[i], mind = MIND(g); if (owner(g) || !mind || !is_alive(c, g) || is_selected(c, g) || (orders_of(c, g) & 4)) { guards[i] = 0; continue; }
        uint32_t hero = h[nth++ % nh]; if (guards[i] == g && whom[i] == hero && (front_job(c, mind) == k.guard || is_busy(c, mind))) continue;   /* with more players they are shared out */
        uint32_t a[3] = {hero, en.clear, en.human}; ext_thiscall(c, FX("?RSGuard@GoMind@@QAEXPAVGo@@W4eQPlace@@W4eActionOrigin@@@Z"), mind, 3, a);
        guards[i] = g; whom[i] = hero; LOG("%08x guards %08x\n", g, hero);
    }
}
static int others(Ctx *c, uint32_t hero, uint32_t *o)                /* the ones nobody plays */
{
    uint32_t m[16]; int n = party_members(c, m, 16), j = 0; for (int i = 0; i < n; i++) if (m[i] != hero && !owner(m[i]) && MIND(m[i]) && is_alive(c, m[i])) o[j++] = m[i];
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
    static struct { double last; int turning; } all[PLAYERS]; double dt = now - all[ME].last; all[ME].last = now; uint32_t go = go_of(c, P->facing_at); V3 f; float stick = ME ? fabsf(IN.turn) + fabsf(IN.look) : fabsf(pad_state.turn) + fabsf(pad_state.look);
#define turning all[ME].turning
    if (!go || P->facing_at != P->target || !is_alive(c, go) || !view_on() || (!ME && pad_state.pointer) || IN.x || IN.y || stick || !camera_forward(c, &f)) { P->facing_at = 0; turning = 0; return; }
    Near e = {go}; place_near(c, &e, world(c, go_pos(c, hero)), f); if (e.dist < 0.3f || !(dt > 0) || dt > 0.1) return;
    float off = atan2f(e.right, e.ahead), by = fabsf(off); if (by > 0.4f && !turning) { turning = 1; LOG("comes round to it, %.0f degrees\n", off * 57.29578f); }
    if (turning && by < 0.1f) { turning = 0; LOG("is round\n"); }
    if (turning) { float turn = (off > 0 ? 1 : -1) * fminf(by * 5, 5.0f); if (ME) view_turn(ME, turn * 0.65 * dt); else w32_camera_turn(turn * 150 * dt); }   /* fast at first, then slower */
#undef turning
}

/* What the brain of one who is played starts: turned down (GoMind::SDoJob, this = the mind, a JobReq {jat, jq, qp, origin, ... +0x1c goid}).
 * It goes on defending itself where it stands. */
int play_unasked(Ctx *c)
{
    uint32_t mind = c->ecx, req = ARG(0); if (!pad_state.connected || !k.looked || !pad_hero || !req || pad_state.in_game != 1) return 0;
    int who = 0; while (who < PLAYERS && !(players[who].go && (who ? pad_state.p[who].joined : pad_state.hands) && MIND(players[who].go) == mind)) who++;
    if (who == PLAYERS || rt_r32(G_MEM, req + 0xc) != k.reflex) return 0;
    uint32_t hero = players[who].go, jat = rt_r32(G_MEM, req), eax = c->eax, edx = c->edx, top = c->top; int no = jat == en.move || jat == k.guard || jat == k.follow || jat == k.patrol || jat == k.flee, one = 1;
    uint32_t m[16]; int n = who ? 0 : party_members(c, m, 16); for (int i = 0; i < n; i++) if (m[i] != hero && is_selected(c, m[i])) one = 0;
    if (one && is_attack(jat)) {
        uint32_t t = go_of(c, rt_r32(G_MEM, req + 0x1c)); no = 1;
        if (t && !pad_state.p[who].x && !pad_state.p[who].y) { V3 d = sub(world(c, go_pos(c, t)), world(c, go_pos(c, hero))); no = len2(d) > (selected_slot(hero) == MELEE ? 3.0f : 14.0f); }
    }
    c->eax = eax; c->ecx = mind; c->edx = edx; c->top = top; if (!one || !no) return 0;
    { static double said; double t = now_s(); if (t - said > 2) { said = t; LOG("job %u of its own turned down\n", jat); } }
    c->eax = 0; c->esp += 8; return 1;
}

/* ---------------------------------------------------------------- aiming: A held marks every enemy in range */
static void in_range(Ctx *c, uint32_t hero)
{
    Near e[24]; int n = foes(c, hero, ahead(c, hero), e, 24), m = 0, there = 0;
    for (int i = 0; i < n; i++) if (GOID(e[i].go) == P->target || in_sight(c, MIND(hero), e[i].go)) { P->range[m] = GOID(e[i].go); there |= P->range[m++] == P->target; }
    P->nrange = m; if (!there) { P->target = m ? P->range[0] : 0; P->chosen = m > 0; }
}
static void pick(Ctx *c, float x, float y)                           /* from the one that is picked, the next one that way on the screen */
{
    uint32_t from = go_of(c, P->target); V3 f; if (!from || !camera_forward(c, &f)) return;
    V3 h = world(c, go_pos(c, from)); uint32_t best = 0; float least = 1e9f;
    for (int i = 0; i < P->nrange; i++) {
        uint32_t g = P->range[i] == P->target ? 0 : go_of(c, P->range[i]); if (!g) continue;
        V3 d = sub(world(c, go_pos(c, g)), h); float l = len2(d); if (l < 0.05f) l = 0.05f;
        float to = ((d.z * f.x - d.x * f.z) * x + dot2(d, f) * y) / l; if (to < 0.35f) continue;
        float s = l * (1 + 2 * (1 - to)); if (s < least) { least = s; best = P->range[i]; }
    }
    if (best) { P->target = best; P->chosen = 1; if (logging()) { char nm[48]; name_of(c, go_of(c, best), nm, sizeof nm); LOG("player %d picks %s %08x (%.1f %.1f)\n", ME + 1, nm, best, x, y); } }
}
static void aim(Ctx *c, uint32_t hero, double now)
{
    if (now - P->looked >= 0.1 || !go_of(c, P->target)) { P->looked = now; in_range(c, hero); }
    float x = IN.x, y = IN.y, l = sqrtf(x * x + y * y); if (l < 0.4f) { P->flick_x = P->flick_y = 0; return; }
    x /= l; y /= l; int new_way = x * P->flick_x + y * P->flick_y < 0.6f;   /* a push of the stick is one step; held, one more every now and then */
    if (l > 0.55f && (new_way || now - P->flicked > 0.45)) { P->flick_x = x; P->flick_y = y; P->flicked = now; pick(c, x, y); }
}
static void attack_button(Ctx *c, uint32_t hero, int hit, int up, double now)
{
    if (hit) {
        P->armed = 1; P->aiming = 0; P->pressed = now;
        if (!P->target && P->thing) { command(c, P->thing, now); P->armed = 0; }   /* talk, open, pick up: at once */
    }
    if (P->armed && !up && !P->aiming && now - P->pressed > 0.22 && (P->target || now - P->pressed > 0.5)) {
        P->aiming = 1; P->looked = 0; float l = sqrtf(IN.x * IN.x + IN.y * IN.y); P->flick_x = l > 0.4f ? IN.x / l : 0; P->flick_y = l > 0.4f ? IN.y / l : 0; P->flicked = now;
        static int told; if (told < 3) { told++; say("Stick: choose    Let go: attack    B: cancel"); } LOG("player %d aims\n", ME + 1);
    }
    if (P->aiming) aim(c, hero, now);
    if (P->armed && up) { int was = P->aiming; P->armed = P->aiming = 0; P->nrange = 0; if (P->target) { if (was) P->chosen = 1; command(c, P->target, now); } LOG("player %d %s\n", ME + 1, was ? "lets go" : "taps"); }
}
static void put_down(void) { P->armed = P->aiming = P->nrange = 0; }

/* ---------------------------------------------------------------- who plays whom */
static void takes(Ctx *c, uint32_t go) { P->go = go; P->goid = go ? GOID(go) : 0; P->target = P->thing = 0; P->chosen = 0; put_down(); (void)c; }
static uint32_t next_free(Ctx *c, uint32_t from, int by, const uint32_t *m, int n)
{
    int at = 0; while (at < n && m[at] != from) at++;
    if (at == n) at = by > 0 ? n - 1 : 0;
    for (int i = 1; i <= n; i++) { uint32_t g = m[((at + by * i) % n + n) % n]; if (g != from && !owner(g) && is_alive(c, g) && !(ext_thiscall(c, FX("?IsPackOnly@GoInventory@@QBE_NXZ"), INVENTORY(g), 0, 0) & 0xff)) return g; }   /* (a mule carries, and is nobody's to play) */
    return 0;
}
int creator_open(void); int creator_start(Ctx *c, int player, uint32_t hero); int creator_frame(Ctx *c, const int *hit); uint32_t creator_make(Ctx *c, uint32_t hero); void creator_close(Ctx *c);   /* creator.c */
void saved_left(void);                                               /* returning.c */
static struct { int who, paused; } maker;                            /* a player is making a character of their own */
static void refuse(int who, const char *why) { Player *was = P; P = &players[0]; pad_state.refused |= 1u << who; players[who].in = 0; say("%s", why); P = was; LOG("nobody for player %d\n", who + 1); }
static void pause_for(Ctx *c, int *paused, int on)                   /* the world stands still while a panel is open, unless it did already or others play along */
{
    uint32_t app = rt_r32(G_MEM, 0x79cf74u), yes = 1, no = 0; if (!app) return;
    if (on && !rt_r8(G_MEM, app + 0x7c) && !(w32_callback(c, 0x575afau, 0, 0) & 0xff)) { ext_thiscall(c, FX("?UserPause@AppModule@@QAEX_N@Z"), app, 1, &yes); *paused = 1; }
    if (!on && *paused) { ext_thiscall(c, FX("?UserPause@AppModule@@QAEX_N@Z"), app, 1, &no); *paused = 0; }
}
static struct { int who; double until; char name[40]; } coming;       /* on a guest's Mac: the host makes this player's character */
const char *creator_name(void);
static int is_coming(Ctx *c, uint32_t go) { char nm[48]; return coming.who && !owner(go) && name_of(c, go, nm, sizeof nm) && !strcasecmp(nm, coming.name); }
static void arrives(Ctx *c, const uint32_t *m, int n)
{
    int who = coming.who; if (!who) return;
    if (!pad_state.p[who].joined || pad_state.refused >> who & 1 || players[who].go) { coming.who = 0; return; }
    for (int i = 0; i < n; i++) if (is_coming(c, m[i])) {
        P = &players[who]; P->in = 1; takes(c, m[i]); P->played = 0; LOG("%s has arrived: %08x, for player %d\n", coming.name, m[i], who + 1); coming.who = 0;
        if (is_selected(c, m[i])) { uint32_t off = 0; ext_thiscall(c, FX("?Select@Go@@QAE_N_N@Z"), m[i], 1, &off); }
        P = &players[0]; return;
    }
    if (now_s() > coming.until) { coming.who = 0; refuse(who, "The host did not let the new character in"); }
}
static void make(Ctx *c, int state, const int *hit)                  /* once a frame while the creator is open */
{
    int who = maker.who, done = !pad_state.p[who].joined || (state != 1 && state != 3) ? -1 : creator_frame(c, hit); if (!done) return;
    pause_for(c, &maker.paused, 0);
    uint32_t go = done > 0 ? creator_make(c, players[0].go) : 0;
    if (done > 0 && !go) { done = -1; LOG("creator: it could not be made\n"); }
    if (go == COMING) { coming.who = who; coming.until = now_s() + 12; snprintf(coming.name, sizeof coming.name, "%s", creator_name()); }
    creator_close(c); if (done < 0 && pad_state.p[who].joined) refuse(who, "No new character");
}
static struct { int who; double at; } window;                        /* another player's inventory is open: the game shows it for the selected character */
static void roster(Ctx *c, int state, const uint32_t *m, int n)
{
    double now = now_s(); int member[PLAYERS];
    for (int k = 0; k < PLAYERS; k++) { member[k] = 0; for (int i = 0; i < n; i++) member[k] |= players[k].go == m[i] && players[k].goid == GOID(m[i]); if (!member[k]) { P = &players[k]; takes(c, 0); } }
    int from = pad_state.promote;                                    /* the first player's controller is gone: another one is the first now, with their character */
    if (from > 0 && from < PLAYERS) { uint32_t g = players[from].go; P = &players[from]; takes(c, 0); P = &players[0]; if (g) { takes(c, g); P->played = g; select_only(c, g, m, n); say("Playing on"); } window.who = 0; pad_state.promote = 0; }
    P = &players[0];
    if (window.who && state == 1 && now - window.at > 0.8) { window.who = 0; if (P->go) select_only(c, P->go, m, n); LOG("the window is closed\n"); }
    static int was; if (state == 2 && was != 2 && !window.who) {     /* somebody talks or trades: the bags beside the shop are those of whoever began it */
        int who = 0; double last = 0;
        for (int k = 0; k < PLAYERS; k++) {
            uint32_t g = players[k].go, t = g ? go_of(c, players[k].talks) : 0; if (!t || !rt_r32(G_MEM, t) || players[k].talked < last) continue;
            if (len2(sub(world(c, go_pos(c, g)), world(c, go_pos(c, t)))) < 6) { who = k; last = players[k].talked; }
        }
        if (who) { window.who = who; window.at = now; select_only(c, players[who].go, m, n); LOG("player %d talks\n", who + 1); }
        for (int k = 0; k < PLAYERS; k++) players[k].talks = 0;
    }
    was = state;
    for (int k = 0; k < PLAYERS; k++) {                              /* with the first player's character dead the game selects one that isn't: that one stays its player's */
        uint32_t g = players[k].go; if (!g || !member[k]) continue;
        if (!can_walk(c, g)) players[k].fell = 1; else if (players[k].fell) { players[k].fell = 0; if (!k && state == 1 && !window.who) select_only(c, g, m, n); }
    }
    if (!window.who || !P->go) {                                     /* the selected one, as ever */
        uint32_t s = P->go && is_selected(c, P->go) && can_walk(c, P->go) ? P->go : 0, theirs = 0;   /* (one of several: they stay who they were) */
        for (int i = 0; i < n && !s; i++) if (is_selected(c, m[i]) && is_alive(c, m[i])) { if (owner(m[i]) > 1) theirs = theirs ? theirs : m[i]; else s = m[i]; }
        static int looks; if (looks && state == 1) { looks = 0; if (theirs && P->go) { select_only(c, P->go, m, n); theirs = 0; } }   /* the window is closed: their own one again */
        if (!s && theirs && state != 1) { looks = 1; theirs = 0; }   /* in a window that is only a look into the other one's bags */
        if (!s && theirs && !P->fell) {                                       /* picked the one another player has: they change places */
            Player *q = &players[owner(theirs) - 1]; uint32_t mine = P->go; P = q; takes(c, mine); P = &players[0]; s = theirs;
        }
        if (!s) s = P->go; if (!s) for (int i = 0; i < n && !s; i++) if (!owner(m[i])) s = m[i];
        if (!s && n) s = m[0]; if (s != P->go) takes(c, s);
    }
    arrives(c, m, n);
    for (int k = 1; k < PLAYERS; k++) {
        P = &players[k]; int in = pad_state.p[k].joined && !(pad_state.refused >> k & 1);
        if (!in) { if (P->in) { P->in = P->told = 0; takes(c, 0); say("has dropped out"); LOG("player %d left\n", k + 1); } continue; }
        if (P->go || coming.who) continue;
        uint32_t g = next_free(c, players[k - 1].go, 1, m, n);
        if (!g) {                                                    /* nobody is free: they make a character of their own, if the party has room */
            if (creator_open() || state != 1) continue;
            if (n < 8 && creator_start(c, k, players[0].go)) { maker.who = k; pause_for(c, &maker.paused, 1); }
            else refuse(k, n < 8 ? "Every character is being played" : "The party is full");
            continue;
        }
        P->in = 1; takes(c, g); P->played = 0; LOG("player %d has %08x\n", k + 1, g);
        if (is_selected(c, g)) { uint32_t off = 0; ext_thiscall(c, FX("?Select@Go@@QAE_N_N@Z"), g, 1, &off); }
    }
    P = &players[0]; pad_hero = P->go; int with = 0; for (int k = 0; k < PLAYERS; k++) if (players[k].go) with |= 1 << k;
    if (pad_hud.players != with) { pad_hud.players = with; pad_hud.seq++; }
}
/* Dead in multiplayer: the game's "Respawn as Ghost" (0x49fb2a) for the one who plays it. The game itself has the window for it
 * only while nobody of the party is alive (0x4a4044). */
static int may_respawn(Ctx *c, uint32_t hero)
{
    uint32_t server = rt_r32(G_MEM, 0x7a05ecu); return multiplayer(c) && server && rt_r8(G_MEM, server + 0x2a) && rt_r32(G_MEM, ASPECT(hero) + 0x60) == 3;   /* ls_dead_normal */
}
static void respawn(Ctx *c, uint32_t hero)
{
    uint32_t id = GOID(hero), ui = rt_r32(G_MEM, 0x7a060cu); if (!ui) return;
    ext_thiscall(c, FX("?RSCreateTombstone@UIPartyManager@@QAEPAUCookie__@FuBi@@PBUGoid_@@@Z"), ui, 1, &id);
    ext_thiscall(c, FX("?RSReviveCharacter@UIPartyManager@@QAEPAUCookie__@FuBi@@PBUGoid_@@@Z"), ui, 1, &id); LOG("player %d respawns\n", ME + 1);
}
static void show_down(int down) { if (pad_hud.p[ME].down != down) { pad_hud.p[ME].down = down; pad_hud.seq++; } }
static void swap(Ctx *c, int by, const uint32_t *m, int n)
{
    uint32_t g = next_free(c, P->go, by, m, n); if (!g) { say("Nobody else is free"); return; }
    takes(c, g); if (!ME) { select_only(c, g, m, n); pad_hero = g; }
}

/* ---------------------------------------------------------------- once a frame (pad.c), before it walks */
static uint32_t world_was;
static int buttons(Ctx *c, int state, uint32_t *m, int n)
{
    double now = now_s(); int hit[16], up[16], first = !ME, many = together(); uint32_t held = IN.held;
    for (int b = 0; b < 16; b++) {
        hit[b] = IN.press[b] != P->seen[b]; P->seen[b] = IN.press[b]; up[b] = P->down[b] == 1 && !(held >> b & 1);
        if (hit[b]) { P->down[b] = 1; P->since[b] = now; if (!(held >> b & 1)) up[b] = 1; }   /* (pressed and let go between two frames) */
        if (!(held >> b & 1)) P->down[b] = 0;
    }
    uint32_t hero = P->go; int sel = 0; for (int i = 0; i < n; i++) sel += is_selected(c, m[i]) != 0;
    if (!first) sel = 1;
    if (!hero || !n) return state;
    if (first && wheel.open && (state != 3 && state != 1)) close_wheel(c);
    if (wheel.open) { if (first) use_wheel(c, hero, hit); return wheel.open ? 4 : 1; }
    if (state != 1) { memset(P->down, 0, sizeof P->down); P->target = P->thing = 0; P->chosen = 0; put_down(); return state; }
    if (first && !pad_state.hands) { P->target = P->thing = 0; P->chosen = 0; put_down(); P->played = hero; return state; }
    if (!P->played) {                                                /* the controller's first use here: one of them is played */
        if (first && sel != 1) { select_only(c, hero, m, n); sel = 1; }
        P->played = hero; if (!first) { char nm[48]; name_of(c, hero, nm, sizeof nm); if (P->told) say("%s", nm); else { P->told = 1; say("%s.   Hold Menu to drop out", nm); pad_hud.say_until = now + 5; } if (front_job(c, MIND(hero)) == k.guard) ext_thiscall(c, FX("?RSStop@GoMind@@QAEXW4eActionOrigin@@@Z"), MIND(hero), 1, &en.human); }
    } else if (P->played != hero) {
        P->played = hero; P->target = P->thing = 0; P->chosen = 0; put_down();
        if (sel == 1) { char nm[48]; name_of(c, hero, nm, sizeof nm); say("%s", nm); if (front_job(c, MIND(hero)) == k.guard) ext_thiscall(c, FX("?RSStop@GoMind@@QAEXW4eActionOrigin@@@Z"), MIND(hero), 1, &en.human); }
    }
    if (first && (sel == 1 || many)) companions(c, m, n, now);
    int pointer = first && pad_state.pointer; uint32_t click = pointer ? held & (PAD_A | PAD_X) : 0; if (click & ~P->clicks) pad_ordered(ME); P->clicks = click;   /* the walk waits for what is clicked, too */
    if (pointer) put_down();
    if (!pointer && !P->aiming) look_about(c, hero, now);
    int down = may_respawn(c, hero); show_down(down); if (down && hit[0] && !pointer) { show_down(0); respawn(c, hero); }
    if (hit[0] && !pointer && P->thing && is_ghost(c, hero)) command(c, P->thing, now);
    if (!is_alive(c, hero)) { put_down(); if (many && (hit[8] || hit[9])) swap(c, hit[8] ? -1 : 1, m, n); return state; }
    if ((hit[4] || hit[5]) && !pointer) next_target(c, hero, hit[4] ? -1 : 1);
    if (hit[1] && (P->armed || P->aiming)) { put_down(); hit[1] = 0; P->down[0] = 0; LOG("player %d thinks better of it\n", ME + 1); }
    if (!pointer) attack_button(c, hero, hit[0], up[0], now);
    if (hit[2]) { cast(c, hero, SPELL_1, now); if (P->aiming) put_down(); }
    if (hit[3]) { cast(c, hero, SPELL_2, now); if (P->aiming) put_down(); }
    if (hit[1]) swap_weapon(c, hero);
    if (hit[6] && up[6]) next_stance(c, hero);
    else if (up[6] && now - P->since[6] < 0.35) next_stance(c, hero);
    else if (P->down[6] == 1 && now - P->since[6] > 0.35) { P->down[6] = 2; open_wheel(c, hero); if (wheel.open) return 4; }
    if (many) {                                                      /* alone, these are the game's own keys (host/controller.h) */
        if (hit[7]) as_selected(c, 0x4aa05du, rt_r32(G_MEM, 0x7a060cu), 0, 0);
        if (hit[14]) potion(c, hero, 0);
        if (hit[15]) potion(c, hero, 1);
        if (hit[8] || hit[9]) { swap(c, hit[8] ? -1 : 1, m, n); return state; }
        if (hit[11] && !first) { window.who = ME; window.at = now; select_only(c, hero, m, n); pad_state.want_inventory++; LOG("player %d looks into the bags\n", ME + 1); }
    }
    face(c, hero, now);
    if (IN.pulling && P->down[13]) { P->down[13] = 2; up[13] = 0; }   /* it was for the camera's distance */
    if (up[13] && now - P->since[13] < 0.5) { static const char *const names[] = {"The game's view", "Over the shoulder", "First person"}; uint32_t g[PLAYERS]; if (play_heroes(g) > 2) say("One picture for everybody"); else say("%s", names[view_next()]); }
    if (first) {
        static int told; if (P->down[13] != 1) told = 0;
        else if (!told && now - P->since[13] >= 0.5) { told = 1; char nm[48]; name_of(c, hero, nm, sizeof nm); if (sel > 1) say("Let go: only %s", nm); else if (n > 1) say("Let go: the whole party"); }
        if (up[13] && now - P->since[13] >= 0.5) {                   /* on letting go: until then it can still be for the camera */
            P->played = hero;
            if (sel > 1) { char nm[48]; select_only(c, hero, m, n); name_of(c, hero, nm, sizeof nm); say("Only %s", nm); }
            else { ext_thiscall(c, 0x4eba6bu, rt_r32(G_MEM, 0x7a0608u), 0, 0); say(n > 1 ? "The whole party" : "Nobody else is here"); }
        }
    }
    /* a button that stays down goes on: with the next thing on the ground, with the spell */
    if (!hit[0] && P->down[0] && !P->armed && !P->target && now - P->ordered_at > 0.35 && now - P->since[0] > 0.3) {
        uint32_t j = front_job(c, MIND(hero)), t = go_of(c, P->thing); int busy = is_busy(c, MIND(hero)) && j != en.move && j != en.fidget;
        if (t && !busy && !rt_r32(G_MEM, t) && rt_r32(G_MEM, t + 0x28)) command(c, P->thing, now);
    }
    for (int b = 2; b < 4; b++) if (!hit[b] && P->down[b] && P->cast_on && P->target && now - P->ordered_at > 0.5) {
        uint32_t j = front_job(c, MIND(hero)); if (!is_busy(c, MIND(hero)) || j == en.move || j == en.fidget) cast(c, hero, b == 2 ? SPELL_1 : SPELL_2, now);
    }
    return state;
}
void rumble_frame(Ctx *c);                             /* rumble.c */
int play_frame(Ctx *c, int state, uint32_t *m, int n)                 /* state as PadState.in_game; what it is after this */
{
    uint32_t app = rt_r32(G_MEM, 0x79cf74u), ws = rt_r32(G_MEM, rt_r32(G_MEM, 0x7a05c0u) + 0x20); if (app) { pad_state.at_x = rt_rf32(G_MEM, app + 0x154); pad_state.at_y = rt_rf32(G_MEM, app + 0x158); }
    if (logging()) { static int was; if (was != pad_state.pointer) { was = pad_state.pointer; LOG("pointer %s at %.2f %.2f\n", was ? "held" : "let go", pad_state.at_x, pad_state.at_y); } }
    constants(c); hook_rings(); roster(c, state, m, n);
    if (world_was != ws) { world_was = ws; players[0].played = 0; }
    if (creator_open()) {                                            /* everybody's buttons, as the host adds them up (state 4) */
        int hit[16]; for (int b = 0; b < 16; b++) { hit[b] = pad_state.p[0].press[b] != players[0].seen[b]; players[0].seen[b] = pad_state.p[0].press[b]; players[0].down[b] = 2; }
        make(c, state, hit); P = players; if (creator_open()) return 4; state = 1;
    }
    static int hello; if (hello != pad_state.hello && state == 1 && now_s() > pad_hud.say_until) { hello = pad_state.hello; say("Another controller: press A on it to join in"); }
    static uint32_t marks_seen; if (marks_seen != pad_state.marks) { if ((pad_state.marks - marks_seen) & 1) play_bare ^= 1; marks_seen = pad_state.marks; play_say(pad_state.marks_by, play_bare ? "Markers hidden.   View twice: shown again" : "Markers shown"); }
    for (int k = 0; k < PLAYERS; k++) { P = &players[k]; view_for(k); if (!k || P->go) state = buttons(c, state, m, n); }
    for (int k = 0; k < PLAYERS; k++) { P = &players[k]; view_for(k); show_target(c); }
    P = players; view_for(0); if (P->go) rumble_frame(c); return state;
}
uint32_t play_go(int k) { return players[k].go; }
uint32_t play_spell(Ctx *c, int who)                                  /* the spell that player's character is casting, 0: none */
{
    uint32_t go = players[who].go, mind = go ? GO_MIND(go) : 0, job = mind ? front_job(c, mind) : 0; return mind && (job == k.cast || job == k.cast_at) ? go_of(c, players[who].spell) : 0;
}
int play_who(uint32_t go) { for (int k = 0; k < PLAYERS; k++) if (go && players[k].go == go) return k; return -1; }
/* the world was left, or is loaded again: nobody in it is there any more */
void play_left(Ctx *c)
{
    creator_close(c); saved_left();
    for (int k = 0; k < PLAYERS; k++) {
        Player *p = &players[k]; uint32_t seen[16]; memcpy(seen, p->seen, sizeof seen); int in = p->in; memset(p, 0, sizeof *p); memcpy(p->seen, seen, sizeof seen); p->in = in;
        if (pad_hud.p[k].target[0]) { pad_hud.p[k].target[0] = 0; pad_hud.seq++; }
    }
    maker.paused = 0; window.who = 0; coming.who = 0; memset(guards, 0, sizeof guards); if (wheel.open) { wheel.open = wheel.paused = 0; pad_hud.orders = 0; pad_hud.seq++; }
}
