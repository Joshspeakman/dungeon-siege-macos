/* The camera follows evenly.
 *
 * The game's camera eases after what it follows by leaning on the average of its own last 20 places
 * (SiegeCamera +0x1bc, a list of {place, target, time}, newest first). It adds a place when 1/60 s has passed since the
 * last one (0x661a53). On a screen that draws every 1/60 s that is a coin toss each frame, and at 120 frames a second it
 * is every second or third frame, so the average, and the view with it, moves in uneven steps: 46 mm one frame, 85 the
 * next, behind a character walking an even 75.
 *
 * Here the camera's place is noted every frame, and before the game takes the average (CameraAgent::Update, right after
 * WorldTime::Update) the list is filled in from the notes at exactly even times, 1/60 s apart, ending with the last frame.
 * The average covers the same stretch of time as before and moves a little every frame. When the game empties or rewrites
 * the list (a cut, a new area), the notes start again from what it holds.
 *
 * The other part of the camera's place is where the one it follows stands: the party's own Go, which comes after its
 * members. The game notes that place after a frame is drawn and uses it in the next, when everyone has already walked on:
 * the camera's step is as long as the last frame was and the characters' as long as this one is. Frames are never all
 * equally long, so the characters hopped to and fro on the screen, and at 120 frames a second that is seen as a second
 * image of them. So once the party has taken this frame's step (GoParty::Update) the noted place is moved along with it,
 * and every note in the list carries the time of the frame it was drawn in. DS_STOCK_CAMERA=1 keeps the game's own. */
#include "view.h"

#define STEP 0.01667                                                  /* the game's constant (0x726758) */
enum { NOTES = 64, PLACES = 20 };
typedef struct { float x, y, z; uint32_t node; } Place;               /* a SiegePos */
typedef struct { double t; Place at[2]; } Note;                       /* the camera and what it looks at */
static Note notes[NOTES]; static int nnotes;                          /* oldest first */
static Place wrote[PLACES][2]; static int nwrote; static uint32_t first_node, last_cam;

static struct { uint32_t go, agent, tick; Place at; } led; static uint32_t tick;   /* the one the camera follows, the UICamera, and where it stood when that noted its place */
void pad_hold(Ctx *c);                                                 /* pad.c */
static int stock(void) { static int v = -1; if (v < 0) v = getenv("DS_STOCK_CAMERA") != 0; return v; }
static double fine_s(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9; }
static void to_ref(Ctx *c, uint32_t eng, const Place *p, uint32_t ref, float out[3])   /* a place in the space of the node `ref` */
{
    if (p->node == ref) { out[0] = p->x; out[1] = p->y; out[2] = p->z; return; }
    uint32_t esp = c->esp; c->esp -= 48; uint32_t b = c->esp; Place zero = {0, 0, 0, ref};
    memcpy(GP(b + 16), &zero, 16); memcpy(GP(b + 32), p, 16);
    uint32_t a[3] = {b, b + 16, b + 32}; w32_callback(c, 0x678e0eu, 3, a);   /* GetSiegeDifference(out, a, b) = b - a, in the followed node's space */
    memcpy(out, GP(b), 12); c->esp = esp; (void)eng;
}
static void note(double t, uint32_t cam)
{
    if (nnotes && !(t > notes[nnotes - 1].t)) return;
    if (nnotes == NOTES) memmove(notes, notes + 1, sizeof *notes * --nnotes);
    Note *n = &notes[nnotes++]; n->t = t; memcpy(n->at, GP(cam + 0x128), 32);
}
static void even(Ctx *c)
{
    uint32_t eng = rt_r32(G_MEM, 0x7a05fcu), cam = eng ? rt_r32(G_MEM, eng + 0x3c) : 0, refp = eng ? rt_r32(G_MEM, eng + 0x38) : 0;
    uint32_t end = cam && refp ? rt_r32(G_MEM, cam + 0x1c0) : 0, ref = end ? rt_r32(G_MEM, refp) : 0; int n = end ? (int)rt_r32(G_MEM, cam + 0x1c4) : 0;
    if (!ref || ref == rt_r32(G_MEM, 0x7a687cu) || n < 2 || n > PLACES + 1) { nnotes = nwrote = 0; return; }
    uint32_t e[PLACES + 1], p = rt_r32(G_MEM, end); int k = 0; for (; k < n && p != end; k++) { e[k] = p; p = rt_r32(G_MEM, p); }
    if (k != n || p != end) { nnotes = nwrote = 0; return; }
    /* is it still what was written last frame, but for one the game has added in front? */
    int added = e[0] != first_node, same = nnotes && cam == last_cam && n >= nwrote && n <= nwrote + added;
    for (int i = 0; same && i < nwrote && i + added < n; i++) same = !memcmp(GP(e[i + added] + 8), wrote[i], 32);
    static double drawn; double now = fine_s(), then = now - drawn < 0.25 ? drawn : now - STEP; drawn = now;   /* then: the last frame's time, whose place the camera still has */
    if (!same) {                                                      /* the game's own list: take it as it is */
        nnotes = 0; for (int i = n; i-- > 0;) { if (nnotes == NOTES) break; notes[nnotes].t = then - i * STEP; memcpy(notes[nnotes++].at, GP(e[i] + 8), 32); }
    } else note(then, cam);
    static float w[NOTES][2][3]; for (int i = 0; i < nnotes; i++) for (int s = 0; s < 2; s++) to_ref(c, eng, &notes[i].at[s], ref, w[i][s]);
    double t0; memcpy(&t0, GP(e[0] + 0x28), 8); nwrote = 0;
    for (int i = 0, j = nnotes - 1; i < n && i < PLACES; i++) {
        double t = now - i * STEP; while (j > 0 && notes[j].t > t) j--;
        int m = j + 1 < nnotes ? j + 1 : j; double span = notes[m].t - notes[j].t, f = span > 0 ? (t - notes[j].t) / span : 0; f = f < 0 ? 0 : f > 1 ? 1 : f;
        for (int s = 0; s < 2; s++) {
            Place q = {(float)(w[j][s][0] + (w[m][s][0] - w[j][s][0]) * f), (float)(w[j][s][1] + (w[m][s][1] - w[j][s][1]) * f), (float)(w[j][s][2] + (w[m][s][2] - w[j][s][2]) * f), ref};
            memcpy(GP(e[i] + 8 + 16 * (uint32_t)s), &q, 16); wrote[i][s] = q;
        }
        double ti = t0 - i * STEP; memcpy(GP(e[i] + 0x28), &ti, 8); nwrote++;
    }
    first_node = e[0]; last_cam = cam;
}
/* UICamera::Update at 0x47f761 (this = ebx): it has just read where the Go it follows ([ebp-0x30]) stands */
void camera_noted(Ctx *c)
{
    uint32_t go = rt_r32(G_MEM, c->ebp - 0x30u), pl = go ? rt_r32(G_MEM, go + 0x40) : 0; led.go = 0;
    if (stock() || !pl || rt_r32(G_MEM, c->ebx) == 7) return;          /* 7: a camera that only comes along at a distance */
    led.go = go; led.agent = c->ebx; led.tick = tick; memcpy(&led.at, GP(pl + 0x14), 16);
}
/* it has taken this frame's step: so does the place the camera is about to go by */
static void lead(Ctx *c)
{
    uint32_t eng = rt_r32(G_MEM, 0x7a05fcu), refp = eng ? rt_r32(G_MEM, eng + 0x38) : 0, ref = refp ? rt_r32(G_MEM, refp) : 0, none = rt_r32(G_MEM, 0x7a687cu);
    uint32_t pl = rt_r32(G_MEM, led.go + 0x40), agent = rt_r32(G_MEM, 0x7a05bcu); Place here, p[2]; if (!ref || ref == none || !pl || !agent) return;
    memcpy(&here, GP(pl + 0x14), 16); memcpy(p, GP(led.agent + 8), 32);   /* what it looks at, and the camera: as UICamera submitted them */
    if (!memcmp(&here, &led.at, 16) || here.node == none || led.at.node == none || p[0].node == none || p[1].node == none) return;
    uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, top = c->top, esp = c->esp; float a[3], b[3], d[3], q[3];
    to_ref(c, eng, &led.at, ref, a); to_ref(c, eng, &here, ref, b); for (int k = 0; k < 3; k++) d[k] = b[k] - a[k];
    if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < 4) {                /* further: it was put somewhere else, and the camera goes there its own way */
        for (int s = 0; s < 2; s++) { to_ref(c, eng, &p[s], ref, q); p[s] = (Place){q[0] + d[0], q[1] + d[1], q[2] + d[2], ref}; }
        c->esp -= 32; uint32_t arg[2] = {gpstr(c, "ui_trackpos"), c->esp}; memcpy(GP(arg[1]), p, 32);
        ext_thiscall(c, 0x5946d8u, agent, 2, arg);                    /* CameraAgent::SubmitCameraPosition(name, place) */
    }
    c->esp = esp; c->eax = eax; c->ecx = ecx; c->edx = edx; c->top = top;
}
/* GoParty::Update(float), through its place in the class's table of virtual functions */
#define PARTY_UPDATE 0x556c52u
#define PARTY_UPDATE_AT 0x724370u
static void party_update(Ctx *c)
{
    uint32_t party = c->ecx, a = ARG(0), go = rt_r32(G_MEM, party + 4);
    pad_hold(c);                                                      /* everyone has walked: whoever an order put out of its place is put back before the party and the camera go by it, and before it is drawn */
    ext_thiscall(c, PARTY_UPDATE, party, 1, &a);
    if (go && go == led.go && tick - led.tick == 1) lead(c);
    c->esp += 8;
}
void heroes_frame(Ctx *c);                                            /* heroes.c */
void creator_portraits(Ctx *c);                                       /* creator.c */
void purses(void);                                                    /* returning.c */
void camera_even(Ctx *c)                                              /* at WorldTime::Update */
{
    view_frame(c); heroes_frame(c); purses(); creator_portraits(c);
    if (rt_r32(G_MEM, PARTY_UPDATE_AT) == PARTY_UPDATE) rt_w32(G_MEM, PARTY_UPDATE_AT, w32_thunk_register("camera!GoParty::Update", party_update));
    tick++; if (stock()) return;
    uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, top = c->top; even(c); c->eax = eax; c->ecx = ecx; c->edx = edx; c->top = top;
}
