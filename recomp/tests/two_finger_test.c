/* Two-finger slides: sideways turns, forward and back zooms (host/two_finger.h).
 * clang -Irecomp/host recomp/tests/two_finger_test.c -o /tmp/tf && /tmp/tf */
#include <stdio.h>
#include "two_finger.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAILED line %d: %s\n", __LINE__, #c); fails++; } } while (0)
static double turned, zoomed;
static void slide(TwoFinger *t, int began, int n, double x, double y)
{
    for (int k = 0; k < n; k++) {
        double dx = x, dy = y; int w = two_finger(t, began && !k, &dx, &dy);
        if (w == TF_TURN) turned += dx; else if (w == TF_ZOOM) zoomed += dy;
    }
}
#define NEAR(a, b) (fabs((a) - (b)) < 1e-9)
int main(void)
{
    TwoFinger t;
    turned = zoomed = 0; slide(&t, 1, 40, 5, 0); CHECK(NEAR(turned, 200) && zoomed == 0);            /* sideways: every point counts */
    turned = zoomed = 0; slide(&t, 1, 40, 0, -5); CHECK(turned == 0 && NEAR(zoomed, -200));          /* forward and back likewise */
    turned = zoomed = 0; slide(&t, 1, 40, 1, 0); CHECK(NEAR(turned, 40) && zoomed == 0);             /* a slow one, held back at first */
    turned = zoomed = 0; slide(&t, 1, 100, 0.25, 0); CHECK(NEAR(turned, 25) && zoomed == 0);         /* slower still, less than a point at a time */
    turned = zoomed = 0; slide(&t, 1, 100, 0, 0.25); CHECK(turned == 0 && NEAR(zoomed, 25));
    turned = zoomed = 0; slide(&t, 1, 40, 2, 5); CHECK(turned == 0 && NEAR(zoomed, 200));            /* a crooked zoom doesn't turn */
    turned = zoomed = 0; slide(&t, 1, 40, -5, 2); CHECK(NEAR(turned, -200) && zoomed == 0);          /* a crooked turn doesn't zoom */
    turned = zoomed = 0; slide(&t, 1, 1, 1, 0); CHECK(turned == 0 && zoomed == 0);                   /* resting fingers do nothing */
    turned = zoomed = 0; slide(&t, 1, 20, 0, 5); slide(&t, 0, 20, 5, 0); CHECK(NEAR(zoomed, 100) && turned > 50);   /* round the corner without lifting */
    turned = zoomed = 0; slide(&t, 1, 20, 5, 0); slide(&t, 1, 20, 0, 5); CHECK(NEAR(turned, 100) && NEAR(zoomed, 100));   /* lifted between: decided afresh */
    printf(fails ? "two_finger_test: %d failed\n" : "two_finger_test: all passed\n", fails); return fails != 0;
}
