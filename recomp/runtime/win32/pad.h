/* A game controller in the ordinary game. The host (host/controller.h) reads it: menus and windows are played through the
 * keyboard and mouse; walking (pad.c), fighting and everything else in the world (play.c) and the camera (view.c) on the
 * game's thread. */
#ifndef PAD_H
#define PAD_H
#include <stdint.h>
enum { PAD_A = 1, PAD_B = 2, PAD_X = 4, PAD_Y = 8, PAD_LB = 0x10, PAD_RB = 0x20, PAD_UP = 0x40, PAD_DOWN = 0x80, PAD_LEFT = 0x100,
       PAD_RIGHT = 0x200, PAD_MENU = 0x400, PAD_VIEW = 0x800, PAD_LS = 0x1000, PAD_RS = 0x2000, PAD_LT = 0x4000, PAD_RT = 0x8000 };
enum { PLAYERS = 4 };       /* at one screen, each with a controller and a character of the party; the first has the camera, the windows and the game's own selection */
typedef struct {
    int joined;             /* host: this controller plays (the first one always does) */
    float x, y;             /* host: the walking stick, -1..1, y up; 0 while it moves the pointer */
    uint32_t press[16];     /* host: how often each button (bit k of PAD_*) has gone down in the world or with the orders open */
    uint32_t held;          /* host: the buttons that are down */
    float turn, look, zoom; /* host: another player's right stick in their half of the screen, as PadState's are the first one's */
    int pulling;            /* host: the right stick is held in and the walking stick moves the camera: to or away from the hero, */
    float pull;             /*       -1 (away) .. 1 (nearer); x and y are 0 meanwhile */
    int view;               /* game: their camera, as PadState.view */
    float leaving;          /* host: Menu is held to drop out, 0..1 of the way there; 0: it isn't */
} PadPlayer;
enum { SHOCKS = 16 };
typedef struct {            /* what a player's hands feel (rumble.c): the last SHOCKS of them, the newest at n - 1 */
    uint32_t n; struct { float power, sharp, time; } s[SHOCKS];   /* 0..1; 0 a thud, 1 a click; seconds until it has faded */
} PadShocks;
typedef struct {
    int connected;          /* host: a controller is there; 0 = nothing on the game's side runs */
    int hands;              /* host: it was used last, not the mouse: no pointer in the world, and the target is marked */
    PadPlayer p[PLAYERS];
    int players;            /* host: how many of them play */
    int promote;            /* host: the first one's controller is gone, and this player's (1..) is the first one's now; the game clears it */
    uint32_t refused;       /* game: bit k: there is no character for player k; the host clears it, and the player with it */
    int hello;              /* host: one more for every controller that is there and could join */
    uint32_t want_inventory;/* game: one more each time the host is to press the inventory key */
    float zoom;             /* host: the right stick up and down in the game's own view, -1 (out) .. 1 (in); hooks.c camera_zoom */
    float look;             /* host: the same in the other two views: -1 (down) .. 1 (up); view.c */
    float turn;             /* host: the right stick to the side in the world: the player turns the camera (it goes through w32_camera_turn) */
    int pointer;            /* host: LB is held in the world: the right stick moves the pointer, A and X click */
    float at_x, at_y;       /* game: where the pointer is, -1..1, y up */
    float point_x, point_y; /* host: either stick while the orders are open */
    int in_game;            /* game: 0 outside the world, 1 walking about, 2 a game window (inventory, shop, options...) is open, 3 paused, 4 the orders are open, or a character is being made */
    uint8_t typed[32];      /* host: what is typed while a character is made: letters (Windows-1252), 1-4 the arrow keys up, down, left, right, 8, 13, 27 */
    uint32_t typed_n;       /* host: how many so far */
    int stops;              /* game: how many things there are to point at in the menu or window that is open (menus.c); the D-pad goes from one to the next */
    uint32_t nav[4];        /* host: how often the D-pad was pressed for that: up, down, left, right */
    uint32_t clicked;       /* host: how often A was pressed in a menu or window: on a text box that opens the keyboard on the screen (keys.c) */
    int by;                 /* host: the player who pressed A last */
    uint32_t keyed[16];     /* host: while that keyboard is open, how often each button of the player who has it has gone down. Nobody's buttons do anything else then */
    uint32_t marks;         /* host: one more each time View is pressed twice: the rings under the players go, or come back (play.c) */
    int marks_by;           /* host: whose View it was */
    uint32_t to;            /* game: one more each time the pointer is to be moved by by_x, by_y (game pixels) */
    int by_x, by_y;
    int trades;             /* game: a shop is open: Y buys and sells */
    int lists;              /* game: the open window may hold a list (journal, load and save, options): the triggers scroll it */
    int view;               /* game: the camera, 0 the game's own, 1 over the shoulder, 2 the hero's eyes */
    int split;              /* game: two players have half a screen each, the first one the left (1) or the right (2): every right stick is its player's own */
    PadShocks shocks[PLAYERS];   /* game */
    float ground;           /* game: how much the ground shakes, 0..1, for everybody */
    double seen;            /* game: when in_game was last written (CLOCK_MONOTONIC seconds) */
} PadState;
extern volatile PadState pad_state;
/* The window for a new character (creator.c): its rows, and its measures in the game's points. The character is drawn by the
 * game in the box, the window round it by the host, so both have to know where it is: the middle of either is the middle of the
 * screen, where the engine puts a smaller picture. */
enum { MAKE_WHO, MAKE_HEAD, MAKE_SKIN, MAKE_HAIR, MAKE_SHIRT, MAKE_PANTS, MAKE_NAMED, MAKE_ACCEPT, MAKE_CANCEL, MAKE_ROWS };
enum { MAKE_NAME = 14, MAKE_W = 720, MAKE_H = 292, MAKE_BOX_X = 230, MAKE_BOX_Y = 56, MAKE_BOX_W = 260, MAKE_BOX_H = 180 };
/* The keyboard on the screen (keys.c): four rows of keys, the letters in Windows-1252, a space is no key; under them the row of KEY_CAPITALS.. */
enum { KEYS_LETTERS, KEYS_SIGNS, KEYS_ACCENTS, KEYS_NUMBERS, KEYS_PAGES };
enum { KEY_ROWS = 4, KEY_COLS = 10, KEYS_TEXT = 90 };
enum { KEY_CAPITALS, KEY_PAGE, KEY_SPACE, KEY_DELETE, KEY_DONE, KEY_ACTIONS };   /* each under two keys */
static const char keys_rows[KEYS_PAGES][KEY_ROWS][KEY_COLS + 1] __attribute__((unused)) = {
    {"1234567890", "qwertyuiop", "asdfghjkl'", "zxcvbnm-.,"},
    {"!?.,:;'\"&@", "()[]{}<>/\\", "+-*=_%#$^~", "`|\xa2\xa3\xa7\xb0\xbf\xa1\xab\xbb"},
    {"\xe0\xe1\xe2\xe3\xe4\xe5\xe6\xe7\xe8\xe9", "\xea\xeb\xec\xed\xee\xef\xf1\xf2\xf3\xf4", "\xf5\xf6\xf8\xf9\xfa\xfb\xfc\xfd\xff\xdf", "   \x9c\x9a\xf0\xfe   "},
    {"   123    ", "   456    ", "   789    ", "   .0:    "}};
typedef struct {
    int open, player;       /* whose */
    char title[32], text[KEYS_TEXT + 2];
    int caret, given;       /* before which letter; the text was suggested, and the first letter takes its place */
    int row, col, page, caps, next;   /* next: the page that comes after this one */
    uint32_t idle;          /* bit k: KEY_CAPITALS + k does nothing in this box */
    uint8_t off[KEY_ROWS * KEY_COLS];   /* the box doesn't take this one */
    int middle, top, bottom;   /* where the box is, in game pixels; 0: it is the new character's name */
} PadKeys;
/* What the host draws over the game for the controller (host/pad_hud.h), written on the game's thread (play.c) */
enum { ORDERS = 10 };       /* three ways to move, three to fight, four to pick a target; clockwise from the upper left */
typedef struct {
    uint32_t seq;           /* one more after every change of what follows */
    char say[96];           /* a short message, shown until say_until (CLOCK_MONOTONIC seconds) */
    double say_until;
    struct {
        char target[64];    /* whom or what the hero is about to go for, "": nobody */
        int foe;            /* it is an enemy; */
        float life;         /* how much life it has left, 0..1 */
        int down;           /* the character is dead, and A brings it back as a ghost (multiplayer) */
    } p[PLAYERS];
    int players;            /* bit k: player k has a character */
    int orders;             /* the orders are open */
    int at;                 /* the one the stick points at, -1: none */
    uint32_t set;           /* the ones that are in force (bit k) */
    char who[48];           /* whom they are for */
    int many;               /* there is a choice of whom */
    struct {                /* a character is being made: */
        int open, player;   /* for whom */
        int row, left;      /* MAKE_*; of a row with two arrows the left one, not the right one */
        uint32_t rows;      /* the rows where there is something to choose (bit k) */
        char name[MAKE_NAME + 2];
        char note[64];      /* why it can't be, in place of the help */
        int pick, saved, at, news;   /* a saved character is being picked: PICK_*, how many there are, which one; new ones are allowed */
    } make;
    PadKeys keys;           /* the keyboard on the screen is open */
} PadHud;
extern volatile PadHud pad_hud;
/* The saved characters of a multiplayer game (returning.c), for the same window: "Select Character" */
enum { PICK_NO, PICK_LIST, PICK_ACCEPT, PICK_NEW, PICK_CANCEL };   /* where one is in it */
enum { SAVED = 32, SKILLS = 4, FACE = 64 };
typedef struct {
    char name[40], kind[40]; int skill[SKILLS];   /* melee, ranged, nature and combat magic */
    int fits;               /* the world has no higher level for its characters */
    int w, h; uint32_t px[FACE * FACE];   /* the portrait, BGRA */
} PadSaved;
extern volatile PadSaved pad_saved[SAVED];
#endif
