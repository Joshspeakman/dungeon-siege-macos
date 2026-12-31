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
 * the list (a cut, a new area), the notes start again from what it holds. DS_STOCK_CAMERA=1 keeps the game's own. */
#include "w32.h"
#include "ext.h"
#include <math.h>
#include <time.h>

#define STEP 0.01667                                                  /* the game's constant (0x726758) */
enum { NOTES = 64, PLACES = 20 };
typedef struct { float x, y, z; uint32_t node; } Place;               /* a SiegePos */
typedef struct { double t; Place at[2]; } Note;                       /* the camera and what it looks at */
static Note notes[NOTES]; static int nnotes;                          /* oldest first */
static Place wrote[PLACES][2]; static int nwrote; static uint32_t first_node, last_cam;

static double now_s(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9; }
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
    double now = now_s();
    if (!same) {                                                      /* the game's own list: take it as it is */
        nnotes = 0; for (int i = n; i-- > 0;) { if (nnotes == NOTES) break; notes[nnotes].t = now - i * STEP; memcpy(notes[nnotes++].at, GP(e[i] + 8), 32); }
    } else note(now, cam);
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
void camera_even(Ctx *c)                                              /* at WorldTime::Update */
{
    static int off = -1; if (off < 0) off = getenv("DS_STOCK_CAMERA") != 0; if (off) return;
    uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, top = c->top; even(c); c->eax = eax; c->ecx = ecx; c->edx = edx; c->top = top;
}
