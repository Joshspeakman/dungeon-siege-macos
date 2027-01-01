/* fnsave and frstor: the control word, the registers and the top of the stack come back as they were, and the processor
 * is reset in between. The game's maths library saves and restores this way inside pow(); a control word that came back
 * with its exceptions switched on closed the game at the next odd sound value (c0000090). */
#include "rt.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
uint8_t *rt_test_mem(void);
int main(void)
{
    assert(rt_test_mem());
    const uint32_t a = 0x300000; static const uint32_t cw[] = {0x27f, 0x37f, 0x7f, 0xc7f, 0x240, 0x1372};
    for (unsigned n = 0; n < sizeof cw / sizeof *cw; n++) for (uint32_t top = 0; top < 8; top++) {
        Ctx c = {.top = top}; rt_fcw_set(&c, cw[n]); c.fsw = 0x4100;
        for (int k = 0; k < 8; k++) c.st[k] = k - 3.25;
        Ctx was = c;
        rt_fnsave(&c, a);
        assert((rt_r32(G_MEM, a) & 0xffff) == cw[n]);                                  /* saved as it was */
        assert(c.fcw == 0x37f && c.fsw == 0 && c.top == 0);                            /* then reset: everything masked */
        for (int k = 0; k < 8; k++) c.st[k] = NAN;
        rt_frstor(&c, a);
        assert(c.fcw == cw[n] && c.top == top && (c.fsw & 0x4700) == 0x4100);
        for (int k = 0; k < 8; k++) assert(c.st[k] == was.st[k]);
        rt_fnstenv(&c, a + 0x100);                                                     /* fnstenv keeps it too, and masks */
        assert((rt_r32(G_MEM, a + 0x100) & 0xffff) == cw[n] && c.fcw == (cw[n] | 0x3f));
        rt_fldenv(&c, a + 0x100); assert(c.fcw == cw[n] && c.top == top);
    }
    puts("fnsave/frstor: control word, registers and stack top come back"); return 0;
}
