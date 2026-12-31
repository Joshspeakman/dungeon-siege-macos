#include "view.h"
void play_frame(Ctx *c, int state)
{
    static uint32_t seen[16]; (void)c; (void)state;
    if (pad_state.press[13] != seen[13]) { seen[13] = pad_state.press[13]; pad_state.view = view_next(); }
}
