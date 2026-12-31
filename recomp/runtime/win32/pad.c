/* Walking with a controller's left stick (host/controller.h reads the controller).
 *
 * The game only knows "move to a place", so while the stick is held every selected party member is given a place a
 * little ahead of it, again and again: GoMind::RSMove, the order a click on the ground gives, on the engine's own
 * terrain. The first one leads, the others get places beside and behind it. Letting go gives GoMind::RSStop, the game's
 * own Stop. Nothing else about the characters, the party or the world changes, so a save made this way is an ordinary save.
 *
 * Positions: a SiegePos is {x, y, z, node}: a point in one terrain node's own space. The engine converts between nodes
 * with GetSiegeDifference (0x678e0e), which works in the frame of the node the camera follows ("world"), so a camera
 * direction is turned into a character's node space through the node's own axes measured that way.
 *
 * With no controller connected (or the launcher's Controller row off) pad_frame returns at once. */
#include "w32.h"
#include "ext.h"
#include "pad.h"
#include <math.h>
#include <time.h>

volatile PadState pad_state;

#define FX(name) ({ static uint32_t _a; if (!_a) _a = ext_export(name); _a; })
int party_members(Ctx *c, uint32_t *out, int max);                          /* loa.c */
uint32_t gpstr(Ctx *c, const char *text);                                   /* loa.c: a gpstring of the text (kept) */
int vm_committed(uint32_t addr, uint32_t size);
static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }
static int logging(void) { static int v = -1; if (v < 0) v = getenv("DS_PADLOG") != 0; return v; }
#define LOG(...) do { if (logging()) fprintf(stderr, "pad: " __VA_ARGS__); } while (0)

/* ---------------------------------------------------------------- engine access */
static uint32_t scratch(Ctx *c, uint32_t n) { c->esp -= (n + 15) & ~15u; return c->esp; }
#define go_comp(go, getter) ({ uint32_t _go = (go); _go ? ext_thiscall(c, FX(getter), _go, 0, 0) : 0; })
#define GO_MIND(go)      go_comp(go, "?GetMind@Go@@QAEPAVGoMind@@XZ")
#define ENGINE()         rt_r32(G_MEM, 0x7a05fcu)                     /* siege::SiegeEngine */
static uint32_t go_pos(Ctx *c, uint32_t go)                        /* the Go's SiegePos (guest address) */
{
    uint32_t pl = go_comp(go, "?GetPlacement@Go@@QAEPAVGoPlacement@@XZ");
    return pl ? ext_thiscall(c, FX("?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ"), pl, 0, 0) : 0;
}
/* a FuBi enum constant by name (as loa.c fubi_enum, but safe for flag enums, whose ToString returns no string for a
 * value that isn't a constant), looked up once */
static int enum_lookup(Ctx *c, const char *type, const char *name, uint32_t *out)
{
    for (uint32_t sp = rt_r32(G_MEM, 0x79cf38u); sp; sp = rt_r32(G_MEM, sp + 0x28)) {
        uint32_t n = rt_r32(G_MEM, sp); if (!n || strcmp(GS(n), type)) continue;
        uint32_t to_string = rt_r32(G_MEM, sp + 0xc), b = rt_r32(G_MEM, sp + 0x1c), e = rt_r32(G_MEM, sp + 0x20);
        for (int pass = 0; pass < 2; pass++)
            for (uint32_t k = 0; k < (pass ? 32u : 512u); k++) {
                uint32_t v = pass ? 1u << k : b + k; if (!pass && v >= e) break;
                uint32_t r = w32_callback(c, to_string, 1, &v);
                if (r < 0x10000 || !vm_committed(r, 1) || !vm_committed(r + (uint32_t)strlen(name), 1)) continue;
                if (!strcasecmp(GS(r), name)) { *out = v; return 1; }
            }
    }
    return 0;
}
static struct { int looked, ok; uint32_t alive, clear, human, move; } en;
static int enums(Ctx *c)
{
    if (en.looked) return en.ok;
    en.looked = 1;
    en.ok = enum_lookup(c, "eLifeState", "ls_alive_conscious", &en.alive) && enum_lookup(c, "eQPlace", "qp_clear", &en.clear)
         && enum_lookup(c, "eActionOrigin", "ao_human", &en.human) && enum_lookup(c, "eJobAbstractType", "jat_move", &en.move);
    LOG("alive %u, clear %u, human %u, move %u (%s)\n", en.alive, en.clear, en.human, en.move, en.ok ? "found" : "missing: no walking");
    return en.ok;
}
static int is_selected(Ctx *c, uint32_t go) { return go && (ext_thiscall(c, FX("?IsSelected@Go@@QBE_NXZ"), go, 0, 0) & 0xff); }
static int is_alive(Ctx *c, uint32_t go)
{
    uint32_t as = go_comp(go, "?GetAspect@Go@@QAEPAVGoAspect@@XZ");
    return as && ext_thiscall(c, FX("?GetLifeState@GoAspect@@QBE?AW4eLifeState@@XZ"), as, 0, 0) == en.alive;
}
static uint32_t front_job(Ctx *c, uint32_t mind) { return ext_thiscall(c, FX("?GetFrontActionJat@GoMind@@QBE?AW4eJobAbstractType@@XZ"), mind, 0, 0); }
static int is_busy(Ctx *c, uint32_t mind) { return ext_thiscall(c, FX("?AmBusy@GoMind@@QBE_NXZ"), mind, 0, 0) & 0xff; }

typedef struct { float x, y, z; } V3;
static float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 sub(V3 a, V3 b) { V3 r = {a.x - b.x, a.y - b.y, a.z - b.z}; return r; }
static V3 world(Ctx *c, uint32_t sp)                               /* a SiegePos in the frame of the node the camera follows */
{
    V3 r = {0, 0, 0}; uint32_t eng = ENGINE(); if (!eng || !sp) return r;
    uint32_t refp = rt_r32(G_MEM, eng + 0x38); if (!refp) return r;
    uint32_t esp = c->esp, buf = scratch(c, 32);                    /* the frame's origin {0, 0, 0, node} at buf, the result at buf + 16 */
    rt_w32(G_MEM, buf, 0); rt_w32(G_MEM, buf + 4, 0); rt_w32(G_MEM, buf + 8, 0); rt_w32(G_MEM, buf + 12, rt_r32(G_MEM, refp));
    uint32_t a[3] = {buf + 16, buf, sp}; w32_callback(c, 0x678e0eu, 3, a);   /* GetSiegeDifference(out, a, b) = b - a */
    r.x = rt_rf32(G_MEM, buf + 16); r.y = rt_rf32(G_MEM, buf + 20); r.z = rt_rf32(G_MEM, buf + 24);
    c->esp = esp; return r;
}
static V3 world_of(Ctx *c, uint32_t node, float x, float y, float z)
{
    uint32_t esp = c->esp, sp = scratch(c, 16);
    rt_wf32(G_MEM, sp, x); rt_wf32(G_MEM, sp + 4, y); rt_wf32(G_MEM, sp + 8, z); rt_w32(G_MEM, sp + 12, node);
    V3 r = world(c, sp); c->esp = esp; return r;
}
static int camera_forward(Ctx *c, V3 *fwd)                         /* the camera's direction along the ground */
{
    uint32_t eng = ENGINE(); if (!eng) return 0;
    uint32_t cam = ext_thiscall(c, FX("?GetCamera@SiegeEngine@siege@@QBEABVSiegeCamera@2@XZ"), eng, 0, 0); if (!cam) return 0;
    uint32_t cp = ext_thiscall(c, FX("?GetCameraSiegePos@SiegeCamera@siege@@QBEABUSiegePos@@XZ"), cam, 0, 0);
    uint32_t tp = ext_thiscall(c, FX("?GetTargetSiegePos@SiegeCamera@siege@@QBEABUSiegePos@@XZ"), cam, 0, 0);
    V3 f = sub(world(c, tp), world(c, cp)); f.y = 0;
    float l = sqrtf(f.x * f.x + f.z * f.z); if (l < 1e-4f) return 0;
    fwd->x = f.x / l; fwd->y = 0; fwd->z = f.z / l; return 1;
}

/* ---------------------------------------------------------------- walking */
/* Where to send a character, tried in turn: straight ahead, 4.5 m (long enough that a walk isn't interrupted, short enough
 * to turn at once); when it can't get there (a wall, a rail, a drop) a nearer place, then ever further to the sides, so
 * that it slides along what is in the way */
static const struct { float metres, degrees; } legs[] = {{4.5f, 0}, {2.2f, 0}, {1.1f, 0}, {2.2f, 30}, {2.2f, -30}, {1.8f, 55}, {1.8f, -55}, {1.5f, 75}, {1.5f, -75}};
#define NLEGS ((int)(sizeof legs / sizeof *legs))
typedef struct { uint32_t go, leg; double at, blocked; float ix, iy, near; int held_off, k, same; } Walker;   /* leg: the place it was sent to (guest SiegePos), the k-th of legs[] */
static Walker walkers[16];
static int walking;                         /* the stick was held last frame */
static uint32_t clicks_seen; static double clicked; static float click_x, click_y;   /* an order given with A, and the stick then */

static int place_ahead(Ctx *c, uint32_t go, V3 dir, float d, uint32_t out)
{
    uint32_t hp = go_pos(c, go); if (!hp) return 0;
    uint32_t node = rt_r32(G_MEM, hp + 12); float px = rt_rf32(G_MEM, hp), py = rt_rf32(G_MEM, hp + 4), pz = rt_rf32(G_MEM, hp + 8);
    V3 o = world_of(c, node, px, py, pz), ex = sub(world_of(c, node, px + 1, py, pz), o), ez = sub(world_of(c, node, px, py, pz + 1), o);
    float lx = dot(dir, ex), lz = dot(dir, ez), l = sqrtf(lx * lx + lz * lz); if (l < 1e-4f) return 0;
    lx /= l; lz /= l;
    rt_wf32(G_MEM, out, px + lx * d); rt_wf32(G_MEM, out + 4, py); rt_wf32(G_MEM, out + 8, pz + lz * d); rt_w32(G_MEM, out + 12, node);
    uint32_t a[4] = {out, fbits(2.0f), 1, 0};
    if (!(ext_thiscall(c, 0x663232u, ENGINE(), 4, a) & 0xff)) return 0;   /* SiegeEngine::AdjustPointToTerrain */
    return fabsf(world(c, out).y - o.y) < 0.6f + d;                  /* not the ground under a bridge or a cliff */
}
static Walker *walker(uint32_t go, int make)
{
    Walker *spare = 0;
    for (int i = 0; i < 16; i++) { if (walkers[i].go == go) return &walkers[i]; if (!walkers[i].go && !spare) spare = &walkers[i]; }
    if (!make || !spare) return 0;
    spare->go = go; spare->at = spare->blocked = 0; spare->held_off = spare->k = spare->same = 0; if (!spare->leg) spare->leg = heap_alloc(w32_process_heap, 8, 16);
    return spare->leg ? spare : 0;
}
static void forget(void) { walking = 0; for (int i = 0; i < 16; i++) walkers[i].go = 0; }
static void stop(Ctx *c, const uint32_t *m, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t mind = walker(m[i], 0) && is_alive(c, m[i]) ? GO_MIND(m[i]) : 0; if (!mind) continue;
        if (is_busy(c, mind) && front_job(c, mind) != en.move) continue;   /* an attack or another order given meanwhile plays on */
        ext_thiscall(c, FX("?RSStop@GoMind@@QAEXW4eActionOrigin@@@Z"), mind, 1, &en.human);
        LOG("stop %08x\n", m[i]);
    }
    forget();
}
static void walk(Ctx *c, const uint32_t *m, int n, double now)
{
    float x = pad_state.x, y = pad_state.y, l = sqrtf(x * x + y * y);
    if (l < 0.01f) { if (walking) stop(c, m, n); return; }
    x /= l; y /= l;
    V3 f; if (!camera_forward(c, &f)) return;
    V3 d = {f.x * y - f.z * x, 0, f.z * y + f.x * x};                /* right of forward on screen is (-f.z, 0, f.x) */
    if (pad_state.clicks != clicks_seen) { clicks_seen = pad_state.clicks; clicked = now; click_x = x; click_y = y; for (int i = 0; i < 16; i++) walkers[i].held_off = 1; }
    walking = 1; int walked = 0; V3 lead = {0, 0, 0};
    for (int i = 0; i < n; i++) {
        uint32_t go = m[i], mind; if (!is_selected(c, go) || !is_alive(c, go) || !(mind = GO_MIND(go))) continue;
        Walker *w = walker(go, 1); if (!w) continue;
        int place = walked++;                                         /* 0 leads, the others follow in a double file */
        if (!place) lead = world(c, w->at ? w->leg : go_pos(c, go));
        if (w->held_off) {                                           /* A while walking (attack, talk, pick up): the order plays until the stick turns away from it */
            if (x * click_x + y * click_y < 0.82f) w->held_off = 0;
            else if (now - clicked < 0.35 || (is_busy(c, mind) && front_job(c, mind) != en.move)) continue;
            else w->held_off = 0;
        }
        int turned = x * w->ix + y * w->iy < 0.985f;                  /* (as the stick has it: the world frame turns with the camera's node) */
        if (turned) { w->k = w->same = 0; w->blocked = 0; }
        else if (now < w->blocked) continue;
        else if (w->at) {
            uint32_t a[2] = {w->leg, go_pos(c, go)}; float left = a[1] ? (float)ext_call_f(c, 0x678deau, 2, a) : 0;   /* GetSiegeDistance */
            float near = w->near; int moving = front_job(c, mind) == en.move;
            if (now - w->at < 0.15 || (moving && left > near && now - w->at < 0.5)) continue;
            if (!moving && left > near) w->k++, w->same = 0;          /* no way there */
            else if (w->k && ++w->same >= 3) w->k = w->same = 0;       /* sliding along something: is the way free again? */
        }
        uint32_t esp = c->esp, tgt = scratch(c, 16); int ok = 0; float metres = 0;
        if (place && !w->k) {                                         /* a place beside or behind where the first one is going, so that they don't bunch up */
            float back = 1.5f * (float)((place + 1) / 2), side = place & 1 ? 1.0f : -1.0f; V3 h = world(c, go_pos(c, go));
            V3 v = {lead.x - d.x * back - d.z * side - h.x, 0, lead.z - d.z * back + d.x * side - h.z}; metres = sqrtf(v.x * v.x + v.z * v.z);
            if (metres > 0.3f && metres < 20) { ok = place_ahead(c, go, v, metres, tgt); w->near = fminf(2.2f, metres * 0.49f); }
        }
        for (; w->k < NLEGS && !ok; w->k += !ok) {
            float t = legs[w->k].degrees * (float)M_PI / 180, ct = cosf(t), st = sinf(t);
            V3 e = {d.x * ct - d.z * st, 0, d.z * ct + d.x * st}; ok = place_ahead(c, go, e, legs[w->k].metres, tgt); w->near = legs[w->k].metres * 0.49f; metres = legs[w->k].metres;
        }
        w->ix = x; w->iy = y;
        if (!ok) { w->k = w->same = 0; w->at = 0; w->blocked = now + 0.4; LOG("no way ahead for %08x\n", go); }
        else {
            memcpy(GP(w->leg), GP(tgt), 16); w->at = now;
            uint32_t a[3] = {tgt, en.clear, en.human};
            ext_thiscall(c, FX("?RSMove@GoMind@@QAEXABUSiegePos@@W4eQPlace@@W4eActionOrigin@@@Z"), mind, 3, a);
            LOG("move %08x (%.2f %.2f) %.1f m, try %d -> %.2f %.2f %.2f node %08x\n", go, x, y, metres, w->k, rt_rf32(G_MEM, tgt), rt_rf32(G_MEM, tgt + 4), rt_rf32(G_MEM, tgt + 8), rt_r32(G_MEM, tgt + 12));
        }
        c->esp = esp;
        if (!place) lead = world(c, w->at ? w->leg : go_pos(c, go));
    }
}

/* ---------------------------------------------------------------- is a game window open? */
static uint32_t gstr_perm(const char *s)                             /* a guest copy of a string, kept for good */
{
    static struct { const char *s; uint32_t g; } cache[64]; static int n;
    for (int i = 0; i < n; i++) if (cache[i].s == s) return cache[i].g;
    uint32_t g = heap_alloc(w32_process_heap, 8, (uint32_t)strlen(s) + 1); strcpy((char *)GP(g), s);
    if (n < 64) { cache[n].s = s; cache[n].g = g; n++; }
    return g;
}
static int menu_open(Ctx *c)
{
    /* {window, interface}: a window that only shows while that screen is open (the interfaces themselves stay loaded) */
    static const char *const windows[][2] = {
        {"button_inventory_exit", "inventory"}, {"pack_mule_button_inventory_exit", "inventory"}, {"character_paperdoll", "character"},
        {"button_spellbook_close", "spell"}, {"button_gold_human_1", "multi_inventory"}, {"button_cancel", "store"},
        {"dialogue_main_bg", "dialogue_box"}, {"exit_game_button", "in_game_menu"}, {"button_x", "journal"}, {"button_save_cancel", "loadsave_game"},
        {"button_ok", "options_audio"}, {"button_ok", "options_game"}, {"button_ok", "options_video"}, {"button_ok", "options_input"},
        {"button_ok", "options_bindings"}, {"background", "backend_dialog"}, {"button_confirm", "gold_transfer"}, {"defeat_background", "defeat_menu"},
        {"dialog_box_eg_bg", "end_game"}, {"button_close", "lore_book"}, {"button_stat_okay", "hire_stats"}};
    uint32_t shell = rt_r32(G_MEM, 0x7a065cu); if (!shell) return 0;
    const char *open = 0;
    for (size_t i = 0; i < sizeof windows / sizeof *windows && !open; i++) {
        uint32_t n = gpstr(c, windows[i][1]);
        if (!(ext_thiscall(c, FX("?IsInterfaceVisible@UIShell@@QAE_NABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@@Z"), shell, 1, &n) & 0xff)) continue;
        uint32_t a[2] = {gstr_perm(windows[i][0]), gstr_perm(windows[i][1])}, w = ext_thiscall(c, 0x6e06d3u, shell, 2, a);   /* UIShell::FindUIWindow */
        if (w && (ext_thiscall(c, FX("?GetVisible@UIWindow@@QBE_NXZ"), w, 0, 0) & 0xff)) open = windows[i][1];
    }
    static const char *was; if (was != open) { was = open; LOG("window open: %s\n", open ? open : "(none)"); }
    return open != 0;
}

/* ---------------------------------------------------------------- once a frame, at WorldTime::Update (hooks.c) */
static void frame(Ctx *c)
{
    double now = now_s(); int state = 0;
    uint32_t ws = rt_r32(G_MEM, rt_r32(G_MEM, 0x7a05c0u) + 0x20);
    int in_game = w32_callback(c, FX("?IsInGame@@YA_NW4eWorldState@@@Z"), 1, &ws) & 0xff;
    if (in_game && ws != 27 && enums(c)) {                             /* 27: ws_sp_nis, a cutscene plays */
        uint32_t m[16]; int n = party_members(c, m, 16);
        static double menu_t; static int menu; if (now - menu_t > 0.1 || now < menu_t) { menu_t = now; menu = menu_open(c); }
        uint32_t app = rt_r32(G_MEM, 0x79cf74u); int paused = app && G_MEM[app + 0x7c];   /* AppModule::IsUserPaused */
        if (n) state = menu ? 2 : paused ? 3 : 1;
        if (n && !menu && !paused) walk(c, m, n, now);
        else if (walking && n) stop(c, m, n);
        else forget();
        if (logging() && n) {                                         /* what the first of them is doing, when it changes */
            static uint32_t job, busy; uint32_t mind = GO_MIND(m[0]), j = front_job(c, mind), b = (uint32_t)is_busy(c, mind);
            if (j != job || b != busy) { job = j; busy = b; LOG("job %u%s\n", j, b ? ", busy" : ""); }
        }
        if (logging()) {                                              /* where the first of them is, once a second */
            static double t; if (n && now - t > 1.0) { t = now; V3 w = world(c, go_pos(c, m[0])), f = {0, 0, 0}; camera_forward(c, &f);
                int sel = 0; for (int i = 0; i < n; i++) sel += is_selected(c, m[i]);
                LOG("party of %d, %d selected; first at %.2f %.2f %.2f, camera forward %.2f %.2f, job %u%s\n", n, sel, w.x, w.y, w.z, f.x, f.z, front_job(c, GO_MIND(m[0])), paused ? ", paused" : ""); }
        }
    } else forget();
    if (pad_state.in_game != state) { pad_state.in_game = state; LOG("state %d (world state %u)\n", state, ws); }
    pad_state.seen = now;
}
void pad_frame(Ctx *c)
{
    if (!pad_state.connected) { if (walking) forget(); return; }
    uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, top = c->top;   /* the caller's registers: `this` is in ecx */
    double t0 = logging() ? now_s() : 0;
    frame(c); c->eax = eax; c->ecx = ecx; c->edx = edx; c->top = top;
    if (logging()) {                                                  /* what it costs a frame */
        static double sum, worst; static int n; double t = now_s() - t0; sum += t; if (t > worst) worst = t;
        if (++n == 600) { LOG("cost: %.3f ms a frame on average, %.2f ms at most\n", sum / n * 1000, worst * 1000); sum = worst = 0; n = 0; }
    }
}
