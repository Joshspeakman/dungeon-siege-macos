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
 * Two players get a half of the screen each when they walk apart, or when one of them takes one of the closer views, and one
 * picture again when they are back together. Each has a camera of their own then (Cam), with its own direction, distance and
 * view. The halves begin as the two halves of the one picture and glide apart, and come together the same way. The first
 * half is the frame the game draws anyway, its camera told that the picture is half as wide. The second is drawn right
 * after the world and before the interface (the virtual call on SiegeEngine+0x8c), with the piece of the world that is
 * loaded round that character (every member of the party has one, SiegeEngine+0xc8) as the one that counts.
 *
 * With no controller connected none of this runs. */
#include "view.h"

void play_draw(Ctx *c), play_drawn(Ctx *c), play_pointer(Ctx *c, int when);                          /* play.c */
int play_who(uint32_t go); uint32_t play_go(int k);
float camera_speed;                                                  /* hooks.c: the rotate keys', radians a second, with the game's option to turn the other way in its sign */
int play_heroes(uint32_t *go);                                       /* play.c: the characters the players have, the first one's first */
#define BEFORE_DRAW 0x648dbfu
#define BEFORE_DRAW_AT 0x7244b0u
#define SET_CAMERA 0x6617a2u                                         /* SiegeCamera: (place, target), both SiegePos */
#define NO_NODE() rt_r32(G_MEM, 0x7a687cu)
#define GLIDE 0.45

int vm_committed(uint32_t addr, uint32_t size);                      /* vm.c */
extern uint32_t pad_hero;                                            /* pad.c: the one being played, as of this frame; 0: nobody */
typedef struct { float x, y, z; uint32_t node; } Place;              /* a SiegePos */
typedef struct { V3 at, dir; float far; } Shot;                      /* a camera: its place, where it looks (in the world's frame) and how far away that is. What stands between the two the game fades out */
static const struct { float back, side, rise, pitch, low, high; } views[VIEWS] = {
    {0}, {4.0f, 0.70f, 0.28f, -0.18f, -1.05f, 0.75f}, {0, 0, 0, -0.06f, -1.25f, 1.25f}};   /* metres behind, beside and above the eyes; radians up */

#define PULL_IN -0.75f                                               /* 1.9 m behind the hero; */
#define PULL_OUT 1.1f                                                /* 12 m */
typedef struct {                                                     /* a player's camera */
    int view, on, glide_due;                                         /* the chosen one; it was drawn last frame; a glide is to start */
    uint32_t hero, hero_node; V3 heading;                            /* whom it follows, and its direction, in that node's space */
    float pitch, eyes, step, out, turned, tilt;                      /* step: how far its smoothed height is above the ground it stands on; out: how much of its distance the walls leave it */
    float pull, pulled;                                              /* over the shoulder: how far the player has moved it, as a power of e, and how fast they do */
    float far, lean, in, wide;                                         /* in half a screen: the player's own distance in the game's view, how much more steeply it looks down for rock in the way and how much of the distance that leaves, and how wide it sees (1: as the whole screen) */
    Place foot;                                                      /* where the hero stood last frame */
    double glide_at; float from_far, drawn_far; Place from[3];       /* a glide's start: camera, a point 1 m ahead of it, and the hero then */
    Place drawn[2]; float tx, ty;                                    /* the camera of the last frame that was drawn, and a point 1 m ahead; the tangents of half its angles */
} Cam;
static Cam cams[PLAYERS], *V = cams;                                 /* V: the one of the player who is seen to (view_for) */
static double last_t;
static Place kept[2]; static uint32_t kept_cam, hidden, clickable;   /* the game's own place, to be put back; the hero (its goid) that isn't drawn, nor in the pointer's way, and its flag for that */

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
static struct { int wanted, right; float blend; double at; } halves; /* two halves: they are to be there; the first player has the right one; 0 one picture .. 1 apart; when that changed */
static int shared_was;
#define SPLIT() (halves.blend > 0)
#define SMOOTH(b) ((b) * (b) * (3 - 2 * (b)))
static int halves_who(int i) { int k = play_who(mates[i]); return k < 0 ? i : k; }   /* whose the i-th character is */
void view_for(int who) { V = &cams[who]; }
int view_on(void) { return V->view && V->on && (!shared || SPLIT()); }
int view_shared(void) { return shared && cams[0].on && nmates > 2; }
int view_camera(Ctx *c, V3 *at, V3 *dir, float *tx, float *ty)
{
    Cam *v = shared && !SPLIT() ? cams : V; if (!v->on || !v->drawn[0].node || v->drawn[0].node == NO_NODE()) return 0;
    *at = of(c, &v->drawn[0]); *dir = unit(sub(of(c, &v->drawn[1]), *at)); *tx = v->tx; *ty = v->ty; return 1;
}
int view_heading(Ctx *c, V3 *fwd)
{
    if (!(view_on() || (SPLIT() && V->on)) || !V->hero_node) return 0;
    V3 f = turn_out(c, V->hero_node, V->heading); f.y = 0; if (len2(f) < 1e-4f) return 0;
    *fwd = unit(f); return 1;
}
void view_turned(float radians) { if (cams[0].on && (SPLIT() || (cams[0].view && !shared))) cams[0].turned += radians; }
void view_turn(int who, double radians) { cams[who].turned += (float)radians; }
int view_next(void)
{
    V->view = (V->view + 1) % VIEWS; if (V->view) V->pitch = views[V->view].pitch;
    V->glide_due = 1; LOG("player %d: view %d\n", (int)(V - cams) + 1, V->view); return V->view;
}

/* ---------------------------------------------------------------- what is in the way */
static V3 turned_by(Ctx *c, uint32_t m, V3 v)                        /* a 3x3 matrix of the engine's times v */
{
    uint32_t esp = c->esp, p = scratch(c, 24); w_v3(p, v); uint32_t a[2] = {p + 12, p}; ext_thiscall(c, 0x4817e3u, m, 2, a); v = r_v3(p + 12); c->esp = esp; return v;
}
static uint32_t ground(Ctx *c, uint32_t guid)                        /* SiegeNode: the piece of ground with that name, 0 when it isn't loaded */
{
    uint32_t esp = c->esp, p = scratch(c, 4), a = p; rt_w32(G_MEM, p, guid); uint32_t n = ext_thiscall(c, 0x66589du, ENGINE(), 1, &a); c->esp = esp; return n;
}
static int crosses(uint32_t box, V3 a, V3 d)                         /* the line from a to a + d, and a box {least, most} */
{
    float in = 0, out = 1, p[3] = {a.x, a.y, a.z}, v[3] = {d.x, d.y, d.z};
    for (int i = 0; i < 3; i++) {
        float lo = rt_rf32(G_MEM, box + 4 * (uint32_t)i) - 0.1f - p[i], hi = rt_rf32(G_MEM, box + 12 + 4 * (uint32_t)i) + 0.1f - p[i];
        if (fabsf(v[i]) < 1e-5f) { if (lo > 0 || hi < 0) return 0; continue; }
        float t0 = lo / v[i], t1 = hi / v[i]; if (t0 > t1) { float t = t0; t0 = t1; t1 = t; }
        in = fmaxf(in, t0); out = fminf(out, t1); if (in > out) return 0;
    }
    return 1;
}
/* Roofs and floors that go when somebody steps on a trigger are a matter of each hero: the piece of the world loaded round them
 * (the id by 0x543c4d) has a list (+0x88..+0x8c, 0x20 each) of {four numbers of the ground, as at +0xf0 in a SiegeNode, -1 for
 * any; how much there is of it at +0x14, 0..255}, and the first that fits counts. */
static uint32_t around(Ctx *c, uint32_t go) { uint32_t goid = rt_r32(G_MEM, go + 0x4c), id = ext_thiscall(c, 0x543c4du, rt_r32(G_MEM, 0x7a05c8u), 1, &goid); return id ? ext_thiscall(c, 0x66570du, ENGINE(), 1, &id) : 0; }
static uint32_t left_in(uint32_t e, uint32_t end, uint32_t n)
{
    for (; e < end; e += 0x20) {
        int k = 0; while (k < 4 && (rt_r32(G_MEM, e + 4 * (uint32_t)k) == rt_r32(G_MEM, n + 0xf0 + 4 * (uint32_t)k) || (k && rt_r32(G_MEM, e + 4 * (uint32_t)k) == ~0u))) k++;
        if (k == 4) return rt_r8(G_MEM, e + 0x14);
    }
    return 256;
}
static uint32_t left_of(uint32_t f, uint32_t n)                      /* (and one list for everybody, which counts first) */
{
    uint32_t eng = ENGINE(), v = left_in(rt_r32(G_MEM, eng + 0x2a0), rt_r32(G_MEM, eng + 0x2a4), n); if (v > 255) v = left_in(rt_r32(G_MEM, f + 0x88), rt_r32(G_MEM, f + 0x8c), n);
    return v > 255 ? 255 : v;
}
static uint32_t looker;                                              /* the piece round the one whose camera is being placed */
/* How much of the way from a to b is free of terrain, 0..1, from neighbour to neighbour as the engine's own test for it does
 * (0x663d72), beginning with the piece of ground that a is over. What the game has faded out isn't in the way. *seen: free of what would be
 * seen from b: the game draws one side of a surface only, so that one can look into rooms and through a rock one is behind. */
static float sight(Ctx *c, uint32_t guid, V3 a, V3 b, float *seen)
{
    float any = 1, see = 1; uint32_t todo[96], n = ground(c, guid), esp = c->esp, p = scratch(c, 48); int have = 0; if (seen) *seen = 1; if (!n) return 1;
    V3 o = world_of(c, guid, 0, 0, 0), at = r_v3(n + 0x48); a = mad(at, turned_by(c, n + 0x54, turn_in(c, guid, sub(a, o))), 1); b = mad(at, turned_by(c, n + 0x54, turn_in(c, guid, sub(b, o))), 1);
    V3 d = sub(b, a); float len = sqrtf(dot(d, d)); if (len < 0.01f) { c->esp = esp; return 1; }
    todo[have++] = n;
    for (int i = 0; i < have; i++) {
        n = todo[i]; if (!rt_r32(G_MEM, n + 0x10c) || !crosses(n + 0xb4, a, d)) continue;
        if (!rt_r8(G_MEM, n + 0x14f) && (looker ? left_of(looker, n) : rt_r32(G_MEM, n + 0xe8)) > 127 && rt_r32(G_MEM, n + 0xec) > 127) {   /* +0x14f: it fades when the camera looks through it; +0xe8: how much there is of it */
            V3 la = turned_by(c, n + 0x78, sub(a, r_v3(n + 0x48))), ld = turned_by(c, n + 0x78, d); float from = 0;
            for (int j = 0; j < 8; j++) {
                w_v3(p, mad(la, ld, from)); w_v3(p + 12, ld); rt_w32(G_MEM, p + 40, ~0u); uint32_t arg[5] = {p, p + 12, p + 24, p + 28, p + 40};
                if (!(ext_thiscall(c, 0x676787u, n, 5, arg) & 0xff)) break;
                float t = from + rt_rf32(G_MEM, p + 24); if (!(t >= from && t < 1)) break;
                any = fminf(any, t); if (dot(r_v3(p + 28), ld) > 0) { see = fminf(see, t); break; }
                from = t + 0.02f / len;
            }
        }
        for (uint32_t q = rt_r32(G_MEM, n + 8), end = rt_r32(G_MEM, n + 12); q != end && have < 96; q += 4) {
            uint32_t m = ground(c, rt_r32(G_MEM, rt_r32(G_MEM, q) + 0x34)); int k = 0; if (!m || !rt_r32(G_MEM, m + 0x108)) continue;
            while (k < have && todo[k] != m) k++;
            if (k == have) todo[have++] = m;
        }
    }
    c->esp = esp; if (seen) *seen = see; return any;
}
static uint32_t under;                                               /* the piece of ground the one who is looked at stands on */
static float reach(Ctx *c, V3 a, V3 b) { return sight(c, under, a, b, 0); }
/* The game's view looks down more steeply when something is in the way: as little as gives a free line, or else one that
 * nothing visible crosses, as in a room; or else the one that leaves the most. */
typedef struct { float by, free, score; } Lean;
static int leans(Lean *l, float by, float any, float seen)           /* 1: it gets no better */
{
    float score = any > 0.99f ? 3 : seen > 0.99f ? 2 : seen; if (score > l->score + 0.02f) *l = (Lean){by, seen, score};
    return any > 0.99f;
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
    const V3 none = {0, 0, 0}, up = {0, 1, 0}; V3 f = unit(turn_out(c, V->hero_node, V->heading)), r = {-f.z, 0, f.x}, look = mad(mad(none, f, cosf(V->pitch)), up, sinf(V->pitch)), eye = mad(stands, up, V->eyes);
    float size = V->eyes / 1.65f, side = views[V->view].side * size, back = views[V->view].back * size * (V->view == VIEW_SHOULDER ? expf(V->pull) : 1);
    if (!(back > 0)) { V->out = 0; return (Shot){eye, look, 0.3f}; }
    const float room = 0.3f;                                         /* kept free beyond the camera: what it draws begins a little ahead of it, and is wider than it */
    V3 a = mad(eye, up, views[V->view].rise * size); float k = reach(c, a, mad(a, r, side + room)) * (side + room) - room;
    a = mad(a, r, k > 0 ? k : 0);
    k = (reach(c, a, mad(a, look, -(back + room))) * (back + room) - room) / back; if (k < 0.05f) k = 0.05f;
    if (k < V->out) V->out = k; else V->out += (k - V->out) * (float)(1 - exp(-dt / 0.25));   /* in at once, V->out again slowly */
    return (Shot){mad(a, look, -back * V->out), look, fmaxf(back * V->out, 0.3f)};
}
/* Everybody in one picture, from no nearer than the player has zoomed. */
#define FARTHEST 30.0f
#define NEAREST 5.0f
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
    const V3 none = {0, 0, 0}; uint32_t on[PLAYERS]; V3 p[PLAYERS], lo = {1e9f, 1e9f, 1e9f}, hi = {-1e9f, -1e9f, -1e9f}, f = game.dir; int n = 0; float g = len2(f); if (g < 1e-3f) return game;
    for (int i = 0; i < nmates; i++) {
        uint32_t at = go_pos(c, mates[i]); if (!at || rt_r32(G_MEM, at + 12) == NO_NODE()) continue;
        V3 q = world(c, at); q.y += 1; on[n] = rt_r32(G_MEM, at + 12); p[n++] = q;
        lo.x = fminf(lo.x, q.x); lo.y = fminf(lo.y, q.y); lo.z = fminf(lo.z, q.z); hi.x = fmaxf(hi.x, q.x); hi.y = fmaxf(hi.y, q.y); hi.z = fmaxf(hi.z, q.z);
    }
    if (!n) return game;
    V3 m = mad(none, (V3){lo.x + hi.x, lo.y + hi.y, lo.z + hi.z}, 0.5f), was = first ? m : of(c, &middle); float k = (float)(1 - exp(-dt / 0.13));
    if (len2(sub(m, was)) > 25) was = m;                             /* put somewhere else */
    m = mix(was, m, k); middle = place(m, ref_node());
    float w = (float)ext_thiscall(c, 0x661d74u, cam, 0, 0), h = (float)ext_thiscall(c, 0x661d9bu, cam, 0, 0), tx = tanf(rt_rf32(G_MEM, cam + 0x124) / 2), ty = w > 0 ? tx * h / w : tx, need, most = fmaxf(FARTHEST, game.far);
    /* rock between the camera and them: it looks down more steeply, as much as it takes */
    static float lean; Lean l = {0, 1, -1};
    for (int i = 0; i < 6; i++) {
        V3 t = tipped(f, 0.16f * (float)i); float d = fminf(fits(p, n, m, t, tx, ty, game.far), most), any = 1, seen = 1; for (int j = 0; j < n; j++) { float see; any = fminf(any, sight(c, on[j], p[j], mad(m, t, -(d + 0.6f)), &see)); seen = fminf(seen, see); }
        if (leans(&l, 0.16f * (float)i, any, seen)) break;
    }
    if (first) lean = 0; lean += (l.by - lean) * (float)(1 - exp(-dt / (l.by > lean ? 0.2 : 0.8))); f = tipped(f, lean);
    need = fminf(fits(p, n, m, f, tx, ty, game.far), most); if (first) apart = need;
    apart += (need - apart) * (float)(1 - exp(-dt / (need > apart ? 0.18 : 0.6)));   /* back in good time, closer again slowly */
    return (Shot){mad(m, f, -apart), f, apart};
}
/* The game's view for one player of two: their own direction and distance, and more steeply down where rock is in the way. */
static Shot classic_shot(Ctx *c, Shot game, V3 stands, V3 f, float zoom, double dt)
{
    const V3 none = {0, 0, 0}, up = {0, 1, 0}; float g = len2(game.dir), a = atan2f(game.dir.y, g); V3 m = mad(stands, up, 1), t = mad(mad(none, f, cosf(a)), up, sinf(a)); if (g < 1e-3f) return game;
    V->far = fmaxf(NEAREST, fminf(FARTHEST, V->far - zoom * 12.0f * (float)dt));
    Lean l = {0, 1, -1}; V3 top = mad(m, up, 1);
    for (int i = 0; i < 6; i++) {
        float seen, any = sight(c, under, top, mad(m, tipped(t, 0.16f * (float)i), -(V->far + 0.6f)), &seen); if (leans(&l, 0.16f * (float)i, any, seen)) break;
    }
    V->lean += (l.by - V->lean) * (float)(1 - exp(-dt / (l.by > V->lean ? 0.2 : 0.8))); t = tipped(t, V->lean);
    float want = l.free > 0.99f ? 1 : fmaxf(l.free * (V->far + 0.6f) - 0.6f, 3) / V->far; V->in += (fminf(want, 1) - V->in) * (float)(1 - exp(-dt / (want < V->in ? 0.15 : 0.6)));   /* and under a ledge it comes closer, too */
    return (Shot){mad(m, t, -V->far * V->in), t, V->far * V->in};
}
static void set_camera(Ctx *c, uint32_t cam, const Place at[2])
{
    uint32_t esp = c->esp, p = scratch(c, 32), a[2] = {p, p + 16}; memcpy(GP(p), at, 32); ext_thiscall(c, SET_CAMERA, cam, 2, a); c->esp = esp;
}
/* A piece of ground (SiegeNode) is drawn, with everybody who stands on it, when the sphere round the ground itself (centre
 * +0xcc, radius +0xd8) is in the picture. Seen from above that is the same thing; from between them, an enemy an arm's length
 * away stands on ground below the picture. So for the time a frame is drawn the spheres reach as high as those who stand there. */
#define TALL 4.0f
static struct { uint32_t at; float was; } grown[4096]; static int ngrown;
static void grow(Ctx *c, uint32_t id)
{
    uint32_t eng = ENGINE(), fr = ext_thiscall(c, 0x66570du, eng, 1, &id), end = fr ? rt_r32(G_MEM, fr + 0x6c) : 0;   /* the part of the world that is loaded, and its list of ground */
    if (end) for (uint32_t l = rt_r32(G_MEM, end); l != end && ngrown < 4096; l = rt_r32(G_MEM, l)) {
        uint32_t at = rt_r32(G_MEM, l + 8) + 0xd8; grown[ngrown].at = at; grown[ngrown++].was = rt_rf32(G_MEM, at); rt_wf32(G_MEM, at, rt_rf32(G_MEM, at) + TALL);
    }
}
static void shrink(void)                                             /* (a game may have been loaded since: then that ground is gone, and maybe the memory it was in) */
{
    uint32_t page = 1; int there = 0;
    for (int i = ngrown; i-- > 0;) {                                 /* (backwards: some ground is in both players' lists) */
        uint32_t at = grown[i].at; if (at >> 12 != page) { page = at >> 12; there = vm_committed(at, 4); }
        if (there && rt_rf32(G_MEM, at) == grown[i].was + TALL) rt_wf32(G_MEM, at, grown[i].was);
    }
    ngrown = 0;
}
static void half_width(uint32_t cam, float k) { rt_wf32(G_MEM, cam + 0x11c, k); }
static void hide(Ctx *c, const Shot *s, V3 stands)                   /* the camera is where the eyes are: the hero isn't drawn */
{
    V3 near = sub(s->at, mad(stands, (V3){0, 1, 0}, V->eyes)); uint32_t as = go_comp(V->hero, "?GetAspect@Go@@QAEPAVGoAspect@@XZ"), is = as ? rt_r32(G_MEM, as + 0x30) : 0x10;
    if (dot(near, near) < 0.5f * V->eyes * 0.5f * V->eyes && !(is & 0x10)) { clickable = is & 0x200; rt_w32(G_MEM, as + 0x30, (is | 0x10) & ~0x200u); hidden = rt_r32(G_MEM, V->hero + 0x4c); }
}
static void unhide(Ctx *c)
{
    if (!hidden) return;
    uint32_t go = ext_thiscall(c, FX("?GetGo@Goid_@@ABEPAVGo@@XZ"), hidden, 0, 0), as = go ? rt_r32(G_MEM, go + 4) : 0; if (as) rt_w32(G_MEM, as + 0x30, (rt_r32(G_MEM, as + 0x30) & ~0x10u) | clickable); hidden = 0;
}
/* Where V's camera is this frame: behind its hero, at the eyes, or (alone, or in half a screen) the game's view. *stands: where the hero does, smoothly. */
static Shot cam_shot(Ctx *c, uint32_t cam, uint32_t go, Shot game, uint32_t ref, double now, double dt, V3 *stands)
{
    int me = (int)(V - cams), own = SPLIT(), first = !V->on; Place now_foot; memcpy(&now_foot, GP(go_pos(c, go)), 16); V3 h = of(c, &now_foot), f; volatile PadPlayer *p = &pad_state.p[me];
    if (first) {                                                     /* from the game's view, looking the way it looks */
        V->drawn[0] = place(game.at, ref); V->drawn[1] = place(mad(game.at, game.dir, 1), ref); V->drawn_far = game.far; V->far = fmaxf(game.far, 9); f = game.dir; V->hero = 0; V->turned = V->lean = V->tilt = 0; V->in = 1; V->wide = 0.5f; V->glide_at = 0;
    } else { f = V->view || own ? turn_out(c, V->hero_node, V->heading) : game.dir; if (V->hero && V->hero != go) V->glide_due = 1; }
    if (V->hero != go) { V->hero = go; V->eyes = eye_height(c, go_comp(go, "?GetAspect@Go@@QAEPAVGoAspect@@XZ")); V->step = 0; V->out = 1; V->foot = now_foot; }
    if (V->glide_due) { V->glide_due = 0; V->glide_at = now; V->from_far = V->drawn_far; memcpy(V->from, V->drawn, sizeof V->drawn); V->from[2] = now_foot; }
    V3 was = of(c, &V->foot); float up = was.y - h.y; V->step = fabsf(up) < 1.5f && len2(sub(was, h)) < 3 ? (V->step + up) * (float)exp(-dt / 0.09) : 0;   /* stairs and steps: it rises and sinks smoothly */
    V->foot = now_foot; h.y += V->step; *stands = h;
    if (own && me) V->turned += p->turn * camera_speed * (float)dt;        /* the first player's goes through the game (hooks.c) */
    f.y = 0; f = unit(f); float ct = cosf(V->turned), st = sinf(V->turned); if (V->view || own) f = (V3){f.x * ct - f.z * st, 0, f.x * st + f.z * ct}; V->turned = 0;
    looker = around(c, go); V->hero_node = under = now_foot.node; V->heading = turn_in(c, V->hero_node, f);
    V->tilt += ((me ? p->look : pad_state.look) - V->tilt) * (float)(1 - exp(-dt / 0.03)); V->pulled += ((V->view == VIEW_SHOULDER ? p->pull : 0) - V->pulled) * (float)(1 - exp(-dt / 0.06)); V->pull = fmaxf(PULL_IN, fminf(PULL_OUT, V->pull - V->pulled * 1.3f * (float)dt));
    if (V->view) V->pitch = fmaxf(views[V->view].low, fminf(views[V->view].high, V->pitch + V->tilt * 1.7f * (float)dt));
    Shot s = V->view ? own_shot(c, h, dt) : own ? classic_shot(c, game, h, f, me ? p->zoom : (float)pad_state.zoom, dt) : game; double t = (now - V->glide_at) / GLIDE;
    if (t < 1) {
        float k = (float)(t * t * (3 - 2 * t)); V3 moved = sub(h, of(c, &V->from[2])), a = of(c, &V->from[0]), d = sub(of(c, &V->from[1]), a);
        s = (Shot){mix(mad(a, moved, 1), s.at, k), unit(mix(d, s.dir, k)), V->from_far + (s.far - V->from_far) * k};
    }
    return s;
}
static void look(Ctx *c, uint32_t cam, uint32_t ref, Shot s, float tx, float ty)   /* the camera there, for V */
{
    V->drawn[0] = place(s.at, ref); V->drawn[1] = place(mad(s.at, s.dir, 1), ref); V->drawn_far = s.far; V->tx = tx; V->ty = ty; V->on = 1;
    Place at[2] = {V->drawn[0], place(mad(s.at, s.dir, s.far), ref)}; set_camera(c, cam, at); kept_cam = cam;
}

/* ---------------------------------------------------------------- half a screen each */
#define APPLY 0x66192au                                              /* SiegeCamera: the viewport and the matrices, from its place, its angle (+0x124) and the parts of the picture it fills (+0x11c, +0x120) */
#define WORLD_END 0x8c                                               /* SiegeEngine: an object whose first virtual function is called when the world is drawn and the interface is next */
#define APART 13.0f                                                  /* metres: two pictures from there on, */
#define NEAR_AGAIN 10.0f                                             /* and one again from here */
extern int split_dx, split_w; extern float split_scale, split_off; extern uint32_t last_clear[2];   /* ddraw.c: viewports split_w wide go that far to the side, and how the projection is changed for them; what the game's last clearing of the picture was: the flags and the color */
static struct { int on; Shot s[2]; V3 stands[2]; float tx[2], ty[2], off[2], keep[3]; uint32_t cam, ref; int w, h; } two;   /* this frame's two halves */
static uint32_t world_end_was;

static uint32_t list_in(Ctx *c, uint32_t id) { uint32_t f = ext_thiscall(c, 0x66570du, ENGINE(), 1, &id); return f ? rt_r32(G_MEM, f + 0x6c) : 0; }   /* the ground that is loaded there: a ring of {next, before, SiegeNode} */
/* The piece of the world that is loaded round the i-th of them (SiegeEngine +0xc8, one for everybody in the party): the one that
 * counts for the game when it reaches that far, as it does while the two are neighbours. */
static uint32_t area_of(Ctx *c, uint32_t guid)
{
    uint32_t eng = ENGINE(), now = rt_r32(G_MEM, eng + 0xc0), n = (rt_r32(G_MEM, eng + 0xcc) - rt_r32(G_MEM, eng + 0xc8)) / 4, sn = ground(c, guid); if (!sn) return now;
    for (int i = -1; i < 32 && i < (int)n; i++) {
        uint32_t id = i < 0 ? now : 1u << i, end = list_in(c, id); if (!end) continue;
        for (uint32_t l = rt_r32(G_MEM, end), k = 0; l != end && k < 9000; l = rt_r32(G_MEM, l), k++) if (rt_r32(G_MEM, l + 8) == sn) return id;
    }
    return now;
}
/* Roofs the game fades while the camera looks through them (+0x14f) go a step further with every picture (+0xec, 0..255):
 * each half has its own. They change places before the second one is drawn and after it. */
static void roofs(Ctx *c, uint32_t area, int begin)
{
    static struct { uint32_t n, a; } r[256]; static int nr; uint32_t end = list_in(c, area); if (!end) return;
    for (uint32_t l = rt_r32(G_MEM, end), k = 0; l != end && k < 9000; l = rt_r32(G_MEM, l), k++) {
        uint32_t n = rt_r32(G_MEM, l + 8); if (!n || !rt_r8(G_MEM, n + 0x14f)) continue;
        int i = 0; while (i < nr && r[i].n != n) i++;
        if (i == nr) { if (!begin) continue; if (nr == 256) nr = i = 0; r[nr].n = n; r[nr++].a = rt_r32(G_MEM, n + 0xec); }
        uint32_t was = rt_r32(G_MEM, n + 0xec); rt_w32(G_MEM, n + 0xec, r[i].a); r[i].a = was;
    }
}
static int on_other_floors(Ctx *c)                                   /* the ground under one of them is gone for another */
{
    for (int i = 0; i < nmates; i++) { uint32_t f = around(c, mates[i]); for (int j = 0; f && j < nmates; j++) { uint32_t n = j == i ? 0 : ground(c, rt_r32(G_MEM, go_pos(c, mates[j]) + 12)); if (n && left_of(f, n) < 128) return 1; } }
    return 0;
}
/* In the one picture of several players what is open for one of them is open. How far a piece has faded for the camera (+0xec)
 * is used for it, which the game leaves at 255 in those pieces. */
static void open_for_all(Ctx *c, int together)
{
    static int opened; uint32_t eng = ENGINE(), f[PLAYERS], at[PLAYERS], end; int n = 0, any = 0; if (!together && !opened) return;
    for (int i = 0; together && i < nmates; i++) { uint32_t a = around(c, mates[i]); if (a && rt_r32(G_MEM, a + 0x88) != rt_r32(G_MEM, a + 0x8c)) f[n++] = a; at[i] = ground(c, rt_r32(G_MEM, go_pos(c, mates[i]) + 12)); }
    if (!n && !opened) return;
    for (int i = -1; i < (together ? 0 : nmates); i++) {             /* for a picture of one's own all is as it was, in everybody's piece */
        end = list_in(c, i < 0 ? rt_r32(G_MEM, eng + 0xc0) : area_of(c, rt_r32(G_MEM, go_pos(c, mates[i]) + 12))); if (!end) continue;
        for (uint32_t l = rt_r32(G_MEM, end), k = 0; l != end && k < 9000; l = rt_r32(G_MEM, l), k++) {
            uint32_t g = rt_r32(G_MEM, l + 8), to = 255; if (!g || rt_r8(G_MEM, g + 0x14f)) continue;
            for (int j = 0; j < n; j++) { uint32_t a = left_of(f[j], g); if (a < to) to = a; }
            for (int j = 0; to < 255 && j < nmates; j++) if (at[j] && !memcmp(GP(at[j] + 0xf0), GP(g + 0xf0), 16)) to = 255;   /* what somebody stands on stays */
            any |= to < 255; if (rt_r32(G_MEM, g + 0xec) != to) rt_w32(G_MEM, g + 0xec, to);
        }
    }
    if (any != opened) LOG("%s\n", any ? "open for all" : "nothing is open for all"); opened = any;
}
/* The game opens a roof (+0x14f) when the line from the camera to what it looks at goes through it: a step further with every
 * picture (+0xec, 0..255, and not below a least), else a step back. In the one picture of several players everybody's roof
 * opens: what the game adds for the line to the middle of them is taken off here before, twice. */
static void open_roofs(Ctx *c, V3 from)
{
    uint32_t eng = ENGINE(), end = list_in(c, rt_r32(G_MEM, eng + 0xc0)); if (!end || nmates < 2) return;
    double dt; memcpy(&dt, GP(eng + 0x1e0), 8); float over = rt_rf32(G_MEM, eng + 0x2e0); int least = rt_r8(G_MEM, eng + 0x2e5), by = (int)((float)(255 - least) * fmaxf(0, fminf(1, over > 0 ? (float)dt / over : 1)));
    V3 a[PLAYERS], d[PLAYERS]; int n = 0;
    for (int i = 0; i < nmates; i++) {
        uint32_t p = go_pos(c, mates[i]), g = ground(c, rt_r32(G_MEM, p + 12)); if (!g) continue;
        V3 to = world(c, p), o = world_of(c, rt_r32(G_MEM, p + 12), 0, 0, 0); to.y += 1; uint32_t guid = rt_r32(G_MEM, p + 12);
        a[n] = mad(r_v3(g + 0x48), turned_by(c, g + 0x54, turn_in(c, guid, sub(from, o))), 1); d[n] = sub(mad(r_v3(g + 0x48), turned_by(c, g + 0x54, turn_in(c, guid, sub(to, o))), 1), a[n]); n++;
    }
    uint32_t esp = c->esp, p = scratch(c, 48);
    for (uint32_t l = rt_r32(G_MEM, end), k = 0; l != end && k < 9000; l = rt_r32(G_MEM, l), k++) {
        uint32_t g = rt_r32(G_MEM, l + 8); if (!g || !rt_r8(G_MEM, g + 0x14f)) continue;
        for (int i = 0; i < n; i++) {
            if (!crosses(g + 0xb4, a[i], d[i])) continue;
            w_v3(p, turned_by(c, g + 0x78, sub(a[i], r_v3(g + 0x48)))); w_v3(p + 12, turned_by(c, g + 0x78, d[i])); rt_w32(G_MEM, p + 40, ~0u); uint32_t arg[5] = {p, p + 12, p + 24, p + 28, p + 40};
            if (!(ext_thiscall(c, 0x676787u, g, 5, arg) & 0xff)) continue;
            float t = rt_rf32(G_MEM, p + 24); if (!(t >= 0 && t <= 1)) continue;
            int was = (int)rt_r32(G_MEM, g + 0xec), to = was - 2 * by; rt_w32(G_MEM, g + 0xec, (uint32_t)(to > least - by ? to : least - by)); break;
        }
    }
    c->esp = esp;
}
static void half(Ctx *c, int i, uint32_t area)
{
    int k = halves_who(i); V = &cams[k]; split_w = two.w / 2; split_dx = ((k ? !halves.right : halves.right) ? 1 : -1) * (two.w / 4);
    half_width(two.cam, 0.5f); split_off = two.off[i]; split_scale = 1 + fabsf(split_off);
    rt_wf32(G_MEM, two.cam + 0x124, 2 * atanf(two.tx[i] * split_scale)); look(c, two.cam, two.ref, two.s[i], two.tx[i], two.ty[i]);
    unhide(c); if (V->view) { hide(c, &two.s[i], two.stands[i]); grow(c, area); }
    ext_thiscall(c, APPLY, two.cam, 0, 0);
}
static void whole(Ctx *c)                                            /* the camera fills the screen again */
{
    split_dx = 0; split_scale = 1; split_off = 0; rt_wf32(G_MEM, two.cam + 0x11c, two.keep[0]); rt_wf32(G_MEM, two.cam + 0x120, two.keep[1]); rt_wf32(G_MEM, two.cam + 0x124, two.keep[2]); V = cams;
}
static void floors(Ctx *c, uint32_t area, uint32_t go)                /* the roofs and floors that are open in the next half are those of its player: the two lists change places for it */
{
    uint32_t a = ext_thiscall(c, 0x66570du, ENGINE(), 1, &area), b = go ? around(c, go) : 0; if (!a || !b || a == b) return;
    for (uint32_t i = 0x88; i < 0x94; i += 4) { uint32_t t = rt_r32(G_MEM, a + i); rt_w32(G_MEM, a + i, rt_r32(G_MEM, b + i)); rt_w32(G_MEM, b + i, t); }
}
static void clear(Ctx *c, uint32_t dev, int x, int y, int w, int h, uint32_t color)
{
    uint32_t esp = c->esp, r = scratch(c, 16), a[7] = {dev, 1, r, 1, color, 0x3f800000u, 0}; rt_w32(G_MEM, r, (uint32_t)x); rt_w32(G_MEM, r + 4, (uint32_t)y); rt_w32(G_MEM, r + 8, (uint32_t)(x + w)); rt_w32(G_MEM, r + 12, (uint32_t)(y + h));
    w32_callback(c, rt_r32(G_MEM, rt_r32(G_MEM, dev) + 40), 7, a); c->esp = esp;
}
static void world_end(Ctx *c)                                        /* the first half is drawn: now the second */
{
    uint32_t self = c->ecx, a = ARG(0); ext_thiscall(c, world_end_was, self, 1, &a);
    if (two.on) {
        play_pointer(c, 1);
        uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, top = c->top, eng = ENGINE(), id = rt_r32(G_MEM, eng + 0xc0), dev = rt_r32(G_MEM, rt_r32(G_MEM, eng + 0x44) + 0x600); two.on = 0; uint32_t area = area_of(c, cams[halves_who(1)].hero_node);
        if (area != id) ext_thiscall(c, 0x66574eu, eng, 1, &area);
        uint32_t whose = play_go(halves_who(1)); half(c, 1, area); roofs(c, area, 1); floors(c, area, whose);
        uint32_t cl[7] = {dev, 0, 0, last_clear[0] | 3, last_clear[1], 0x3f800000u, 0}, rd = rt_r32(G_MEM, eng + 0x38), o; w32_callback(c, rt_r32(G_MEM, rt_r32(G_MEM, dev) + 40), 7, cl);
        ext_thiscall(c, 0x66b39fu, rd, 0, 0);                        /* the world */
        o = eng + 0x4c; ext_thiscall(c, rt_r32(G_MEM, rt_r32(G_MEM, o)), o, 0, 0); o = eng + 0x6c; ext_thiscall(c, rt_r32(G_MEM, rt_r32(G_MEM, o)), o, 0, 0);
        ext_thiscall(c, 0x58d66bu, rt_r32(G_MEM, 0x7a0624u), 0, 0);  /* effects */
        floors(c, area, whose); roofs(c, area, 0);
        if (area != id) ext_thiscall(c, 0x66574eu, eng, 1, &id);
        unhide(c); whole(c); set_camera(c, two.cam, kept); ext_thiscall(c, APPLY, two.cam, 0, 0);
        /* the bar between them, in the colors of the game's window frames; it grows from the middle as they come apart */
        uint32_t was[2] = {last_clear[0], last_clear[1]}; int u = two.h / 600 > 1 ? two.h / 600 : 1, tall = (int)((float)two.h * SMOOTH(halves.blend)), y = (two.h - tall) / 2, x = two.w / 2;
        clear(c, dev, x - 3 * u, y, 6 * u, tall, 0xff0b0a09u); clear(c, dev, x - 2 * u, y, u, tall, 0xff8a7350u); clear(c, dev, x + u, y, u, tall, 0xff4a3c28u); last_clear[0] = was[0]; last_clear[1] = was[1];
        play_pointer(c, 2);
        c->eax = eax; c->ecx = ecx; c->edx = edx; c->top = top;
    }
    c->esp += 8;
}
/* The names over the heroes and the labels of what lies on the ground are windows of the interface. The game asks where on the
 * screen a place is seen (0x6665e2: SiegePos::, V3 *) and takes its one camera for it. With two halves it is the half where the
 * place is seen, by the camera that half was drawn with; of both, the one whose player is nearer. What neither sees goes off
 * the screen. 0x5aebc1 and 0x6798aa: the game leaves out the names of heroes who aren't in the piece of the world loaded round
 * the first player (Go +0x68: the pieces somebody is in) or whom its camera doesn't see; who calls tells that it is about a name. */
int view_label(Ctx *c, uint32_t addr)
{
    if (!SPLIT() || !pad_state.split || nmates != 2 || two.w <= 0 || two.h <= 0) return 0;
    uint32_t esp = c->esp, ebx = c->ebx, esi = c->esi, edi = c->edi, ebp = c->ebp, ecx = c->ecx, out = ARG(0);
    if (addr == 0x5aebc1u) { if (rt_r32(G_MEM, esp) != 0x4a660du) return 0; c->eax = rt_r32(G_MEM, ecx + 0x68) != 0; c->esp = esp + 4; return 1; }
    if (addr == 0x6798aau) { if (rt_r32(G_MEM, esp) != 0x4a664au && rt_r32(G_MEM, esp) != 0x4ee9c3u) return 0; c->eax = 0; c->esp = esp + 12; return 1; }
    Place at; memcpy(&at, GP(ecx), 16); if (!at.node || at.node == NO_NODE()) return 0;
    V3 p = of(c, &at), r = {-4096, -4096, 0}; float best = 1e9f;
    for (int i = 0; i < 2; i++) {
        int k = halves_who(i); Cam *v = &cams[k]; if (!v->on || !v->drawn[0].node || v->drawn[0].node == NO_NODE() || !(v->tx > 0) || !(v->ty > 0)) continue;
        V3 eye = of(c, &v->drawn[0]), f = unit(sub(of(c, &v->drawn[1]), eye)), right = unit((V3){-f.z, 0, f.x}), up = {right.y * f.z - right.z * f.y, right.z * f.x - right.x * f.z, right.x * f.y - right.y * f.x}, d = sub(p, eye);
        float z = dot(d, f); if (z < 0.1f) continue;
        float x = dot(d, right) / (z * v->tx) - two.off[i], y = dot(d, up) / (z * v->ty); if (fabsf(x) > 1 || fabsf(y) > 1) continue;
        V3 to = sub(p, world(c, go_pos(c, mates[i]))); float far = dot(to, to); if (far >= best) continue;
        int on_right = k ? !halves.right : halves.right; best = far;
        r.x = (float)two.w * (on_right ? 0.75f : 0.25f) + x * (float)two.w / 4; r.y = (float)two.h / 2 * (1 - y);
    }
    w_v3(out, r); c->eax = out; c->ebx = ebx; c->esi = esi; c->edi = edi; c->ebp = ebp; c->esp = esp + 8; return 1;
}
/* In multiplayer another function places the names (0x4ee85d), of everybody who stands on ground near the first player's hero:
 * eax has the pieces of the world that ground is in (SiegeNode +0x108), [ebp-0x48] the piece round that hero (its bit at +8). */
void view_names(Ctx *c)
{
    if (!SPLIT() || !pad_state.split || nmates != 2) return;
    uint32_t in = c->eax, first = rt_r32(G_MEM, c->ebp - 0x48), ecx = c->ecx, edx = c->edx, esp = c->esp;
    for (int i = 0; i < 2; i++) { uint32_t f = around(c, mates[i]); if (f && (in & rt_r32(G_MEM, f + 8))) in |= rt_r32(G_MEM, first + 8); }
    c->eax = in; c->ecx = ecx; c->edx = edx; c->esp = esp;
}
static float apart_now(Ctx *c) { V3 d = sub(world(c, go_pos(c, mates[0])), world(c, go_pos(c, mates[1]))); return sqrtf(dot(d, d)); }
/* Whether there are two halves, and how far apart they have come. 1: there are. */
static int splitting(Ctx *c, Shot game, float tx, double now, double dt)
{
    if (nmates != 2) { halves.wanted = 0; halves.blend = 0; return 0; }
    float d = apart_now(c); int closer = cams[halves_who(0)].view || cams[halves_who(1)].view, want = closer || d > (halves.wanted ? NEAR_AGAIN : APART) || on_other_floors(c);
    if (want != halves.wanted && (closer || now - halves.at > 0.8)) {
        halves.at = now; halves.wanted = want; LOG("%s, %.1f m\n", want ? "half a screen each" : "one picture again", d);
        if (want && !SPLIT()) {                                      /* who is on the right is the right one's */
            V3 r = {-game.dir.z, 0, game.dir.x}; float x = dot(sub(world(c, go_pos(c, mates[1])), world(c, go_pos(c, mates[0]))), r); halves.right = d > 2 && x < 0; cams[halves_who(1)].on = 0; cams[halves_who(0)].on = 0; (void)tx;
        }
    }
    halves.blend = fmaxf(0, fminf(1, halves.blend + (halves.wanted ? 1 : -1) * (float)(dt / 0.6))); return SPLIT();
}
/* How far behind the hero each player has put the camera, in metres, is kept in the data folder (camera.txt), one line for
 * each player. It is written once it has stood still for a moment. */
static char pulls_file[1024]; static float pulls_kept[PLAYERS]; extern int play_bare; static int bare_kept;   /* play.c: no rings under the players; kept there as well */
void view_init(const char *data_dir)                                 /* before the game runs (host/main.m) */
{
    snprintf(pulls_file, sizeof pulls_file, "%s/camera.txt", data_dir); FILE *f = fopen(pulls_file, "r"); if (!f) return;
    char line[128]; int k; float m;
    while (fgets(line, sizeof line, f)) if (sscanf(line, "player %d: %f", &k, &m) == 2 && k >= 1 && k <= PLAYERS && m > 0.1f && m < 1000)
        pulls_kept[k - 1] = cams[k - 1].pull = fmaxf(PULL_IN, fminf(PULL_OUT, logf(m / views[VIEW_SHOULDER].back)));
        else if (!strncmp(line, "markers: hidden", 15)) play_bare = bare_kept = 1;
    fclose(f);
}
static void keep_pulls(double now)
{
    static float last[PLAYERS]; static double at; int changed = 0;
    for (int k = 0; k < PLAYERS; k++) { if (cams[k].pull != last[k]) { last[k] = cams[k].pull; at = now; } changed |= fabsf(cams[k].pull - pulls_kept[k]) > 0.005f; }
    changed |= play_bare != bare_kept; if (!changed || now - at < 0.3 || !pulls_file[0]) return;
    for (int k = 0; k < PLAYERS; k++) pulls_kept[k] = cams[k].pull;
    bare_kept = play_bare;
    char tmp[1040]; snprintf(tmp, sizeof tmp, "%s.new", pulls_file); FILE *f = fopen(tmp, "w"); if (!f) return;
    for (int k = 0; k < PLAYERS; k++) fprintf(f, "player %d: %.2f\n", k + 1, views[VIEW_SHOULDER].back * expf(cams[k].pull));
    fprintf(f, "markers: %s\n", play_bare ? "hidden" : "shown");
    int bad = ferror(f); if (fclose(f) || bad || rename(tmp, pulls_file)) remove(tmp); else LOG("the camera's distances are kept\n");
}
static void shoot(Ctx *c)
{
    uint32_t eng = ENGINE(), cam = eng ? rt_r32(G_MEM, eng + 0x3c) : 0, ref = ref_node(); double now = now_s(), dt = now - last_t; last_t = now; V = cams; keep_pulls(now);
    if (!pad_state.connected) cams[0].view = VIEW_CLASSIC;
    if (rt_r32(G_MEM, rt_r32(G_MEM, 0x7a05c0u) + 0x20) == 6) { two.on = 0; pad_state.split = 0; return; }   /* ws_mega_map: the map has the whole screen */
    int had = nmates; nmates = pad_state.connected && pad_state.in_game && pad_hero ? play_heroes(mates) : 0; int all = nmates > 1; if (all != shared) LOG("%s\n", all ? "one picture for everybody" : "the picture is the first player's again");
    if (!all) open_for_all(c, 0);
    if (all != shared || (had > 2) != (nmates > 2)) { if (all && nmates == 2 && cams[0].view) cams[0].on = 0; else cams[0].glide_due = 1; }
    int begins = all && !shared; shared = all; ngrown = 0; two.on = 0;
    for (int k = 1; k < PLAYERS; k++) if (!all || nmates > 2 || halves_who(1) != k) { cams[k].on = 0; if (!play_go(k)) cams[k].view = VIEW_CLASSIC; }
    for (int k = 0; k < PLAYERS; k++) pad_state.p[k].view = nmates > 2 ? VIEW_CLASSIC : cams[k].view;
    pad_state.view = pad_state.p[0].view;
    int there = cam && ref && pad_state.connected && pad_state.in_game && pad_hero; for (int i = 0; there && i < (all ? nmates : 1); i++) { uint32_t p = go_pos(c, all ? mates[i] : pad_hero); there = p && rt_r32(G_MEM, p + 12) != NO_NODE(); }
    if (!there) { for (int k = 0; k < PLAYERS; k++) { cams[k].on = cams[k].glide_due = 0; cams[k].glide_at = 0; } halves.blend = 0; halves.wanted = 0; pad_state.split = 0; return; }
    if (!all && !V->view && !V->glide_due && !(now - V->glide_at < GLIDE)) { V->on = 0; halves.blend = 0; halves.wanted = 0; pad_state.split = 0; return; }
    if (!(dt > 0) || dt > 0.25) dt = 0.016;
    memcpy(kept, GP(cam + 0x128), 32); V3 g = of(c, &kept[0]), g1 = sub(of(c, &kept[1]), g); Shot game = {g, unit(g1), sqrtf(dot(g1, g1))}, s; V3 h;
    float w = (float)ext_thiscall(c, 0x661d74u, cam, 0, 0), hi = (float)ext_thiscall(c, 0x661d9bu, cam, 0, 0), tx = tanf(rt_rf32(G_MEM, cam + 0x124) / 2), ty = w > 0 ? tx * hi / w : tx;
    int was = SPLIT(), split = splitting(c, game, tx, now, dt); pad_state.split = split ? 1 + halves.right : 0;
    if (!all) { s = cam_shot(c, cam, pad_hero, game, ref, now, dt, &h); look(c, cam, ref, s, tx, ty); hide(c, &s, h); grow(c, rt_r32(G_MEM, eng + 0xc0)); }
    else {
        if (was && !split) { V->on = 1; V->glide_due = 0; V->glide_at = 0; }   /* the halves have come together: this is the one picture, there already */
        looker = 0; Shot one = shared_shot(c, cam, game, dt, begins || !shared_was);
        if (!split) {
            double t = (now - V->glide_at) / GLIDE; s = one; h = world(c, go_pos(c, pad_hero));
            if (V->glide_due) { V->glide_due = 0; if (V->on) { V->glide_at = now; V->from_far = V->drawn_far; memcpy(V->from, V->drawn, sizeof V->drawn); memcpy(&V->from[2], GP(go_pos(c, pad_hero)), 16); t = 0; } }
            if (t < 1) { float k = (float)(t * t * (3 - 2 * t)); V3 a = of(c, &V->from[0]), d = sub(of(c, &V->from[1]), a); s = (Shot){mix(mad(a, sub(h, of(c, &V->from[2])), 1), one.at, k), unit(mix(d, one.dir, k)), V->from_far + (one.far - V->from_far) * k}; }
            look(c, cam, ref, s, tx, ty); V->hero = pad_hero; open_roofs(c, s.at); open_for_all(c, 1);
        } else {
            open_for_all(c, 0); float b = SMOOTH(halves.blend);
            for (int i = 0; i < 2; i++) {
                int k = halves_who(i); V = &cams[k]; int first = !V->on; Shot own = cam_shot(c, cam, mates[i], game, ref, now, dt, &two.stands[i]);
                float side = (k ? !halves.right : halves.right) ? 0.5f : -0.5f, wide = V->view ? 0.78f : 0.62f; if (first) V->wide = wide; V->wide += (wide - V->wide) * (float)(1 - exp(-dt / 0.15));
                two.s[i] = (Shot){mix(one.at, own.at, b), unit(mix(one.dir, own.dir, b)), one.far + (own.far - one.far) * b}; two.off[i] = 2 * side * (1 - b); two.tx[i] = tx * (0.5f + (V->wide - 0.5f) * b);   /* at first each half shows its half of the one picture */
                two.ty[i] = two.tx[i] * hi / (w / 2); V->on = 1;
            }
            two.cam = cam; two.ref = ref; two.w = (int)w; two.h = (int)hi; two.keep[0] = rt_rf32(G_MEM, cam + 0x11c); two.keep[1] = rt_rf32(G_MEM, cam + 0x120); two.keep[2] = rt_rf32(G_MEM, cam + 0x124);
            uint32_t o = eng + WORLD_END, vt = rt_r32(G_MEM, o); if (!world_end_was) { world_end_was = rt_r32(G_MEM, vt); rt_w32(G_MEM, vt, w32_thunk_register("view!world end", world_end)); }
            half(c, 0, rt_r32(G_MEM, eng + 0xc0)); two.on = 1; s = two.s[0];
        }
    }
    shared_was = all; V = cams;
    if (logging()) {
        static double said; static int n; n++;
        if (now - said > 1) {
            LOG("view %d%s: at %.2f %.2f %.2f, looks %.2f %.2f %.2f, out %.2f, eyes %.2f, far %.1f, field %.2f rad, %d pieces of ground, %d frames\n", V->view, split ? " split" : shared ? " shared" : "", s.at.x, s.at.y, s.at.z, s.dir.x, s.dir.y, s.dir.z, V->out, V->eyes, s.far, rt_rf32(G_MEM, cam + 0x124), ngrown, n);
            if (split) LOG("split %.2f: %.1f m apart, player 2's: view %d at %.2f %.2f %.2f, looks %.2f %.2f %.2f, far %.1f\n", halves.blend, apart_now(c), cams[halves_who(1)].view, two.s[1].at.x, two.s[1].at.y, two.s[1].at.z, two.s[1].dir.x, two.s[1].dir.y, two.s[1].dir.z, two.s[1].far);
            said = now; n = 0;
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
    unhide(c); if (split_dx) { whole(c); two.on = 0; }                /* (the frame ended without its second half) */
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
