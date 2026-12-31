/* A game controller in the ordinary game: the host (host/controller.h) reads it and plays most of it through the
 * keyboard and mouse; walking with the stick is done on the game's thread (pad.c). */
#ifndef PAD_H
#define PAD_H
#include <stdint.h>
enum { PAD_A = 1, PAD_B = 2, PAD_X = 4, PAD_Y = 8, PAD_LB = 0x10, PAD_RB = 0x20, PAD_UP = 0x40, PAD_DOWN = 0x80, PAD_LEFT = 0x100,
       PAD_RIGHT = 0x200, PAD_MENU = 0x400, PAD_VIEW = 0x800, PAD_LS = 0x1000, PAD_RS = 0x2000, PAD_LT = 0x4000, PAD_RT = 0x8000 };
typedef struct {
    int connected;          /* host: a controller is there; 0 = nothing in pad.c runs */
    float x, y;             /* host: the walking stick, -1..1, y up; 0 while it moves the pointer */
    float zoom;             /* host: the triggers in the world, -1 (out) .. 1 (in); hooks.c camera_zoom */
    uint32_t clicks;        /* host: counts A pressed in the world (an order at the pointer) */
    int in_game;            /* game: 0 outside the world, 1 walking about, 2 a game window (inventory, shop, options...) is open, 3 paused */
    int lists;              /* game: the open window may hold a list (journal, load and save, options): the triggers scroll it */
    double seen;            /* game: when in_game was last written (CLOCK_MONOTONIC seconds) */
} PadState;
extern volatile PadState pad_state;
#endif
