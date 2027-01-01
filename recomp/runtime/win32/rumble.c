/* What the hands feel: a controller shakes with what happens to the character it plays (the motors: host/rumble.h).
 *
 * The game tells every character what it does and what is done to it: Go::HandleMessage hands a world message to each of
 * its parts, through their tables of functions. The entry in GoMind's table is ours: it passes the message on, and then
 * looks whether a player had a hand in it. How a blow feels comes from what is in the hand (a hammer is not a dagger), a
 * wound from how much of the life it took. The ground shakes when the game shakes the camera, which it does for every
 * stomp, explosion and heavy step. */
#include "go.h"
#define HANDLE_MESSAGE 0x2c                                           /* its place in a part's table */
#define ASPECT(go)     go_comp(go, "?GetAspect@Go@@QAEPAVGoAspect@@XZ")
#define INVENTORY(go)  go_comp(go, "?GetInventory@Go@@QAEPAVGoInventory@@XZ")
#define GOID(go)       rt_r32(G_MEM, (go) + 0x4c)
int play_who(uint32_t go);                                            /* play.c: which player's character it is, -1: nobody's */
uint32_t play_go(int k);                                              /* and that player's character, 0: none */
uint32_t play_spell(Ctx *c, int who);                                 /* and the spell it is casting, 0: none */

enum { MISSED, KILLED_IT, ATTACKED, SHOT_AT, DAMAGED, KILLED, SENSELESS, LEVEL_UP, FIRED, EVENTS };
static uint32_t ev[EVENTS]; static uint32_t nature = ~0u; static struct { uint32_t table, was; } mind; static int looked;
static struct { uint32_t goid, from, hit; float life, most; int cast; double hurt, blow, gone, at; } own[PLAYERS];

/* ---------------------------------------------------------------- shocks */
/* power 0..1, sharp 0 (a thud) .. 1 (a click), and how long it takes to fade */
static void shock(int k, float power, float sharp, float time, const char *why)
{
    uint32_t n = pad_state.shocks[k].n; if (power <= 0) return; if (power > 1) power = 1;
    pad_state.shocks[k].s[n % SHOCKS].power = power; pad_state.shocks[k].s[n % SHOCKS].sharp = sharp; pad_state.shocks[k].s[n % SHOCKS].time = time;
    __atomic_store_n(&pad_state.shocks[k].n, n + 1, __ATOMIC_RELEASE); LOG("rumble: player %d %.2f, %.2f sharp, %.2f s: %s\n", k + 1, power, sharp, time, why);
}
/* what is in the hand: how heavy its blow is, how sharp and how long */
typedef struct { const char *name; float power, sharp, time; uint32_t id; } Feel;
static Feel feels[] = {{"ac_dagger", 0.30f, 0.90f, 0.09f, 0}, {"ac_sword", 0.42f, 0.70f, 0.12f, 0}, {"ac_club", 0.46f, 0.40f, 0.13f, 0}, {"ac_staff", 0.42f, 0.45f, 0.13f, 0}, {"ac_axe", 0.54f, 0.55f, 0.15f, 0},
    {"ac_mace", 0.60f, 0.30f, 0.17f, 0}, {"ac_hammer", 0.70f, 0.15f, 0.21f, 0}, {"ac_beastfu", 0.34f, 0.35f, 0.10f, 0}, {"ac_bow", 0.24f, 0.85f, 0.08f, 0}, {"ac_minigun", 0.20f, 0.70f, 0.07f, 0},
    {"ac_combat_magic", 0.50f, 0.35f, 0.24f, 0}, {"ac_nature_magic", 0.36f, 0.60f, 0.20f, 0}};
enum { KINDS = sizeof feels / sizeof *feels, FISTS = 7, SPELLS = 10 };
typedef struct { Feel f; int two, melee; } Hand;
static int spell_feel(Ctx *c, uint32_t spell)                         /* a spell's line in feels, -1: it is none */
{
    uint32_t magic = go_comp(spell, "?GetMagic@Go@@QAEPAVGoMagic@@XZ"); if (!magic || !(ext_thiscall(c, FX("?IsSpell@GoMagic@@QBE_NXZ"), magic, 0, 0) & 0xff)) return -1;
    return SPELLS + (ext_thiscall(c, FX("?GetMagicClass@GoMagic@@QBE?AW4eMagicClass@@XZ"), magic, 0, 0) == nature);
}
static Hand in_hand(Ctx *c, int k)                                   /* what the player's character strikes, shoots or casts with */
{
    Hand h = {feels[FISTS], 0, 1}; if (own[k].cast) { h.f = feels[own[k].cast]; h.melee = 0; return h; }
    uint32_t inv = INVENTORY(play_go(k)), it = inv ? ext_thiscall(c, FX("?GetSelectedItem@GoInventory@@QBEPAVGo@@XZ"), inv, 0, 0) : 0, at = go_comp(it, "?GetAttack@Go@@QAEPAVGoAttack@@XZ"); int spell = spell_feel(c, it);
    if (spell > 0) { h.f = feels[spell]; h.melee = 0; return h; }
    if (!at) return h;
    uint32_t kind = ext_thiscall(c, FX("?GetAttackClass@GoAttack@@QBE?AW4eAttackClass@@XZ"), at, 0, 0); for (int i = 0; i < SPELLS; i++) if (feels[i].id == kind) { h.f = feels[i]; h.melee = i < 8; }
    h.two = ext_thiscall(c, FX("?GetIsTwoHanded@GoAttack@@QBE_NXZ"), at, 0, 0) & 0xff;
    if (h.two && h.melee) { h.f.power *= 1.3f; h.f.time *= 1.35f; h.f.sharp *= 0.8f; }
    return h;
}

/* ---------------------------------------------------------------- what happens */
/* whose doing it is: the player's own, or that of an arrow or a spell of theirs */
static int whose(Ctx *c, uint32_t goid)
{
    for (int k = 0; k < PLAYERS; k++) if (goid && own[k].goid == goid) return k;
    uint32_t go = goid ? ext_thiscall(c, FX("?GetGo@Goid_@@ABEPAVGo@@XZ"), goid, 0, 0) : 0;
    for (int depth = 0; go && depth < 4; depth++) { int k = play_who(go); if (k >= 0) return k; go = ext_thiscall(c, FX("?GetParent@Go@@QBEPAV1@XZ"), go, 0, 0); }   /* what it belongs to */
    return -1;
}
static void blow(Ctx *c, int k, uint32_t from, uint32_t to)          /* somebody is wounded by a player */
{
    double now = now_s(); uint32_t go = play_go(k); if (!go) return;
    int again = own[k].hit == to && now - own[k].blow < 0.22; own[k].hit = to; own[k].blow = now;   /* a flame or a beam wounds in every frame: a murmur, not blow upon blow */
    if (again) { if (now - own[k].at > 0.08) { own[k].at = now; shock(k, 0.14f, 0.5f, 0.12f, "it goes on"); } return; }
    Hand h = in_hand(c, k); own[k].at = now;
    shock(k, from == own[k].goid || !h.melee ? h.f.power : 0.3f, h.f.sharp, h.f.time, h.f.name);
}
static void happened(Ctx *c, uint32_t go, uint32_t what, uint32_t from, uint32_t to)
{
    int me = play_who(go), by; if (to != GOID(go)) return;           /* (the party hears what its members hear) */
    if (me < 0) { if (what == ev[DAMAGED] && (by = whose(c, from)) >= 0) blow(c, by, from, to); return; }
    Hand h;
    if (what == ev[FIRED]) { int s = spell_feel(c, play_spell(c, me)); own[me].cast = s > 0 ? s : 0; h = in_hand(c, me); if (!h.melee) shock(me, h.f.power * 0.8f, h.f.sharp, h.f.time, "lets go"); }
    else if (what == ev[MISSED]) { h = in_hand(c, me); if (h.melee) shock(me, 0.10f + h.f.power * 0.15f, h.f.sharp, 0.08f, "misses"); }
    else if (what == ev[KILLED_IT]) { h = in_hand(c, me); shock(me, fminf(1, 0.2f + h.f.power * 1.15f), h.f.sharp * 0.6f, h.f.time * 1.6f, "kills"); }
    else if (what == ev[ATTACKED] || what == ev[SHOT_AT]) shock(me, 0.13f, 0.9f, 0.06f, "is missed");
    else if (what == ev[KILLED] || what == ev[SENSELESS]) { if (now_s() - own[me].gone > 4) { own[me].gone = now_s(); shock(me, 1, 0.1f, 0.9f, "falls"); } }
    else if (what == ev[LEVEL_UP]) shock(me, 0.4f, 0.8f, 0.35f, "gains a level");
}
static void heard(Ctx *c)
{
    uint32_t me = c->ecx, msg = ARG(0), go = rt_r32(G_MEM, me + 4), what = msg ? rt_r32(G_MEM, msg) : 0, from = msg ? rt_r32(G_MEM, msg + 4) : 0, to = msg ? rt_r32(G_MEM, msg + 8) : 0;
    ext_thiscall(c, mind.was, me, 1, &msg); uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx;
    if (pad_state.connected && pad_state.in_game == 1 && go) for (int i = 0; i < EVENTS; i++) if (ev[i] == what) { happened(c, go, what, from, to); break; }
    c->eax = eax; c->ecx = ecx; c->edx = edx; c->esp += 8;
}

/* ---------------------------------------------------------------- the ground */
/* The effects' scripts shake the camera with CameraAgent::SubmitCameraOffset, at random to and fro in every frame, by a little
 * less the farther away it is. Scripts reach the engine through its table of exported functions: the two entries are ours,
 * and pass the call on. */
static struct { const char *name; uint32_t was; } offset[2] = {{"?SubmitCameraOffset@CameraAgent@@QAEXABUSiegePos@@@Z", 0}, {"?SubmitCameraOffset@CameraAgent@@QAEXABUvector_3@@@Z", 0}};
static float ground; static double ground_at;
static void shaken(Ctx *c, int which)
{
    uint32_t me = c->ecx, at = ARG(0); if (at) { V3 v = r_v3(at); float a = sqrtf(dot(v, v)); if (isfinite(a) && a > ground) ground = a; }
    ext_thiscall(c, offset[which].was, me, 1, &at); c->esp += 8;
}
static void shaken_world(Ctx *c) { shaken(c, 0); }
static void shaken_view(Ctx *c)  { shaken(c, 1); }
void rumble_listen(void)                                              /* before the game starts and reads its table (run.c) */
{
    const char *e = getenv("DS_RUMBLE"); if (e && !strcmp(e, "0")) return;
    uint32_t base = w32_image_base, ed = base + rt_r32(G_MEM, base + rt_r32(G_MEM, base + 0x3c) + 0x78), n = rt_r32(G_MEM, ed + 24), fun = base + rt_r32(G_MEM, ed + 28), names = base + rt_r32(G_MEM, ed + 32), ord = base + rt_r32(G_MEM, ed + 36);
    for (uint32_t i = 0; i < n; i++) for (int k = 0; k < 2; k++) if (!strcmp(GS(base + rt_r32(G_MEM, names + 4 * i)), offset[k].name)) {
        uint32_t at = fun + 4 * rt_r16(G_MEM, ord + 2 * i); offset[k].was = base + rt_r32(G_MEM, at); ext_readable();
        rt_w32(G_MEM, at, w32_thunk_register(k ? "rumble!SubmitCameraOffset(vector_3)" : "rumble!SubmitCameraOffset(SiegePos)", k ? shaken_view : shaken_world) - base);
    }
}
static void ground_frame(void)
{
    double now = now_s(); ground *= expf(-(float)fmin(1, now - ground_at) * 9); ground_at = now; if (!isfinite(ground)) ground = 0;
    float g = ground < 0.004f ? 0 : fminf(1, 0.72f * sqrtf(ground)); if (logging()) { static float said; if (fabsf(g - said) > 0.1f || (g <= 0 && said > 0)) { said = g; LOG("rumble: the ground %.2f\n", g); } }
    pad_state.ground = g;
}
void rumble_frame(Ctx *c)                                             /* once a frame in the world (play.c) */
{
    if (!looked) {
        static const char *const names[] = {"we_engaged_missed", "we_engaged_hit_killed", "we_attacked_melee", "we_attacked_ranged", "we_damaged", "we_killed", "we_lost_consciousness", "we_leveled_up", "we_anim_weapon_fire"};
        looked = 1; for (int i = 0; i < EVENTS; i++) if (!enum_lookup(c, "eWorldEvent", names[i], &ev[i])) { ev[i] = ~0u; LOG("rumble: %s is unknown\n", names[i]); }
        for (int i = 0; i < KINDS; i++) if (!enum_lookup(c, "eAttackClass", feels[i].name, &feels[i].id)) { feels[i].id = ~0u; LOG("rumble: %s is unknown\n", feels[i].name); }
    }
    if (nature == ~0u && !enum_lookup(c, "eMagicClass", "mc_nature_magic", &nature)) { nature = ~1u; LOG("rumble: mc_nature_magic is unknown\n"); }
    uint32_t m = GO_MIND(play_go(0));
    if (m && !mind.table) {
        uint32_t t = rt_r32(G_MEM, m); mind.table = t; mind.was = rt_r32(G_MEM, t + HANDLE_MESSAGE);
        if (mind.was == 0x5d0b54u) rt_w32(G_MEM, t + HANDLE_MESSAGE, w32_thunk_register("rumble!GoMind::HandleMessage", heard)); else LOG("rumble: GoMind's messages go to %08x: left alone\n", mind.was);
    }
    double now = now_s();
    for (int k = 0; k < PLAYERS; k++) {
        uint32_t go = play_go(k), as = ASPECT(go); if (!as) { own[k].goid = 0; continue; }
        float life = (float)ext_thiscall_f(c, FX("?GetCurrentLife@GoAspect@@QBEMXZ"), as, 0, 0), most = (float)ext_thiscall_f(c, FX("?GetMaxLife@GoAspect@@QBEMXZ"), as, 0, 0);
        if (own[k].goid == GOID(go) && own[k].most == most && most > 0 && own[k].life > 0 && life < own[k].life - 0.01f) {   /* (a blow to somebody who lies there already is not felt) */
            float part = (own[k].life - life) / most; int again = part < 0.04f && now - own[k].hurt < 0.22;
            if (!again) shock(k, 0.28f + 2.2f * part, 0.25f, 0.12f + fminf(0.5f, part), "is wounded");
            else if (now - own[k].at > 0.08) { own[k].at = now; shock(k, 0.12f + 3 * part, 0.4f, 0.12f, "is still being wounded"); }
            own[k].hurt = now;
        }
        own[k].goid = GOID(go); own[k].life = life; own[k].most = most;
    }
    ground_frame();
}
