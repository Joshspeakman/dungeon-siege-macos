/* Which way two fingers are sliding: sideways turns the camera, forward and back zooms (host/main.m scrollWheel:).
 * Fingers never slide perfectly straight, so a gesture is one or the other: the first few points decide, and it changes
 * only when the recent movement is clearly the other way. */
#ifndef TWO_FINGER_H
#define TWO_FINGER_H
#include <math.h>
#include <string.h>
enum { TF_UNDECIDED, TF_TURN, TF_ZOOM };
typedef struct { double heldx, heldy, recentx, recenty; int way; } TwoFinger;
/* one movement of dx, dy points; began: the fingers have just touched. Returns the way, with *dx, *dy the points to act on
 * (those held back while undecided are handed over with the movement that decides) */
static int two_finger(TwoFinger *t, int began, double *dx, double *dy)
{
    if (began) memset(t, 0, sizeof *t);
    t->recentx = t->recentx * 0.8 + fabs(*dx); t->recenty = t->recenty * 0.8 + fabs(*dy);
    if (t->way == TF_UNDECIDED) {
        t->heldx += *dx; t->heldy += *dy;
        if (fabs(t->heldx) + fabs(t->heldy) < 4.0) return TF_UNDECIDED;      /* the distance covered, so that a slow slide counts too */
        t->way = fabs(t->heldx) > fabs(t->heldy) ? TF_TURN : TF_ZOOM; *dx = t->heldx; *dy = t->heldy;
    } else if (t->way == TF_ZOOM && t->recentx > 3.0 * t->recenty) t->way = TF_TURN;
    else if (t->way == TF_TURN && t->recenty > 3.0 * t->recentx) t->way = TF_ZOOM;
    return t->way;
}
#endif
