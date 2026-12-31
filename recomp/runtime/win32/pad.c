/* Walking with a controller's left stick (host/controller.h reads the controller).
 *
 * The game only knows "move to a place", so while the stick is held every selected party member is given a place a
 * little ahead of it, again and again: GoMind::RSMove, the order a click on the ground gives, on the engine's own
 * terrain. The first one leads: it walks where the stick points, at the speed the engine walks it, and its orders keep the
 * engine's plan close behind it. The others get places beside and behind it. Letting go gives GoMind::RSStop, the game's
 * own Stop, and the leader stands where it is. Nothing is added to the characters, the party or the world, so a save made
 * this way is an ordinary save.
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
static struct { int looked, ok; uint32_t alive, clear, human, move, fidget; } en;
static int enums(Ctx *c)
{
    if (en.looked) return en.ok;
    en.looked = 1;
    en.ok = enum_lookup(c, "eLifeState", "ls_alive_conscious", &en.alive) && enum_lookup(c, "eQPlace", "qp_clear", &en.clear)
         && enum_lookup(c, "eActionOrigin", "ao_human", &en.human) && enum_lookup(c, "eJobAbstractType", "jat_move", &en.move);
    if (!enum_lookup(c, "eJobAbstractType", "jat_fidget", &en.fidget)) en.fidget = ~0u;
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

/* ---------------------------------------------------------------- an even stride */
/* The engine plans a walk as places with times and plays it back in GoFollower::Update, each place as a curve from halfway
 * the stretch before it to halfway the stretch after it. The curve takes the place to be reached halfway in time, so where
 * a short stretch meets a long one the character crawls and then leaps ahead at up to twice its speed. After a click that
 * happens once, at the start; with the stick every new order does it, and each order only counts from the end of the
 * stretch being walked, up to a quarter of a second later. So here:
 *  - the one the stick walks goes where the stick points, over ground that is looked at every frame (walk(), below), at the
 *    plan's pace. The plan is kept coming after it, and the pace makes up for the distance between them;
 *  - the others, and the first one on its way to a halt or on an order given with A, walk their plan (its places and
 *    times) evenly: a curve that keeps the speed of each stretch, and a change of plan is eased into.
 * The place is written into the plan's current curve for the engine's own update to play, and taken out again after it. */
typedef struct {
    uint32_t go, node; V3 s, u, dir;                                  /* place, speed and heading, in `node`'s space */
    uint32_t goal_node; V3 goal;                                      /* where the plan ends */
    int steered, fresh, hold, ended, stood; float pace, off; double paced, held;   /* off: metres between it and its plan; hold: it has stopped and stands while its plan runs out; stood: and that is over */
    V3 want; int walks; uint32_t want_ref, want_frame;                /* the way it is to face (world's frame) and whether it is to walk there, as of that frame */
} Stride;
static Stride strides[16]; static int nstrides; static uint32_t strides_in;   /* the world state they walk in: in any other (a save loads, a cutscene) their characters may be gone */
static uint32_t world_state(void) { uint32_t w = rt_r32(G_MEM, 0x7a05c0u); return w ? rt_r32(G_MEM, w + 0x20) : 0; }
#define FOLLOWER_UPDATE 0x5fbb3cu
static double rd64(uint32_t a) { double d; memcpy(&d, GP(a), 8); return d; }
static void wr64(uint32_t a, double d) { memcpy(GP(a), &d, 8); }
static V3 r_v3(uint32_t a) { V3 v = {rt_rf32(G_MEM, a), rt_rf32(G_MEM, a + 4), rt_rf32(G_MEM, a + 8)}; return v; }
static void w_v3(uint32_t a, V3 v) { rt_wf32(G_MEM, a, v.x); rt_wf32(G_MEM, a + 4, v.y); rt_wf32(G_MEM, a + 8, v.z); }
static V3 mad(V3 a, V3 b, float k) { V3 r = {a.x + b.x * k, a.y + b.y * k, a.z + b.z * k}; return r; }
static Stride *stride(uint32_t go) { for (int i = 0; i < nstrides; i++) if (strides[i].go == go) return &strides[i]; return 0; }
static void stride_on(uint32_t go)
{
    if (world_state() != strides_in) { nstrides = 0; strides_in = world_state(); }
    Stride *q = stride(go);
    if (!q) { if (nstrides == 16) return; q = &strides[nstrides++]; memset(q, 0, sizeof *q); q->go = go; q->fresh = 1; }
    q->steered = 1;
}
static uint32_t frames;                                              /* counted by pad_frame */
static uint32_t world_ref(void) { uint32_t eng = ENGINE(), p = eng ? rt_r32(G_MEM, eng + 0x38) : 0; return p ? rt_r32(G_MEM, p) : 0; }
static void stride_want(uint32_t go, V3 d, int walks) { Stride *q = stride(go); if (q) { q->want = d; q->walks = walks; q->want_ref = world_ref(); q->want_frame = frames; } }
static float len2(V3 v) { return sqrtf(v.x * v.x + v.z * v.z); }     /* along the ground */
static float dot2(V3 a, V3 b) { return a.x * b.x + a.z * b.z; }
/* where the plan has the character at `now` and how fast, in the world's frame, from the curve of the waypoint w */
static void plan_at(Ctx *c, uint32_t w, int last, double now, V3 *x, V3 *v)
{
    uint32_t node = rt_r32(G_MEM, w + 0x14); V3 a = r_v3(w + 0x28), m = r_v3(w + 8), b = r_v3(w + 0x40), none = {0, 0, 0};
    V3 p0 = world_of(c, node, a.x, a.y, a.z), p = world_of(c, node, m.x, m.y, m.z), p1 = world_of(c, node, b.x, b.y, b.z);
    double t0 = rd64(w + 0x20), t = rd64(w + 0x18), t1 = rd64(w + 0x38); float d = (float)(t1 - t0);
    *v = none;
    if (now >= t1 || d < 1e-4f) { *x = p1; if (!last && t1 - t > 1e-4) *v = mad(none, sub(p1, p), (float)(1 / (t1 - t))); return; }
    if (now <= t0) { *x = p0; return; }
    int in = t - t0 > 1e-4, out = t1 - t > 1e-4;
    V3 va = in ? mad(none, sub(p, p0), (float)(1 / (t - t0))) : none, vb = out ? mad(none, sub(p1, p), (float)(1 / (t1 - t))) : va; if (!in) va = vb;
    float s = (float)((now - t0) / d), s2 = s * s, s3 = s2 * s;          /* cubic Hermite: p0 at speed va to p1 at speed vb */
    V3 r = mad(none, p0, 2 * s3 - 3 * s2 + 1); r = mad(r, va, (s3 - 2 * s2 + s) * d); r = mad(r, p1, 3 * s2 - 2 * s3); *x = mad(r, vb, (s3 - s2) * d);
    r = mad(none, sub(p1, p0), (6 * s - 6 * s2) / d); r = mad(r, va, 3 * s2 - 4 * s + 1); *v = mad(r, vb, 3 * s2 - 2 * s);
}
/* The planner keeps a list of the places it has sent a character to, and the last of them is where the next job starts. */
static void plan_here(Ctx *c, const Stride *q)
{
    uint32_t a[2] = {rt_r32(G_MEM, q->go + 0x4c), 0}, mgr = rt_r32(G_MEM, 0x7a0640u), plan = mgr ? ext_thiscall(c, 0x57e5fbu, mgr, 2, a) : 0;   /* MCP::Manager: the plan of that character, if it has one */
    if (!plan || !rt_r32(G_MEM, plan + 0x10)) return;
    uint32_t e = rt_r32(G_MEM, rt_r32(G_MEM, plan + 0xc) + 4), n = rt_r32(G_MEM, e + 0x38); if (!n || n == rt_r32(G_MEM, 0x7a687cu)) return;
    V3 p = r_v3(e + 0x2c), d = sub(world_of(c, n, p.x, p.y, p.z), world_of(c, q->node, q->s.x, q->s.y, q->s.z));
    if (dot(d, d) < 1e-8f || dot(d, d) > 9) return;
    w_v3(e + 0x2c, q->s); rt_w32(G_MEM, e + 0x38, q->node); LOG("plan of %08x put right by %.2f m\n", q->go, sqrtf(dot(d, d)));
}
/* GoFollower::Update(float), this = ecx: 1 when it was played here */
static int follow(Ctx *c, uint32_t f, Stride *q)
{
    uint32_t clock = w32_callback(c, 0x51ed95u, 0, 0) & 0xff ? rt_r32(G_MEM, 0x7a0640u) : rt_r32(G_MEM, 0x7a05ccu) + 0x10;   /* the planner's clock here, the world's on a joiner */
    double now = rd64(clock), dt = now - rd64(f + 0x90); if (!(dt > 2e-4)) return 0;
    int n = (int)rt_r32(G_MEM, f + 0x54), j = 0; uint32_t w = 0; V3 x, v = {0, 0, 0};
    for (; j < n; j++) {                                              /* the waypoint being played (the engine drops the ones before it) */
        uint32_t k = (uint32_t)j, a[2]; w = ext_thiscall(c, 0x5fd2ccu, f + 0x44, 1, &k);
        if (j + 1 < n) { k++; a[0] = w; a[1] = ext_thiscall(c, 0x5fd2ccu, f + 0x44, 1, &k); w32_callback(c, 0x5fa9e8u, 2, a); } else w32_callback(c, 0x5fab95u, 1, &w);   /* its curve, as the engine lays it */
        if (j + 1 == n || rd64(w + 0x38) >= now) break;
    }
    int planned = n > 0 && (rt_r8(G_MEM, w) & 1), last = j + 1 >= n; uint32_t node = planned ? rt_r32(G_MEM, w + 0x14) : rt_r32(G_MEM, f + 0x64);
    if (!node || node == rt_r32(G_MEM, 0x7a687cu)) { if (!q->steered) q->go = 0; q->fresh = 1; return 0; }
    if (planned) {
        plan_at(c, w, last, now, &x, &v);
        uint32_t k = (uint32_t)n - 1, e = ext_thiscall(c, 0x5fd2ccu, f + 0x44, 1, &k); if (rt_r8(G_MEM, e) & 1) { q->goal = r_v3(e + 8); q->goal_node = rt_r32(G_MEM, e + 0x14); }
    } else if (q->goal_node && !q->fresh) x = world_of(c, q->goal_node, q->goal.x, q->goal.y, q->goal.z);
    else { V3 h = r_v3(f + 0x58); x = world_of(c, node, h.x, h.y, h.z); }
    V3 s, u; uint32_t at = rt_r32(G_MEM, f + 0x64);
    if (!q->fresh) { s = world_of(c, q->node, q->s.x, q->s.y, q->s.z); u = sub(world_of(c, q->node, q->s.x + q->u.x, q->s.y + q->u.y, q->s.z + q->u.z), s); }
    else if (at && at != rt_r32(G_MEM, 0x7a687cu)) { V3 h = r_v3(f + 0x58); s = world_of(c, at, h.x, h.y, h.z); u = n ? v : (V3){0, 0, 0}; }
    else { s = x; u = v; }
    double over = planned && last && q->steered ? now - rd64(w + 0x38) : 0;
    if (over > 0 && over < 0.06) { x = mad(x, u, (float)over); v = u; }   /* between an order and its plan, which comes a frame later: walk on */
    float pace = len2(v), ordered = planned ? rt_rf32(G_MEM, w + 0x4c) : 0, seen = rt_rf32(G_MEM, f + 0x88);   /* the speed the plan walks it at (the last stretch has none), and the one the engine measured */
    if (ordered > 0.5f) {                                             /* its own speed: around a new order the planner asks for anything from less than that to three times as much */
        uint32_t body = go_comp(q->go, "?GetBody@Go@@QAEPAVGoBody@@XZ"); float own_speed = body ? rt_rf32(G_MEM, body + 0x28) : 0;   /* GoBody: its average speed */
        q->pace = own_speed > 0.5f && (q->steered || ordered > own_speed) ? own_speed : ordered; q->paced = now;
    } else if (seen > 0.5f) { if (!(q->pace > 0) && seen < 10) q->pace = seen; q->paced = now; }
    if (q->pace > 0 && pace > q->pace * 1.2f) v = mad((V3){0, 0, 0}, v, q->pace * 1.2f / pace);
    V3 face = {0, 0, 0};                                              /* the way it faces, in the world's frame: its node may change under it */
    if (!q->fresh) face = sub(world_of(c, q->node, q->s.x + q->dir.x, q->s.y, q->s.z + q->dir.z), world_of(c, q->node, q->s.x, q->s.y, q->s.z));
    else {
        uint32_t pl = go_comp(q->go, "?GetPlacement@Go@@QAEPAVGoPlacement@@XZ"), qa = pl ? ext_thiscall(c, FX("?GetOrientation@GoPlacement@@QBEABUQuat@@XZ"), pl, 0, 0) : 0, hp = pl ? go_pos(c, q->go) : 0;
        if (qa && hp) {
            float qx = rt_rf32(G_MEM, qa), qy = rt_rf32(G_MEM, qa + 4), qz = rt_rf32(G_MEM, qa + 8), qw = rt_rf32(G_MEM, qa + 12); V3 h = r_v3(hp); uint32_t hn = rt_r32(G_MEM, hp + 12);
            face = sub(world_of(c, hn, h.x + 2 * (qx * qz + qw * qy), h.y, h.z + 1 - 2 * (qx * qx + qy * qy)), world_of(c, hn, h.x, h.y, h.z));
        }
    }
    const V3 none = {0, 0, 0}; V3 off = sub(x, s); float far = sqrtf(dot(off, off)), fl = len2(face); q->off = far;
    if (fl > 0.1f) face = mad(none, face, 1 / fl);
    if (q->hold) q->stood = 1; else if (!q->ended || q->steered) q->stood = 0;
    int own = q->steered && !q->fresh && q->want_frame == frames && q->want_ref == world_ref() && far < 3 && (!q->walks || (q->pace > 0 && now - q->paced < 0.5));
    q->ended = !planned || (last && now > rd64(w + 0x38)); if (q->fresh || (q->steered && q->walks)) q->hold = 0;
    q->fresh = 0; V3 way = none;                                      /* way: the one to face */
    if (own || q->hold) {
        V3 go = none; way = q->want;
        if (own && q->walks) {
            float ahead = -dot2(off, way), k = ahead > 1 ? 1 - 0.15f * fminf((ahead - 1) / 0.6f, 1) : ahead < 0 ? 1 + 0.1f * fminf(-ahead / 0.4f, 1) : 1, faces = fl > 0.1f ? dot2(face, way) : 1;
            if (far > 1.8f) k *= (3 - far) / 1.2f;                   /* in a turn the plan is an order behind, about a metre: that is no reason to wait for it */
            if (faces < 0.9f) k *= faces > 0 ? faces : 0;            /* it turns round on the spot rather than walk backwards */
            go = mad(none, way, q->pace * k);
        }
        u = mad(u, sub(go, u), 1 - expf((float)-dt / 0.045f)); u.y = 0; s = mad(s, u, (float)dt);
    } else {
        if (q->stood) { x = s; v = none; }                           /* the plan has run out somewhere near: it stays where it stopped */
        if (far > 0.25f && far < 3 && !q->stood) x = mad(s, off, 0.25f / far);      /* it catches up by walking faster, not by a leap */
        if ((far >= 3 && !q->stood) || dt > 0.25) { s = x; u = v; }                  /* put somewhere else, or a long frame */
        else for (int k = (int)ceil(dt / 0.006), i = k; i-- > 0;) {   /* a critically damped spring to the plan's place and speed */
            const float om = 16; float h = (float)(dt / k); V3 xi = mad(x, v, -h * (float)(i + 1));
            u = mad(mad(u, sub(xi, s), om * om * h), sub(v, u), 2 * om * h); s = mad(s, u, h);
        }
        float l = len2(u); if (l > 0.4f && (q->steered || far > 0.3f)) way = (V3){u.x / l, 0, u.z / l};
    }
    if (dot2(way, way) > 0.5f) {                                      /* it turns, 900 degrees a second at most, instead of flipping */
        float by = atan2f(face.x * way.z - face.z * way.x, dot2(face, way)), most = (float)dt * 16;
        if (fl <= 0.1f || fabsf(by) <= most) face = way;
        else { float t = by > 0 ? most : -most, ct = cosf(t), st = sinf(t); face = (V3){face.x * ct - face.z * st, 0, face.x * st + face.z * ct}; }
    }
    off = sub(x, s); int still = !own && !q->hold && (dot(off, off) < 1e-4f || q->stood) && dot(u, u) < 0.01f;
    /* onto the ground, and into the node whose ground that is */
    V3 o = world_of(c, node, 0, 0, 0), ex = sub(world_of(c, node, 1, 0, 0), o), ey = sub(world_of(c, node, 0, 1, 0), o), ez = sub(world_of(c, node, 0, 0, 1), o), d = sub(s, o);
    V3 here = {dot(d, ex), dot(d, ey), dot(d, ez)}, dir = {dot(face, ex), 0, dot(face, ez)};
    uint32_t esp = c->esp, sp = scratch(c, 16), ga[4] = {sp, 0x40000000u, 1, 0}; w_v3(sp, here); rt_w32(G_MEM, sp + 12, node);
    if (ext_thiscall(c, 0x663232u, ENGINE(), 4, ga) & 0xff) {
        q->node = rt_r32(G_MEM, sp + 12); q->s = r_v3(sp); s = world_of(c, q->node, q->s.x, q->s.y, q->s.z); d = sub(s, o); here.y = dot(d, ey);
    } else { q->node = node; q->s = here; }
    c->esp = esp;
    if (q->node != node) { o = world_of(c, q->node, 0, 0, 0); ex = sub(world_of(c, q->node, 1, 0, 0), o); ey = sub(world_of(c, q->node, 0, 1, 0), o); ez = sub(world_of(c, q->node, 0, 0, 1), o); }
    q->u = (V3){dot(u, ex), dot(u, ey), dot(u, ez)}; q->dir = (V3){dot(face, ex), 0, dot(face, ez)};
    if (!planned || (last && now > rd64(w + 0x38) && still)) {        /* arrived. What the engine does next starts from here, and from the way it faces */
        if (q->node == rt_r32(G_MEM, f + 0x64)) w_v3(f + 0x58, q->s);
        if (q->dir.x || q->dir.z) {                                   /* the follower's heading, and the facing it has and the one it turns to (each a quaternion and its node) */
            float t = atan2f(q->dir.x, q->dir.z) / 2; if (q->node == rt_r32(G_MEM, f + 0x64)) w_v3(f + 0x68, q->dir);
            for (int k = 0; k < 2; k++) { uint32_t a = f + (k ? 0x18 : 0x74); w_v3(a, (V3){0, sinf(t), 0}); rt_wf32(G_MEM, a + 12, cosf(t)); rt_w32(G_MEM, a + 16, q->node); }
        }
        if (planned && (dir.x || dir.z)) { w_v3(w + 8, here); w_v3(w + 0x28, mad(here, dir, -1)); w_v3(w + 0x40, here); wr64(w + 0x20, now - 1); wr64(w + 0x38, now); }
        if (still && !q->steered) q->go = 0;                          /* the engine's again */
        return 0;
    }
    uint8_t kept[0x50]; memcpy(kept, GP(w), sizeof kept);             /* the current curve becomes a straight one through this place, this way, now */
    double t0 = rd64(w + 0x20), t1 = rd64(w + 0x38), r = t1 > t0 ? (now - t0) / (t1 - t0) : 0.75; if (r < 0.05) r = 0.05; if (r > 0.95) r = 0.95;
    V3 p0 = mad(here, dir, -(float)r);
    w_v3(w + 0x28, p0); w_v3(w + 8, mad(p0, dir, 0.5f)); w_v3(w + 0x40, mad(p0, dir, 1)); wr64(w + 0x20, now - r); wr64(w + 0x38, now + 1 - r);
    if (ordered > 0.5f) rt_wf32(G_MEM, w + 0x4c, q->pace);
    uint32_t a = ARG(0); ext_thiscall(c, FOLLOWER_UPDATE, f, 1, &a);
    float legs = rt_rf32(G_MEM, f + 0x88);                            /* the speed its legs run at: measured from the plan, and right after an order that is anything from 0 to 12 */
    if (q->pace > 0 && (own ? q->walks : legs > q->pace * 1.35f)) rt_wf32(G_MEM, f + 0x88, q->pace);
    memcpy(GP(w + 8), kept + 8, 12); memcpy(GP(w + 0x20), kept + 0x20, 0x50 - 0x20);
    if (q->stood && last && now > t1 && (dir.x || dir.z)) {           /* stopped short of the plan's end, or past it: that is where it ends now, and where the next one starts */
        w_v3(w + 8, here); w_v3(w + 0x28, mad(here, dir, -1)); w_v3(w + 0x40, here);
    }
    uint32_t pl = rt_r32(G_MEM, q->go + 0x40), at2 = pl ? rt_r32(G_MEM, pl + 0x20) : 0;   /* the placement has it in the node it is in now: keep to that one */
    if (at2 && at2 != rt_r32(G_MEM, 0x7a687cu)) {
        V3 h = r_v3(pl + 0x14), hw = world_of(c, at2, h.x, h.y, h.z), e = sub(hw, s);
        if (dot(e, e) < 1) {
            if (at2 != q->node) {
                o = world_of(c, at2, 0, 0, 0); ex = sub(world_of(c, at2, 1, 0, 0), o); ey = sub(world_of(c, at2, 0, 1, 0), o); ez = sub(world_of(c, at2, 0, 0, 1), o);
                q->u = (V3){dot(u, ex), dot(u, ey), dot(u, ez)}; q->dir = (V3){dot(face, ex), 0, dot(face, ez)}; q->node = at2; d = sub(s, o); q->s = (V3){dot(d, ex), dot(d, ey), dot(d, ez)};
            }
            if (dot(e, e) < 1e-5f) q->s = h;
        }
    }
    c->esp += 4 + 4; return 1;
}
/* An order also puts the character where the planner had it, a little behind or ahead, for the one frame until the plan is
 * played: it is put back in its place before anything is drawn (asked after its own update and again at the camera's) */
void pad_hold(Ctx *c)
{
    if (nstrides && world_state() != strides_in) nstrides = 0;
    if (!nstrides || !ENGINE()) return;
    uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, top = c->top;
    for (int i = 0; i < nstrides; i++) {
        Stride *q = &strides[i]; uint32_t pl = rt_r32(G_MEM, q->go + 0x40), p = q->fresh || !pl ? 0 : go_pos(c, q->go); if (!p) continue;
        V3 h = sub(r_v3(p), q->s); if (rt_r32(G_MEM, p + 12) == q->node && dot(h, h) < 1e-6f) {
            float qx = rt_rf32(G_MEM, pl + 0x24), qy = rt_rf32(G_MEM, pl + 0x28), qz = rt_rf32(G_MEM, pl + 0x2c), qw = rt_rf32(G_MEM, pl + 0x30);
            if ((!q->dir.x && !q->dir.z) || q->dir.x * 2 * (qx * qz + qw * qy) + q->dir.z * (1 - 2 * (qx * qx + qy * qy)) > 0.9998f) continue;
        }
        V3 d = sub(world(c, p), world_of(c, q->node, q->s.x, q->s.y, q->s.z));
        if (dot(d, d) > 9) { q->fresh = 1; continue; }                /* really somewhere else now */
        uint32_t esp = c->esp, a = scratch(c, 32), g[3] = {a, a + 16, 0}; w_v3(a, q->s); rt_w32(G_MEM, a + 12, q->node);
        float t = atan2f(q->dir.x, q->dir.z) / 2; w_v3(a + 16, (V3){0, sinf(t), 0}); rt_wf32(G_MEM, a + 28, cosf(t));   /* the way it faces belongs to the node, too */
        if (!q->dir.x && !q->dir.z) g[1] = 0;
        ext_thiscall(c, 0x5379dau, pl, 3, g); c->esp = esp;           /* the placement's setter (place, facing, in any case) */
    }
    c->eax = eax; c->ecx = ecx; c->edx = edx; c->top = top;
}
int pad_follow(Ctx *c)
{
    static int inside; if (!nstrides || inside) return 0;
    if (world_state() != strides_in) { nstrides = 0; return 0; }
    uint32_t f = c->ecx; Stride *q = stride(rt_r32(G_MEM, f + 4)); if (!q || !ENGINE()) { pad_hold(c); return 0; }
    uint32_t eax = c->eax, edx = c->edx, top = c->top; inside = 1; int r = follow(c, f, q); inside = 0;
    if (!q->go) *q = strides[--nstrides];
    if (!r) { c->eax = eax; c->ecx = f; c->edx = edx; } c->top = top;
    return r;
}

/* ---------------------------------------------------------------- walking */
/* Where to send a character whose ground can't be looked at (the companions, and a leader standing on a spot that doesn't
 * test as walkable), tried in turn: straight ahead, 4.5 m; when it can't get there a nearer place, then ever further to
 * the sides */
static const struct { float metres, degrees; } legs[] = {{4.5f, 0}, {2.2f, 0}, {1.1f, 0}, {2.2f, 30}, {2.2f, -30}, {1.8f, 55}, {1.8f, -55}, {1.5f, 75}, {1.5f, -75}};
#define NLEGS ((int)(sizeof legs / sizeof *legs))
typedef struct { uint32_t go, leg; double at, blocked, looked; float ix, iy, near, slide, reach; int held_off, k, same; } Walker;   /* leg: the place it was sent to (guest SiegePos), the k-th of legs[] */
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
/* The first of the party looks at the ground ahead before it is sent anywhere, and is only sent where it can go in a
 * straight line. The game's path finder would walk it round a fence or a rock, for a second or more away from where the
 * stick points. */
static V3 swing(V3 d, float degrees) { float t = degrees * (float)M_PI / 180, ct = cosf(t), st = sinf(t); V3 r = {d.x * ct - d.z * st, 0, d.z * ct + d.x * st}; return r; }
static int walkable(Ctx *c, uint32_t sp, float radius)               /* AIQuery::IsAreaWalkable(lf_human_player, place, points round it, radius) */
{
    uint32_t a[4] = {2, sp, 6, fbits(radius)}, q = rt_r32(G_MEM, 0x7a08ecu);
    return q && (ext_thiscall(c, FX("?IsAreaWalkable@AIQuery@@QAE_NW4eLogicalNodeFlags@siege@@ABUSiegePos@@KM@Z"), q, 4, a) & 0xff);
}
static float way_free(Ctx *c, uint32_t go, V3 dir, float most)       /* how far it can walk that way, in metres */
{
    uint32_t hp = go_pos(c, go); if (!hp) return 0;
    uint32_t node = rt_r32(G_MEM, hp + 12), esp = c->esp, sp = scratch(c, 16); V3 h = r_v3(hp);
    V3 o = world_of(c, node, h.x, h.y, h.z), ex = sub(world_of(c, node, h.x + 1, h.y, h.z), o), ez = sub(world_of(c, node, h.x, h.y, h.z + 1), o);
    float lx = dot(dir, ex), lz = dot(dir, ez), got = 0, y = o.y;
    for (float d = 0.4f; ; d += 0.4f) {
        if (d > most) d = most;
        rt_wf32(G_MEM, sp, h.x + lx * d); rt_wf32(G_MEM, sp + 4, h.y); rt_wf32(G_MEM, sp + 8, h.z + lz * d); rt_w32(G_MEM, sp + 12, node);
        uint32_t a[4] = {sp, fbits(2.0f), 1, 0}; if (!(ext_thiscall(c, 0x663232u, ENGINE(), 4, a) & 0xff)) break;
        float up = world(c, sp).y; if (fabsf(up - y) > 0.6f || !walkable(c, sp, d < 0.6f ? 0.1f : 0.2f)) break;
        got = d; y = up; if (d >= most) break;
    }
    c->esp = esp; return got;
}
#define ROOM 1.2f
static float slide_way(Ctx *c, uint32_t go, V3 d, int side)          /* the smallest turn to that side with room to walk, in degrees; 0: none up to 75 */
{
    for (int k = 1; k <= 5; k++) {
        if (way_free(c, go, swing(d, 15.0f * (float)(k * side)), ROOM) < ROOM) continue;
        float lo = 15.0f * (float)(k - 1), hi = 15.0f * (float)k;
        for (int i = 0; i < 3; i++) { float m = (lo + hi) / 2; if (way_free(c, go, swing(d, m * (float)side), ROOM) < ROOM) lo = m; else hi = m; }
        return hi * (float)side;
    }
    return 0;
}
static float find_way(Ctx *c, uint32_t go, Walker *w, V3 d)          /* how far to send it, w->slide degrees off the wanted way; 0: nowhere */
{
    float ahead = way_free(c, go, d, 4.5f); if (ahead >= ROOM) { w->slide = 0; return ahead; }
    int side = w->slide < 0 ? -1 : 1; float a = slide_way(c, go, d, side), b = slide_way(c, go, d, -side);
    float keep = w->slide ? 30 : 0;                                   /* it stays on the side it took unless the other is much nearer */
    w->slide = !a ? b : !b ? a : fabsf(b) + keep < fabsf(a) ? b : a;
    if (w->slide) return way_free(c, go, swing(d, w->slide), 2.4f);
    return ahead >= 0.5f ? ahead : 0;                                 /* straight at a wall: up to it */
}
static Walker *walker(uint32_t go, int make)
{
    Walker *spare = 0;
    for (int i = 0; i < 16; i++) { if (walkers[i].go == go) return &walkers[i]; if (!walkers[i].go && !spare) spare = &walkers[i]; }
    if (!make || !spare) return 0;
    spare->go = go; spare->at = spare->blocked = spare->looked = 0; spare->slide = spare->reach = 0; spare->held_off = spare->k = spare->same = 0; if (!spare->leg) spare->leg = heap_alloc(w32_process_heap, 8, 16);
    return spare->leg ? spare : 0;
}
static void forget(void) { walking = 0; for (int i = 0; i < nstrides; i++) strides[i].steered = 0; for (int i = 0; i < 16; i++) walkers[i].go = 0; }
/* A stop order lets the plan run on to the end of the stretch being walked. The character stops where it is, and what it
 * is told next starts from there. (As a guest in someone else's game it goes to where the host has it.) */
static void halt(Ctx *c, uint32_t go, uint32_t mind, double now)
{
    Stride *q = stride(go);
    if (q && !q->fresh && q->want_frame + 2 >= frames && (w32_callback(c, 0x51ed95u, 0, 0) & 0xff)) { q->hold = 1; q->held = now; }
    ext_thiscall(c, FX("?RSStop@GoMind@@QAEXW4eActionOrigin@@@Z"), mind, 1, &en.human);
}
static void settle(Ctx *c, double now)                               /* the ones that stand while the rest of their plan runs out (a quarter of a second at most) */
{
    for (int i = 0; i < nstrides; i++) {
        Stride *q = &strides[i]; if (q->fresh || !(q->hold || (q->stood && !q->steered))) continue;
        plan_here(c, q); if (!q->hold) continue;
        uint32_t mind = is_alive(c, q->go) ? GO_MIND(q->go) : 0, job = mind ? front_job(c, mind) : 0;
        /* told something new meanwhile (the game turns an idle character to an enemy): once the plan is where it stands */
        int told = mind && is_busy(c, mind) && job != en.fidget;
        if (!mind || (told && (q->off < 0.15f || now - q->held > 0.6)) || now - q->held > 1 || (q->ended && now - q->held > 0.05)) q->hold = 0;
    }
}
static void stop(Ctx *c, const uint32_t *m, int n, double now)
{
    for (int i = 0; i < n; i++) {
        uint32_t mind = walker(m[i], 0) && is_alive(c, m[i]) ? GO_MIND(m[i]) : 0; if (!mind) continue;
        if (is_busy(c, mind) && front_job(c, mind) != en.move) continue;   /* an attack or another order given meanwhile plays on */
        halt(c, m[i], mind, now);
        LOG("stop %08x\n", m[i]);
    }
    forget();
}
static void walk(Ctx *c, const uint32_t *m, int n, double now)
{
    float x = pad_state.x, y = pad_state.y, l = sqrtf(x * x + y * y);
    if (l < 0.01f) { if (walking) stop(c, m, n, now); return; }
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
        float reach = 0; uint32_t here = go_pos(c, go); int look = !place && here && walkable(c, here, 0.02f);
        if (look) {
            V3 e = swing(d, w->slide); int clear = way_free(c, go, e, 0.4f) >= 0.4f; stride_want(go, w->reach > 0 ? e : d, w->reach > 0 && clear);
            int same_stick = x * w->ix + y * w->iy > 0.94f;           /* ten looks a second; at once when the stick turns 20 degrees, but not each frame */
            if (now - w->looked < (same_stick && clear ? 0.1 : 0.04)) continue;
            w->looked = now; w->k = w->same = 0; w->reach = reach = find_way(c, go, w, d); e = swing(d, w->slide); stride_want(go, reach > 0 ? e : d, reach > 0);
            if (reach <= 0) { if (w->at && front_job(c, mind) == en.move) { halt(c, go, mind, now); LOG("no way ahead for %08x\n", go); } w->at = 0; w->ix = x; w->iy = y; continue; }
            if (reach > 0 && w->at) {                                 /* is it going there already? */
                V3 way = sub(world(c, w->leg), world(c, go_pos(c, go))); float far = sqrtf(way.x * way.x + way.z * way.z);
                if (far > w->near && (way.x * e.x + way.z * e.z) / far > 0.9976f && (front_job(c, mind) == en.move || now - w->at < 0.15)) { w->ix = x; w->iy = y; continue; }
            }
        } else {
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
        }
        uint32_t esp = c->esp, tgt = scratch(c, 16); int ok = 0; float metres = 0;
        if (place && !w->k) {                                         /* a place beside or behind where the first one is going, so that they don't bunch up */
            float back = 1.5f * (float)((place + 1) / 2), side = place & 1 ? 1.0f : -1.0f; V3 h = world(c, go_pos(c, go));
            V3 v = {lead.x - d.x * back - d.z * side - h.x, 0, lead.z - d.z * back + d.x * side - h.z}; metres = sqrtf(v.x * v.x + v.z * v.z);
            if (metres > 0.3f && metres < 20) { ok = place_ahead(c, go, v, metres, tgt); w->near = fminf(2.2f, metres * 0.49f); }
        }
        if (look) { if (reach > 0) ok = place_ahead(c, go, swing(d, w->slide), reach, tgt); w->near = reach * 0.49f; metres = reach; }
        else for (; w->k < NLEGS && !ok; w->k += !ok) {
            float t = legs[w->k].degrees * (float)M_PI / 180, ct = cosf(t), st = sinf(t);
            V3 e = {d.x * ct - d.z * st, 0, d.z * ct + d.x * st}; ok = place_ahead(c, go, e, legs[w->k].metres, tgt); w->near = legs[w->k].metres * 0.49f; metres = legs[w->k].metres;
        }
        w->ix = x; w->iy = y; 
        if (!ok) { w->k = w->same = 0; w->at = 0; w->blocked = now + 0.4; LOG("no way ahead for %08x\n", go); }
        else {
            memcpy(GP(w->leg), GP(tgt), 16); w->at = now;
            uint32_t a[3] = {tgt, en.clear, en.human};
            ext_thiscall(c, FX("?RSMove@GoMind@@QAEXABUSiegePos@@W4eQPlace@@W4eActionOrigin@@@Z"), mind, 3, a);
            stride_on(go); if (look) stride_want(go, swing(d, w->slide), 1);
            LOG("move %08x (%.2f %.2f) %.1f m, slide %.0f try %d -> %.2f %.2f %.2f node %08x\n", go, x, y, metres, look ? w->slide : 0, w->k, rt_rf32(G_MEM, tgt), rt_rf32(G_MEM, tgt + 4), rt_rf32(G_MEM, tgt + 8), rt_r32(G_MEM, tgt + 12));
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
static int menu_open(Ctx *c)                                         /* 0: none; 1: one beside the running world; 2: one that may hold a list */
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
    const char *open = 0; int beside = 0;
    for (size_t i = 0; i < sizeof windows / sizeof *windows && !open; i++) {
        uint32_t n = gpstr(c, windows[i][1]);
        if (!(ext_thiscall(c, FX("?IsInterfaceVisible@UIShell@@QAE_NABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@@Z"), shell, 1, &n) & 0xff)) continue;
        uint32_t a[2] = {gstr_perm(windows[i][0]), gstr_perm(windows[i][1])}, w = ext_thiscall(c, 0x6e06d3u, shell, 2, a);   /* UIShell::FindUIWindow */
        if (w && (ext_thiscall(c, FX("?GetVisible@UIWindow@@QBE_NXZ"), w, 0, 0) & 0xff)) { open = windows[i][1]; beside = i < 6; }
    }
    static const char *was; if (was != open) { was = open; LOG("window open: %s\n", open ? open : "(none)"); }
    return open ? beside ? 1 : 2 : 0;
}

/* DS_PADLOG=2: every frame of the first one's walk: seconds, metres since the last frame, the way it moved and the way it
 * faces (degrees, against the camera), its job, and how far the camera's target and the camera itself moved */
static void walk_trace(Ctx *c, uint32_t go, double now)
{
    static int on = -1; if (on < 0) { const char *e = getenv("DS_PADLOG"); on = e && atoi(e) >= 2; } if (!on) return;
    static uint32_t prev; static double last; static int have; if (!prev) prev = heap_alloc(w32_process_heap, 8, 48);
    uint32_t p = go_pos(c, go), pl = go_comp(go, "?GetPlacement@Go@@QAEPAVGoPlacement@@XZ"); V3 f; if (!p || !pl || !camera_forward(c, &f)) return;
    uint32_t cam = ext_thiscall(c, FX("?GetCamera@SiegeEngine@siege@@QBEABVSiegeCamera@2@XZ"), ENGINE(), 0, 0);
    uint32_t cp = ext_thiscall(c, FX("?GetCameraSiegePos@SiegeCamera@siege@@QBEABUSiegePos@@XZ"), cam, 0, 0), tp = ext_thiscall(c, FX("?GetTargetSiegePos@SiegeCamera@siege@@QBEABUSiegePos@@XZ"), cam, 0, 0);
    uint32_t q = ext_thiscall(c, FX("?GetOrientation@GoPlacement@@QBEABUQuat@@XZ"), pl, 0, 0);
    float qx = rt_rf32(G_MEM, q), qy = rt_rf32(G_MEM, q + 4), qz = rt_rf32(G_MEM, q + 8), qw = rt_rf32(G_MEM, q + 12), px = rt_rf32(G_MEM, p), py = rt_rf32(G_MEM, p + 4), pz = rt_rf32(G_MEM, p + 8);
    uint32_t node = rt_r32(G_MEM, p + 12);
    V3 h = world(c, p), t = sub(world_of(c, node, px + 2 * (qx * qz + qw * qy), py, pz + 1 - 2 * (qx * qx + qy * qy)), h), r = {-f.z, 0, f.x};
    if (have) {
        V3 d = sub(h, world(c, prev)), ct = sub(world(c, tp), world(c, prev + 16)), cc = sub(world(c, cp), world(c, prev + 32));
        fprintf(stderr, "trace %.4f %.4f %.4f %.1f %.1f %u %.4f %.4f %.2f %.2f\n", now, now - last, sqrtf(d.x * d.x + d.z * d.z), atan2f(dot(d, r), dot(d, f)) * 57.29578f,
                atan2f(dot(t, r), dot(t, f)) * 57.29578f, front_job(c, GO_MIND(go)), sqrtf(dot(ct, ct)), sqrtf(dot(cc, cc)), pad_state.x, pad_state.y);
    }
    memcpy(GP(prev), GP(p), 16); memcpy(GP(prev + 16), GP(tp), 16); memcpy(GP(prev + 32), GP(cp), 16); last = now; have = 1;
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
        pad_state.lists = menu == 2;
        if (n && !menu && !paused) walk(c, m, n, now);
        else if (walking && n) stop(c, m, n, now);
        else forget();
        for (int i = nstrides; i-- > 0;) { int k = 0; while (k < n && m[k] != strides[i].go) k++; if (k == n) strides[i] = strides[--nstrides]; }   /* left the party: its Go may be gone */
        if (n) settle(c, now);
        if (logging() && n) {                                         /* what the first of them is doing, when it changes */
            static uint32_t job, busy; uint32_t mind = GO_MIND(m[0]), j = front_job(c, mind), b = (uint32_t)is_busy(c, mind);
            if (j != job || b != busy) { job = j; busy = b; LOG("job %u%s\n", j, b ? ", busy" : ""); }
        }
        if (logging() && n) walk_trace(c, m[0], now);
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
    frames++;
    if (!pad_state.connected) { if (walking) forget(); for (int i = 0; i < nstrides; i++) strides[i].hold = 0; return; }
    uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, top = c->top;   /* the caller's registers: `this` is in ecx */
    double t0 = logging() ? now_s() : 0;
    frame(c); c->eax = eax; c->ecx = ecx; c->edx = edx; c->top = top;
    if (logging()) {                                                  /* what it costs a frame */
        static double sum, worst; static int n; double t = now_s() - t0; sum += t; if (t > worst) worst = t;
        if (++n == 600) { LOG("cost: %.3f ms a frame on average, %.2f ms at most\n", sum / n * 1000, worst * 1000); sum = worst = 0; n = 0; }
    }
}
