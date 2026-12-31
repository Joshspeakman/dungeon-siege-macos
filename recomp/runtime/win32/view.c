/* Two more places for the camera while a controller is played: over the hero's shoulder and at the hero's eyes. The right
 * stick's click goes round them (play.c); the right stick looks about.
 *
 * The game's own camera (UICamera, CameraAgent, the averages of camera.c) goes on running underneath and knows nothing of
 * them. Its last step before a frame is drawn is a virtual call (0x648dbf, vtable slot 0x7244b0); right after that the
 * camera (SiegeCamera, [SiegeEngine+0x3c]) is given our place with the engine's own setter, and as soon as the
 * frame is drawn, before anything else asks it, the game's place again. So going back to the game's view is a glide to a camera that is
 * already there, and it is turned along meanwhile (hooks.c camera_turn turns both).
 *
 * The place is worked out from where the hero stands now, after this frame's step: the hero stays put on the screen and the
 * world moves. A wall between the two brings the camera in front of it (the engine's own test of a line against the
 * terrain, 0x663d72). At the hero's eyes the hero is not drawn: the "force no render" flag, set only while a frame is
 * drawn, so nothing else, a save least of all, ever sees it.
 *
 * When more than one plays (play.c) there is one picture for all: the game's own direction, looking at the middle between
 * the characters, from as far away as it takes to have them all in it.
 *
 * With no controller connected none of this runs. */
#include "view.h"

void play_draw(Ctx *c), play_drawn(Ctx *c);                          /* play.c */
int play_heroes(uint32_t *go);                                       /* play.c: the characters the players have, the first one's first */
#define BEFORE_DRAW 0x648dbfu
#define BEFORE_DRAW_AT 0x7244b0u
#define SET_CAMERA 0x6617a2u                                         /* SiegeCamera: (place, target), both SiegePos */
#define BLOCKED 0x663d72u                                            /* SiegeEngine: does the terrain cross the line from a to b? */
#define NO_NODE() rt_r32(G_MEM, 0x7a687cu)
#define GLIDE 0.45

int vm_committed(uint32_t addr, uint32_t size);                      /* vm.c */
extern uint32_t pad_hero;                                            /* pad.c: the one being played, as of this frame; 0: nobody */
typedef struct { float x, y, z; uint32_t node; } Place;              /* a SiegePos */
typedef struct { V3 at, dir; float far; } Shot;                      /* a camera: its place, where it looks (in the world's frame) and how far away that is. What stands between the two the game fades out */
static const struct { float back, side, rise, pitch, low, high; } views[VIEWS] = {
    {0}, {4.0f, 0.70f, 0.28f, -0.18f, -1.05f, 0.75f}, {0, 0, 0, -0.06f, -1.25f, 1.25f}};   /* metres behind, beside and above the eyes; radians up */

static int view, was_on, glide_due;                                  /* the chosen one; it was drawn last frame; a glide is to start */
static uint32_t hero, hero_node; static V3 heading;                  /* whom it follows, and its direction, in that node's space */
static float pitch, eyes, step, out, turned;                         /* step: how far its smoothed height is above the ground it stands on; out: how much of its distance the walls leave it */
static Place foot;                                                   /* where the hero stood last frame */
static double glide_at, last_t; static float from_far, drawn_far; static Place from[3];   /* a glide's start: camera, a point 1 m ahead of it, and the hero then */
static Place drawn[2];                                               /* the camera of the last frame that was drawn, and a point 1 m ahead */
static Place kept[2]; static uint32_t kept_cam, hidden, clickable;              /* the game's own place, to be put back; the hero (its goid) that isn't drawn, nor in the pointer's way, and its flag for that */

static V3 of(Ctx *c, const Place *p) { return world_of(c, p->node, p->x, p->y, p->z); }
static uint32_t ref_node(void) { uint32_t eng = ENGINE(), p = eng ? rt_r32(G_MEM, eng + 0x38) : 0, n = p ? rt_r32(G_MEM, p) : 0; return n == NO_NODE() ? 0 : n; }
static Place place(V3 v, uint32_t node) { return (Place){v.x, v.y, v.z, node}; }
static V3 unit(V3 v) { float l = sqrtf(dot(v, v)); return l > 1e-5f ? mad((V3){0, 0, 0}, v, 1 / l) : (V3){0, 0, 1}; }
static V3 mix(V3 a, V3 b, float k) { return mad(a, sub(b, a), k); }
static V3 turn_in(Ctx *c, uint32_t node, V3 d)                      /* a direction of the world's frame in the node's space */
{
    V3 o = world_of(c, node, 0, 0, 0), ex = sub(world_of(c, node, 1, 0, 0), o), ey = sub(world_of(c, node, 0, 1, 0), o), ez = sub(world_of(c, node, 0, 0, 1), o);
    return (V3){dot(d, ex), dot(d, ey), dot(d, ez)};
}
static V3 turn_out(Ctx *c, uint32_t node, V3 d) { return sub(world_of(c, node, d.x, d.y, d.z), world_of(c, node, 0, 0, 0)); }

static int shared; static uint32_t mates[PLAYERS]; static int nmates; static Place middle; static float apart;   /* more than one plays: they, the middle between them and how far away the camera is */
int view_on(void) { return view && was_on && !shared; }
int view_shared(void) { return shared && was_on; }
int view_camera(Ctx *c, V3 *at, V3 *dir)
{
    if (!was_on || !drawn[0].node || drawn[0].node == NO_NODE()) return 0;
    *at = of(c, &drawn[0]); *dir = unit(sub(of(c, &drawn[1]), *at)); return 1;
}
int view_heading(Ctx *c, V3 *fwd)
{
    if (!view_on() || !hero_node) return 0;
    V3 f = turn_out(c, hero_node, heading); f.y = 0; if (len2(f) < 1e-4f) return 0;
    *fwd = unit(f); return 1;
}
void view_turned(float radians) { if (view_on()) turned += radians; }
int view_next(void)
{
    view = (view + 1) % VIEWS; if (view) pitch = views[view].pitch;
    glide_due = 1; LOG("view %d\n", view); return view;
}

/* how much of the way from a to b the terrain leaves free, 0..1. The engine stops at the first piece of terrain it finds in
 * the way, not always the nearest, so the rest is asked again until nothing is. */
static float reach(Ctx *c, V3 a, V3 b)
{
    uint32_t ref = ref_node(), eng = ENGINE(); if (!ref) return 1;
    uint32_t esp = c->esp, p = scratch(c, 32); float k = 1; w_v3(p, a); rt_w32(G_MEM, p + 12, ref); rt_w32(G_MEM, p + 28, ref);
    for (int i = 0; i < 6 && k > 0.02f; i++) {
        w_v3(p + 16, mad(a, sub(b, a), k)); uint32_t arg[2] = {p, p + 16}, at = c->esp;
        if (!(ext_thiscall(c, BLOCKED, eng, 2, arg) & 0xff)) break;
        float t = rt_rf32(G_MEM, at - 24);                            /* its local at [ebp-8]: how far along the line it was hit */
        if (!(t >= 0 && t < 1)) { k = 0; break; }
        k *= t;
    }
    c->esp = esp; return k;
}
static float eye_height(Ctx *c, uint32_t aspect)                     /* of the head bone above the ground */
{
    uint32_t nema = aspect ? rt_r32(G_MEM, aspect + 0x38) : 0; float h = 0;
    if (nema) {
        static uint32_t name; if (!name) { name = heap_alloc(w32_process_heap, 8, 16); strcpy((char *)GP(name), "bip01_head"); }
        uint32_t esp = c->esp, o = scratch(c, 32), a[2] = {name, o}; rt_w32(G_MEM, o, 0xffffffffu);
        if ((ext_thiscall(c, FX("?GetBoneIndex@Aspect@nema@@QBE_NPBDAAH@Z"), nema, 2, a) & 0xff) && (int)rt_r32(G_MEM, o) >= 0) {
            uint32_t b[2] = {rt_r32(G_MEM, o), o + 16}; ext_thiscall(c, FX("?GetIndexedBonePosition@Aspect@nema@@QBE_NHAAUvector_3@@@Z"), nema, 2, b);
            LOG("head bone at %.2f %.2f %.2f\n", rt_rf32(G_MEM, o + 16), rt_rf32(G_MEM, o + 20), rt_rf32(G_MEM, o + 24)); h = rt_rf32(G_MEM, o + 20);
        }
        c->esp = esp;
    }
    return h > 0.5f && h < 3.5f ? h : 1.6f;
}
static Shot own_shot(Ctx *c, V3 stands, double dt)
{
    const V3 none = {0, 0, 0}, up = {0, 1, 0}; V3 f = unit(turn_out(c, hero_node, heading)), r = {-f.z, 0, f.x}, look = mad(mad(none, f, cosf(pitch)), up, sinf(pitch)), eye = mad(stands, up, eyes);
    float size = eyes / 1.65f, side = views[view].side * size, back = views[view].back * size;
    if (!(back > 0)) { out = 0; return (Shot){eye, look, 0.3f}; }
    const float room = 0.3f;                                         /* kept free beyond the camera: what it draws begins a little ahead of it, and is wider than it */
    V3 a = mad(eye, up, views[view].rise * size); float k = reach(c, a, mad(a, r, side + room)) * (side + room) - room;
    a = mad(a, r, k > 0 ? k : 0);
    k = (reach(c, a, mad(a, look, -(back + room))) * (back + room) - room) / back; if (k < 0.05f) k = 0.05f;
    if (k < out) out = k; else out += (k - out) * (float)(1 - exp(-dt / 0.25));   /* in at once, out again slowly */
    return (Shot){mad(a, look, -back * out), look, fmaxf(back * out, 0.3f)};
}
/* Everybody in one picture, from no nearer than the player has zoomed. */
#define FARTHEST 30.0f
static float fits(const V3 *p, int n, V3 m, V3 f, float tx, float ty, float need)   /* how far back that way they are all in the picture */
{
    float g = len2(f); V3 r = {-f.z / g, 0, f.x / g}, u = {r.y * f.z - r.z * f.y, r.z * f.x - r.x * f.z, r.x * f.y - r.y * f.x};
    for (int i = 0; i < n; i++) { V3 d = sub(p[i], m); need = fmaxf(need, fmaxf(fabsf(dot(d, r)) / (tx * 0.78f), fabsf(dot(d, u)) / (ty * 0.66f)) - dot(d, f)); }
    return need;
}
static V3 tipped(V3 f, float by)                                     /* the same way, by that much steeper */
{
    float g = len2(f), a = atan2f(f.y, g) - by; if (a < -1.45f) a = -1.45f;
    return (V3){f.x / g * cosf(a), sinf(a), f.z / g * cosf(a)};
}
static Shot shared_shot(Ctx *c, uint32_t cam, Shot game, double dt, int first)
{
    const V3 none = {0, 0, 0}; V3 p[PLAYERS], lo = {1e9f, 1e9f, 1e9f}, hi = {-1e9f, -1e9f, -1e9f}, f = game.dir; int n = 0; float g = len2(f); if (g < 1e-3f) return game;
    for (int i = 0; i < nmates; i++) {
        uint32_t at = go_pos(c, mates[i]); if (!at || rt_r32(G_MEM, at + 12) == NO_NODE()) continue;
        V3 q = world(c, at); q.y += 1; p[n++] = q;
        lo.x = fminf(lo.x, q.x); lo.y = fminf(lo.y, q.y); lo.z = fminf(lo.z, q.z); hi.x = fmaxf(hi.x, q.x); hi.y = fmaxf(hi.y, q.y); hi.z = fmaxf(hi.z, q.z);
    }
    if (!n) return game;
    V3 m = mad(none, (V3){lo.x + hi.x, lo.y + hi.y, lo.z + hi.z}, 0.5f), was = first ? m : of(c, &middle); float k = (float)(1 - exp(-dt / 0.13));
    if (len2(sub(m, was)) > 25) was = m;                             /* put somewhere else */
    m = mix(was, m, k); middle = place(m, ref_node());
    float w = (float)ext_thiscall(c, 0x661d74u, cam, 0, 0), h = (float)ext_thiscall(c, 0x661d9bu, cam, 0, 0), tx = tanf(rt_rf32(G_MEM, cam + 0x124) / 2), ty = w > 0 ? tx * h / w : tx, need, most = fmaxf(FARTHEST, game.far);
    /* rock between the camera and them: it looks down more steeply, as much as it takes */
    static float lean; float best = 0, free = -1; V3 top = m; top.y = hi.y + 1;
    for (int i = 0; i < 6; i++) {
        V3 t = tipped(f, 0.16f * (float)i); float d = fminf(fits(p, n, m, t, tx, ty, game.far), most), k = reach(c, top, mad(m, t, -(d + 0.6f)));
        if (k > free + 0.02f) { free = k; best = 0.16f * (float)i; }
        if (k > 0.99f) break;
    }
    if (first) lean = 0; lean += (best - lean) * (float)(1 - exp(-dt / (best > lean ? 0.2 : 0.8))); f = tipped(f, lean);
    need = fminf(fits(p, n, m, f, tx, ty, game.far), most); if (first) apart = need;
    apart += (need - apart) * (float)(1 - exp(-dt / (need > apart ? 0.18 : 0.6)));   /* back in good time, closer again slowly */
    return (Shot){mad(m, f, -apart), f, apart};
}
static void set_camera(Ctx *c, uint32_t cam, const Place at[2])
{
    uint32_t esp = c->esp, p = scratch(c, 32), a[2] = {p, p + 16}; memcpy(GP(p), at, 32); ext_thiscall(c, SET_CAMERA, cam, 2, a); c->esp = esp;
}
/* A piece of ground (SiegeNode) is drawn, with everybody who stands on it, when the sphere round the ground itself (centre
 * +0xcc, radius +0xd8) is in the picture. Seen from above that is the same thing; from between them, an enemy an arm's length
 * away stands on ground below the picture. So for the time a frame is drawn the spheres reach as high as those who stand there. */
#define TALL 4.0f
static struct { uint32_t at; float was; } grown[2048]; static int ngrown;
static void grow(Ctx *c)
{
    uint32_t eng = ENGINE(), id = rt_r32(G_MEM, eng + 0xc0), fr = ext_thiscall(c, 0x66570du, eng, 1, &id), end = fr ? rt_r32(G_MEM, fr + 0x6c) : 0; ngrown = 0;   /* the part of the world that is loaded, and its list of ground */
    if (end) for (uint32_t l = rt_r32(G_MEM, end); l != end && ngrown < 2048; l = rt_r32(G_MEM, l)) {
        uint32_t at = rt_r32(G_MEM, l + 8) + 0xd8; grown[ngrown].at = at; grown[ngrown++].was = rt_rf32(G_MEM, at); rt_wf32(G_MEM, at, rt_rf32(G_MEM, at) + TALL);
    }
}
static void shrink(void)                                             /* (a game may have been loaded since: then that ground is gone, and maybe the memory it was in) */
{
    uint32_t page = 1; int there = 0;
    for (int i = 0; i < ngrown; i++) {
        uint32_t at = grown[i].at; if (at >> 12 != page) { page = at >> 12; there = vm_committed(at, 4); }
        if (there && rt_rf32(G_MEM, at) == grown[i].was + TALL) rt_wf32(G_MEM, at, grown[i].was);
    }
    ngrown = 0;
}
static void shoot(Ctx *c)
{
    uint32_t eng = ENGINE(), cam = eng ? rt_r32(G_MEM, eng + 0x3c) : 0, ref = ref_node(); double now = now_s(), dt = now - last_t; last_t = now;
    if (!pad_state.connected) view = VIEW_CLASSIC;
    nmates = pad_state.connected && pad_state.in_game && pad_hero ? play_heroes(mates) : 0; int all = nmates > 1; if (all != shared) { glide_due = 1; LOG("%s\n", all ? "one picture for everybody" : "the picture is the first player's again"); }
    int begins = all && !shared; shared = all; const int view_now = shared ? VIEW_CLASSIC : view;
    uint32_t hp = pad_state.connected && pad_state.in_game && pad_hero ? go_pos(c, pad_hero) : 0;
    if (!hp || !cam || !ref || rt_r32(G_MEM, hp + 12) == NO_NODE()) { was_on = glide_due = 0; glide_at = 0; return; }
    if (!view_now && !shared && !glide_due && !(now - glide_at < GLIDE)) { was_on = 0; return; }
    if (!(dt > 0) || dt > 0.25) dt = 0.016;
    memcpy(kept, GP(cam + 0x128), 32); V3 g = of(c, &kept[0]), g1 = sub(of(c, &kept[1]), g); Shot game = {g, unit(g1), sqrtf(dot(g1, g1))};
    Place now_foot; memcpy(&now_foot, GP(hp), 16); V3 h = of(c, &now_foot), f; int first = !was_on;
    if (first) {                                                     /* from the game's view, looking the way it looks */
        drawn[0] = place(g, ref); drawn[1] = place(mad(g, game.dir, 1), ref); drawn_far = game.far; f = game.dir; hero = 0; turned = 0;
    } else { f = shared || !view_now ? game.dir : turn_out(c, hero_node, heading); if (hero && hero != pad_hero && !shared) glide_due = 1; }
    if (hero != pad_hero) { hero = pad_hero; eyes = eye_height(c, go_comp(hero, "?GetAspect@Go@@QAEPAVGoAspect@@XZ")); step = 0; out = 1; foot = now_foot; }
    if (glide_due) { glide_due = 0; glide_at = now; from_far = drawn_far; memcpy(from, drawn, sizeof drawn); from[2] = now_foot; }
    V3 was = of(c, &foot); float up = was.y - h.y; step = fabsf(up) < 1.5f && len2(sub(was, h)) < 3 ? (step + up) * (float)exp(-dt / 0.09) : 0;   /* stairs and steps: it rises and sinks smoothly */
    foot = now_foot; h.y += step;
    f.y = 0; f = unit(f); float ct = cosf(turned), st = sinf(turned); f = (V3){f.x * ct - f.z * st, 0, f.x * st + f.z * ct}; turned = 0;
    hero_node = now_foot.node; heading = turn_in(c, hero_node, f);
    static float tilt; tilt += (pad_state.look - tilt) * (float)(1 - exp(-dt / 0.03)); pitch += tilt * 1.7f * (float)dt;
    if (view_now) pitch = fmaxf(views[view].low, fminf(views[view].high, pitch));
    Shot s = shared ? shared_shot(c, cam, game, dt, begins || first) : view_now ? own_shot(c, h, dt) : game; double t = (now - glide_at) / GLIDE;
    if (t < 1) {
        float k = (float)(t * t * (3 - 2 * t)); V3 moved = sub(h, of(c, &from[2])), a = of(c, &from[0]), d = sub(of(c, &from[1]), a);
        s = (Shot){mix(mad(a, moved, 1), s.at, k), unit(mix(d, s.dir, k)), from_far + (s.far - from_far) * k};
    }
    drawn[0] = place(s.at, ref); drawn[1] = place(mad(s.at, s.dir, 1), ref); drawn_far = s.far;
    Place at[2] = {drawn[0], place(mad(s.at, s.dir, s.far), ref)}; set_camera(c, cam, at); if (shared) ngrown = 0; else grow(c); kept_cam = cam; was_on = 1;
    V3 near = sub(s.at, mad(h, (V3){0, 1, 0}, eyes)); uint32_t as = go_comp(hero, "?GetAspect@Go@@QAEPAVGoAspect@@XZ");
    if (as && dot(near, near) < 0.5f * eyes * 0.5f * eyes && !(rt_r32(G_MEM, as + 0x30) & 0x10)) { uint32_t is = rt_r32(G_MEM, as + 0x30); clickable = is & 0x200; rt_w32(G_MEM, as + 0x30, (is | 0x10) & ~0x200u); hidden = rt_r32(G_MEM, hero + 0x4c); }
    if (logging()) {
        static double said; static int n; static float most; n++; { V3 a = game.dir; a.y = 0; a = unit(a); float o = fabsf(atan2f(f.x * a.z - f.z * a.x, dot2(f, a))) * 57.29578f; if (o > most) most = o; }
        if (now - said > 1) {
            uint32_t r = rt_r32(G_MEM, eng + 0x44);
            LOG("view %d%s: at %.2f %.2f %.2f, looks %.2f %.2f %.2f, out %.2f, eyes %.2f, near %.2f far %.1f, field %.2f rad, off the game's way by at most %.1f degrees, %d pieces of ground, %d frames\n", view, shared ? " shared" : "", s.at.x, s.at.y, s.at.z, s.dir.x, s.dir.y, s.dir.z, out, eyes,
                rt_rf32(G_MEM, r + 0xe8c), (float)ext_thiscall_f(c, 0x652f96u, r, 0, 0), rt_rf32(G_MEM, cam + 0x124), most, ngrown, n); said = now; n = 0; most = 0;
        }
    }
}
static Ctx *shot_by;                                                 /* the thread that changed something for the frame it draws */
static void before_draw(Ctx *c)                                      /* the last thing before a frame is drawn (thiscall, a float) */
{
    uint32_t self = c->ecx, a = ARG(0); ext_thiscall(c, BEFORE_DRAW, self, 1, &a);
    uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, top = c->top; view_drawn(c); shot_by = c; shoot(c); play_draw(c); c->eax = eax; c->ecx = ecx; c->edx = edx; c->top = top;
    c->esp += 8;
}
/* The frame is drawn: everything that was only for the picture is put back, the camera, the hero, the marks and the ground,
 * before the game does anything else. It saves the camera and the hero as they are when a save is clicked. */
void view_drawn(Ctx *c)
{
    if (c != shot_by) return;                                        /* (nothing to put back; or another thread) */
    shot_by = 0;
    uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, top = c->top;
    play_drawn(c);
    if (hidden) { uint32_t go = ext_thiscall(c, FX("?GetGo@Goid_@@ABEPAVGo@@XZ"), hidden, 0, 0), as = go ? rt_r32(G_MEM, go + 4) : 0; if (as) rt_w32(G_MEM, as + 0x30, (rt_r32(G_MEM, as + 0x30) & ~0x10u) | clickable); hidden = 0; }
    if (kept_cam) {
        shrink(); uint32_t eng = ENGINE();
        if (eng && rt_r32(G_MEM, eng + 0x3c) == kept_cam) set_camera(c, kept_cam, kept);
        kept_cam = 0;
    }
    c->eax = eax; c->ecx = ecx; c->edx = edx; c->top = top;
}
void view_frame(Ctx *c)
{
    view_drawn(c);                                                    /* (a frame that was drawn and never shown) */
    if (rt_r32(G_MEM, BEFORE_DRAW_AT) == BEFORE_DRAW) rt_w32(G_MEM, BEFORE_DRAW_AT, w32_thunk_register("view!before a frame", before_draw));
}
