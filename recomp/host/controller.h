// Game controller (included by main.m after its input functions). Menus and windows are played through the keyboard and
// mouse paths the game already reads; what happens in the world is done on the game's thread: walking (runtime/win32/pad.c),
// fighting, spells, targets and orders (play.c), the camera (view.c).
//
//                in the world                            with a game window open, paused   front end and menus
//   left stick   walk                                     pointer                          pointer
//   right stick  the camera: turn, and zoom or look       pointer                          pointer
//   A            attack, talk, open, pick up; held: aim   left click                       left click
//   B            melee or ranged weapon                   Escape                           Escape
//   X, Y         first spell, second spell                X: right click; Y: buy, sell     X: right click
//   LB, RB       previous, next target                    previous, next character
//   LB held      the right stick moves the pointer, A and X click
//   LT, RT       health potion, mana potion               zoom; scroll in windows with lists
//   D-pad        left, right: previous, next character    to the next button, line, item    the same
//                up: the party's stance; held: orders     that way (runtime/win32/menus.c)
//                down: collect loot
//   L3           map                                      the same
//   R3           next view; held: the whole party, and back to the one hero; held, with the left stick: the camera's distance
//   Menu         pause; held: the game's menu             the same                         Escape
//   View         inventory; twice: the rings under the players   inventory
//
// View and Menu act when they are let go, and not at all when they were down together: held 1.5 s, that quits (main.m
// quick_exit_watch). The game's commands are sent as the keys the player has bound to them (Keys/current.gas, else the
// defaults of config/input_bindings.gas); a command bound to nothing, or only with Ctrl, Alt or Shift, does nothing.
//
// More players: another controller joins in the world with A or Menu and gets a character of the party that nobody plays.
// Its Menu, held for 1.5 s, drops out again, with a bar on the screen that fills meanwhile (pad_hud.h), and so does switching it off. In the world it has the buttons above for its own character;
// two have half the screen and a camera each when they part or pick different views, three and four share one picture (view.c), and in windows and menus all the controllers move the one pointer.
//
// Rumble: runtime/win32/rumble.c says what is felt, rumble.h plays it.
//
// The controllers are read 250 times a second on the main thread, where the keyboard and mouse come in too, and only
// while one is connected. DS_CONTROLLER=0 (the launch window's Controller row) turns all of it off. Test mode: the
// script commands "stick:x,y", "rstick:x,y" (percent, y up) and "pad:buttons,frames" (PAD_* bits) stand in for one;
// with a b, c or d after the word (stickb:...) for a second, third and fourth, and "unplug:2" takes the second away.

static struct { float lx, ly, rx, ry; uint32_t pad; int there; } test_in[PLAYERS]; static int test_pad_used;   // written by script_tick
static char pad_keys[1300];                            // the player's key bindings
static dispatch_source_t pad_timer;

static int controller_on(void) { static int v = -1; if (v < 0) { const char *e = getenv("DS_CONTROLLER"); v = !e || strcmp(e, "0"); } return v; }

static int pad_vk(const char *n)                       // a key's name in the game's binding files (without key_) -> its VK
{
    static const struct { const char *n; int vk; } t[] = {{"comma", 0xbc}, {"period", 0xbe}, {"space", 0x20}, {"tab", 0x09}, {"escape", 0x1b}, {"return", 0x0d}, {"pause", 0x13},
        {"left", 0x25}, {"up", 0x26}, {"right", 0x27}, {"down", 0x28}, {"minus", 0xbd}, {"equals", 0xbb}, {"slash", 0xbf}, {"semicolon", 0xba}, {"apostrophe", 0xde},
        {"lbracket", 0xdb}, {"rbracket", 0xdd}, {"backslash", 0xdc}, {"grave", 0xc0}, {"back", 0x08}, {"insert", 0x2d}, {"delete", 0x2e}, {"home", 0x24}, {"end", 0x23},
        {"pageup", 0x21}, {"pagedown", 0x22}, {"multiply", 0x6a}, {"add", 0x6b}, {"subtract", 0x6d}, {"decimal", 0x6e}, {"divide", 0x6f}};
    int k;
    if (n[0] && !n[1]) return toupper((unsigned char)n[0]);
    if (sscanf(n, "f%d", &k) == 1 && k >= 1 && k <= 24) return 0x6f + k;
    if (sscanf(n, "numpad%d", &k) == 1 && k >= 0 && k <= 9) return 0x60 + k;
    for (size_t i = 0; i < sizeof t / sizeof *t; i++) if (!strcmp(t[i].n, n)) return t[i].vk;
    return 0;
}
static int pad_binding(const char *cmd, int dflt)      // the key for one of the game's commands; the file is read again when it changed
{
    static char *text; static struct timespec read_at; struct stat st;
    if (stat(pad_keys, &st)) { free(text); text = 0; read_at.tv_sec = 0; return dflt; }
    if (!text || st.st_mtimespec.tv_sec != read_at.tv_sec || st.st_mtimespec.tv_nsec != read_at.tv_nsec) {
        FILE *f = fopen(pad_keys, "r"); if (!f) return dflt;
        free(text); text = calloc(1, (size_t)st.st_size + 1); if (text) fread(text, 1, (size_t)st.st_size, f);
        fclose(f); read_at = st.st_mtimespec; if (!text) return dflt;
    }
    if (!strchr(text, '[')) return dflt;
    char tag[80]; int n = snprintf(tag, sizeof tag, "[%s]", cmd);
    for (const char *p = text; (p = strstr(p, tag)); p += n) {         // one block per key: [command] { input = key_h; qualifiers = key_down; }
        const char *end = strchr(p, '}'), *in = strstr(p, "input"); if (!end) break;
        char block[400], key[40] = ""; snprintf(block, sizeof block, "%.*s", (int)(end - p), p);
        if (!in || in > end || strstr(block + n, "control") || strstr(block + n, "alt") || strstr(block + n, "shift")) continue;
        if (sscanf(in, "input = key_%39[a-z0-9_]", key) == 1 && pad_vk(key)) return pad_vk(key);
    }
    return 0;
}
static void pad_key(int vk, int down)                   // through the keyboard's own path, as the key with that VK
{
    if (vk) for (uint16_t k = 0; k < 128; k++) if (keymap[k].vk == vk) { key_event(k, down, 0); return; }
}
static void pad_click(int right, int down)
{
    static double last[2]; double now = CACurrentMediaTime(); uint32_t bit = right ? 2 : 1, msg;
    if (down) { msg = right ? 0x204 : 0x201; if (now - last[right] < 0.35) { msg += 2; last[right] = 0; } else last[right] = now; buttons |= bit; }   // two quick presses: a double click
    else { msg = right ? 0x205 : 0x202; buttons &= ~bit; }
    w32_keys[bit] = down ? 0x80 : 0; post(msg, mk(), pos_lp());
}
static float pad_curve(float v) { float a = fabsf(v); if (a < 0.15f) return 0; a = (a - 0.15f) / 0.85f; return copysignf(a * a, v); }

enum { DO_NOTHING, DO_KEY, DO_CLICK, DO_RCLICK, DO_TRADE };
static struct { uint8_t what, vk; } pad_down[16];       // what each button is holding down (let go the same way, whatever opened since)
static void pad_press(int b, uint32_t bit, int state)
{
    static const struct { uint32_t b; const char *cmd; int vk; } cmds[] = {
        {PAD_LT, "party_heal_body_with_potions", 'H'}, {PAD_RT, "party_heal_magic_with_potions", 'M'}, {PAD_LEFT, "select_last_player", 0xbc},
        {PAD_RIGHT, "select_next_player", 0xbe}, {PAD_LB, "select_last_player", 0xbc}, {PAD_RB, "select_next_player", 0xbe}, {PAD_DOWN, "collect_loot", 'Z'},
        {PAD_LS, "toggle_mini_map", 0x09}, {PAD_MENU, "game_pause", 0x20}, {PAD_VIEW, "inventory", 'I'}};
    const uint32_t played = PAD_A | PAD_B | PAD_X | PAD_Y | PAD_LB | PAD_RB | PAD_UP | PAD_RS;   // by play.c in the world
    int vk = 0;
    const uint32_t own = pad_state.players > 1 ? PAD_LT | PAD_RT | PAD_LEFT | PAD_RIGHT | PAD_DOWN : 0;   // with others at the screen each does these for their own character
    int clicks = pad_state.pointer && (bit & (PAD_A | PAD_X));
    if (pad_hud.keys.open) { pad_state.keyed[b]++; return; }             // the keyboard on the screen is open (runtime/win32/keys.c)
    if (state == 4 || (state == 1 && (bit & (played | own)) && !clicks)) { pad_state.p[0].press[b]++; return; }
    if (state != 1 && pad_state.stops && (bit & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT))) { pad_state.nav[b - 6]++; return; }   // to the next thing in the menu that way (menus.c)
    if (bit == PAD_A) { pad_down[b].what = DO_CLICK; pad_click(0, 1); if (state != 1) pad_state.clicked++; return; }
    if (bit == PAD_X) { pad_down[b].what = DO_RCLICK; pad_click(1, 1); return; }
    if (bit == PAD_Y && state == 2 && pad_state.trades) { pad_down[b].what = DO_TRADE; pad_key(0x11, 1); pad_click(0, 1); return; }   // Ctrl and a click: bought, or sold, at once
    if ((bit & (PAD_LT | PAD_RT)) && state != 1) return;
    if ((bit & (PAD_LB | PAD_RB)) && state != 2) return;                 // (with a window open they show the next character's)
    if (bit == PAD_B || (bit == PAD_MENU && !state)) vk = 0x1b;
    else if (state) for (size_t k = 0; k < sizeof cmds / sizeof *cmds; k++) if (cmds[k].b == bit) vk = pad_binding(cmds[k].cmd, cmds[k].vk);
    if (vk) { pad_down[b].what = DO_KEY; pad_down[b].vk = (uint8_t)vk; pad_key(vk, 1); }
}
static void pad_release(int b)
{
    if (pad_down[b].what == DO_KEY) pad_key(pad_down[b].vk, 0);
    else if (pad_down[b].what) { pad_click(pad_down[b].what == DO_RCLICK, 0); if (pad_down[b].what == DO_TRADE) pad_key(0x11, 0); }
    pad_down[b].what = DO_NOTHING;
}
// The stick's pointer in the world. In the outer 2% of the screen the game turns the camera for as long as the pointer is
// there, so it stops short of that.
#define PAD_EDGE 0.97f
static float pad_px, pad_py; static double pad_moved;    // where it will be, -1..1, once the game has taken up what was sent
static void pad_point(double dx, double dy)             // in game pixels, y down
{
    uint32_t mw, mh; dsr_mode_size(&mw, &mh); if (!mw || !mh) return;
    double now = CACurrentMediaTime(); if (now - pad_moved > 0.1) { pad_px = pad_state.at_x; pad_py = pad_state.at_y; } pad_moved = now;
    float x = fmaxf(-PAD_EDGE, fminf(PAD_EDGE, pad_px + (float)(dx * 2 / mw))), y = fmaxf(-PAD_EDGE, fminf(PAD_EDGE, pad_py - (float)(dy * 2 / mh)));
    rel_motion((x - pad_px) * mw / 2, (pad_py - y) * mh / 2); pad_px = x; pad_py = y;
}
static void pad_middle(void) { float x = pad_state.split == 1 ? -0.5f : pad_state.split ? 0.5f : 0; uint32_t mw, mh; dsr_mode_size(&mw, &mh); pad_moved = 0; pad_point((x - pad_state.at_x) * mw / 2, pad_state.at_y * mh / 2); }   // of their half, when they have one
// ---------------------------------------------------------------- whose controller is which
typedef struct { GCController *gc; int test; } PadSource;   // a real one, or the test-th scripted one (1..)
typedef struct { float lx, ly, rx, ry; uint32_t raw; } PadIn;
static PadSource slots[PLAYERS];                         // each player's; [0]: the first player's
static struct { PadSource s; uint32_t prev; } spare[8];  // the ones nobody plays with
static uint32_t slot_prev[PLAYERS], slot_mask[PLAYERS];  // mask: buttons that were down when a window opened or closed: they count again once they are let go
static double slot_menu[PLAYERS], slot_used; static int nspare;   // used: when the first player's was
static struct { int vk; double at; } taps[4];            // keys pressed for a moment

static int pad_same(PadSource a, PadSource b) { return a.gc == b.gc && a.test == b.test; }
static int pad_there(PadSource a) { return a.gc || a.test; }
static int pad_sources(PadSource *out, int max)
{
    int n = 0; for (int i = 0; i < PLAYERS && n < max; i++) if (test_in[i].there) out[n++] = (PadSource){nil, i + 1};
    if (test_pad_used || getenv("DS_TEST")) return n;                       // a test is not for the controllers that happen to be on
    for (GCController *g in GCController.controllers) if (g.extendedGamepad && n < max) out[n++] = (PadSource){g, 0};
    return n;
}
static PadIn pad_read(PadSource s, uint32_t prev)
{
    PadIn in = {0}; float lt = 0, rt = 0; GCExtendedGamepad *g = s.gc.extendedGamepad;
    if (g && NSApp.active) {
        in.lx = g.leftThumbstick.xAxis.value; in.ly = g.leftThumbstick.yAxis.value; in.rx = g.rightThumbstick.xAxis.value; in.ry = g.rightThumbstick.yAxis.value;
        lt = g.leftTrigger.value; rt = g.rightTrigger.value;
        GCControllerButtonInput *b[] = {g.buttonA, g.buttonB, g.buttonX, g.buttonY, g.leftShoulder, g.rightShoulder, g.dpad.up, g.dpad.down, g.dpad.left, g.dpad.right,
                                        g.buttonMenu, g.buttonOptions, g.leftThumbstickButton, g.rightThumbstickButton};   // in the order of the PAD_* bits
        for (int k = 0; k < 14; k++) if (b[k].pressed) in.raw |= 1u << k;
    }
    if (s.test) {
        int k = s.test - 1; in.lx = test_in[k].lx; in.ly = test_in[k].ly; in.rx = test_in[k].rx; in.ry = test_in[k].ry; in.raw = test_in[k].pad & 0x3fff;
        lt = test_in[k].pad & PAD_LT ? 1 : 0; rt = test_in[k].pad & PAD_RT ? 1 : 0;
    }
    if (lt > (prev & PAD_LT ? 0.3f : 0.55f)) in.raw |= PAD_LT;           // a trigger is a button once it is pulled more than halfway
    if (rt > (prev & PAD_RT ? 0.3f : 0.55f)) in.raw |= PAD_RT;
    return in;
}
static void pad_tap(int vk) { for (int i = 0; vk && i < 4; i++) if (!taps[i].vk) { taps[i].vk = vk; taps[i].at = CACurrentMediaTime(); pad_key(vk, 1); return; } }
static void pad_count(void)
{
    int n = 1; for (int k = 0; k < PLAYERS; k++) { if (k) n += pad_state.p[k].joined != 0; if (slots[k].gc) slots[k].gc.playerIndex = (GCControllerPlayerIndex)k; }
    pad_state.p[0].joined = 1; pad_state.players = n;
}
// View in the world: the bags, but only once it is clear that it isn't pressed twice, which hides the rings under the players or shows them
static double view_at[PLAYERS]; static int view_second[PLAYERS];
static int pad_twice(int k) { if (!view_at[k]) return 0; view_at[k] = 0; pad_state.marks_by = k; pad_state.marks++; return 1; }
static int pad_once(int k, int state) { if (!view_at[k] || (state == 1 && CACurrentMediaTime() - view_at[k] < 0.28)) return 0; view_at[k] = 0; return state == 1; }
static void pad_leave(int k)
{
    pad_state.p[k].leaving = 0; view_at[k] = 0;
    slots[k] = (PadSource){0}; pad_state.p[k].joined = 0; pad_state.p[k].x = pad_state.p[k].y = 0; pad_state.p[k].held = 0; slot_prev[k] = slot_mask[k] = 0; slot_menu[k] = 0; pad_count();
    fprintf(stderr, "host: player %d leaves\n", k + 1);
}
static void pad_sort(void)                               // which controllers are there, and who has them
{
    PadSource have[8]; int n = pad_sources(have, 8);
    for (int k = PLAYERS; k-- > 0;) {
        int there = 0; for (int i = 0; i < n; i++) there |= pad_same(have[i], slots[k]);
        if (there || !pad_there(slots[k])) continue;
        if (k) { pad_leave(k); continue; }
        int next = 0; for (int j = PLAYERS; j-- > 1;) if (pad_state.p[j].joined) next = j;
        slots[0] = (PadSource){0}; slot_mask[0] = ~0u;
        if (next) { PadSource s = slots[next]; pad_leave(next); slots[0] = s; pad_state.promote = next; fprintf(stderr, "host: player %d goes on as the first\n", next + 1); }
    }
    int m = 0;
    for (int i = 0; i < n; i++) {
        int used = 0; for (int k = 0; k < PLAYERS; k++) used |= pad_same(have[i], slots[k]);
        if (used) continue;
        if (!pad_there(slots[0])) { slots[0] = have[i]; slot_mask[0] = ~0u; continue; }
        uint32_t prev = ~0u; for (int j = 0; j < nspare; j++) if (pad_same(spare[j].s, have[i])) prev = spare[j].prev;
        spare[m].s = have[i]; spare[m++].prev = prev;
    }
    if (m > nspare) pad_state.hello++;
    for (int j = m; j < 8; j++) spare[j].s = (PadSource){0};
    nspare = m; pad_count();
}
static void pad_joins(int state)                         // a controller nobody plays with is picked up
{
    for (int i = 0; i < nspare; i++) {
        PadIn in = pad_read(spare[i].s, spare[i].prev); uint32_t hit = in.raw & ~spare[i].prev; spare[i].prev = in.raw; PadSource s = spare[i].s;
        int moved = hit || fabsf(in.lx) > 0.5f || fabsf(in.ly) > 0.5f;
        if (pad_state.players == 1 && (!state || (moved && !(hit & (PAD_A | PAD_MENU)) && CACurrentMediaTime() - slot_used > 20))) {   // no game yet, or the first player's lies there unused: it is the first player's now
            if (!moved) continue;
            slots[0] = s; slot_mask[0] = 0; pad_sort(); return;
        }
        if (!state || !(hit & (PAD_A | PAD_MENU))) continue;
        for (int k = 1; k < PLAYERS; k++) if (!pad_there(slots[k])) {
            slots[k] = s; slot_prev[k] = in.raw; slot_mask[k] = in.raw; slot_menu[k] = 0; pad_state.p[k].joined = 1; fprintf(stderr, "host: player %d joins\n", k + 1); pad_sort(); return;
        }
    }
}
// The right stick held in makes the left one the camera's distance: over the shoulder, and in the game's own view (a zoom).
// A walking stick that was pushed before goes on walking for a moment, so that a press in passing still changes the view, and
// after it the hero stands until the stick has been let go.
static void pad_pull(int k, uint32_t raw, int can, float *x, float *y)
{
    static struct { double at; int on, rest; } pulls[PLAYERS]; volatile PadPlayer *p = &pad_state.p[k]; double now = CACurrentMediaTime();
    if (!can) { pulls[k].at = 0; pulls[k].on = p->pulling = 0; p->pull = 0; return; }
    int in = (raw & PAD_RS) != 0, out = *x || *y;
    if (!in) { pulls[k].at = 0; if (!out) pulls[k].on = 0; }
    else {
        if (!pulls[k].at) { pulls[k].at = now; pulls[k].rest = 0; }
        if (!out) pulls[k].rest = 1;                                     // from its middle it is meant for the camera
        if (out && now - pulls[k].at > (pulls[k].rest ? 0.12 : 0.35)) pulls[k].on = 1;
    }
    p->pull = in && pulls[k].on ? pad_curve(*y) : 0; p->pulling = in && pulls[k].on;
    if (pulls[k].on || (in && pulls[k].rest)) *x = *y = 0;
}
// another player: in the world the buttons are counted for their character; elsewhere they add to the first player's
static void pad_other(int k, int state, int turned, PadIn *all)
{
    volatile PadPlayer *p = &pad_state.p[k]; PadIn in = pad_read(slots[k], slot_prev[k]); double now = CACurrentMediaTime();
    uint32_t hit = in.raw & ~slot_prev[k], up = slot_prev[k] & ~in.raw; slot_prev[k] = in.raw; if (turned) slot_mask[k] |= in.raw;
    slot_mask[k] &= in.raw; float len = sqrtf(in.lx * in.lx + in.ly * in.ly), rlen = sqrtf(in.rx * in.rx + in.ry * in.ry);
    p->turn = p->look = p->zoom = 0; if (hit & PAD_A) pad_state.by = k;
    if (state != 1 && state != 3) slot_menu[k] = 0; else if (hit & PAD_MENU) slot_menu[k] = now;   // Menu: a pause when it is let go; held, they drop out
    if (in.raw & PAD_VIEW) { if (in.raw & PAD_MENU) { slot_menu[k] = view_at[k] = 0; view_second[k] = 1; } }
    float leaving = slot_menu[k] && (in.raw & PAD_MENU) ? (float)((now - slot_menu[k] - 0.3) / 1.2) : 0; p->leaving = leaving > 0 ? leaving : 0;
    if (leaving >= 1) { pad_leave(k); pad_sort(); return; }
    if ((up & PAD_MENU) && slot_menu[k]) { if (now - slot_menu[k] < 0.3) pad_tap(pad_binding("game_pause", 0x20)); slot_menu[k] = 0; }
    if (pad_once(k, state)) p->press[11]++;
    if (state != 1) {
        p->x = p->y = 0; pad_pull(k, 0, 0, NULL, NULL); p->held = 0; if (pad_hud.keys.open && pad_hud.keys.player != k) return;
        all->raw |= in.raw & ~slot_mask[k] & ~(state == 3 ? PAD_MENU : 0u);
        if (len > sqrtf(all->lx * all->lx + all->ly * all->ly)) { all->lx = in.lx; all->ly = in.ly; }
        if (rlen > sqrtf(all->rx * all->rx + all->ry * all->ry)) { all->rx = in.rx; all->ry = in.ry; }
        return;
    }
    float wx = len > 0.22f ? in.lx : 0, wy = len > 0.22f ? in.ly : 0; pad_pull(k, in.raw, pad_state.split && p->view != 2 && !(in.raw & PAD_A), &wx, &wy);
    p->held = in.raw; p->x = wx; p->y = wy;
    if (pad_state.split) {                                               // their own half of the screen, and their own camera
        float up = pad_curve(in.ry); p->turn = pad_curve(in.rx); p->look = p->view ? up : 0; p->zoom = p->view || fabsf(in.ry) < 1.3f * fabsf(in.rx) ? 0 : up; if (p->pulling && !p->view) p->zoom = p->pull;
    } else if (rlen > 0.22f && sqrtf(all->rx * all->rx + all->ry * all->ry) < 0.22f && !(all->raw & PAD_LB)) { all->rx = in.rx; all->ry = in.ry; }
    if (hit & PAD_VIEW) view_second[k] = (in.raw & PAD_MENU) || pad_twice(k);
    if ((up & PAD_VIEW) && !view_second[k]) view_at[k] = now;
    if (hit & PAD_LS) pad_tap(pad_binding("toggle_mini_map", 0x09));
    for (int b = 0; b < 16; b++) if ((hit >> b & 1) && !((1u << b) & (PAD_MENU | PAD_VIEW | PAD_LS))) p->press[b]++;
}
#include "rumble.h"
static void pad_tick(int here, double dt)
{
    static uint32_t prev, bags; static int was;
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    static int keys; int had = keys; keys = pad_hud.keys.open;           // the keyboard on the screen: as a panel of ours, and only for the one who opened it
    int state = keys ? 4 : ts.tv_sec + ts.tv_nsec / 1e9 - pad_state.seen < 0.5 ? pad_state.in_game : 0, turned = (state == 1) != (was == 1); was = state;   // (the world stands still: a menu, a load)
    rumble_tick(here && state == 1);
    PadIn in = {0};
    if (here) {
        for (int k = 1; k < PLAYERS; k++) if (pad_state.refused >> k & 1) { if (pad_state.p[k].joined) { pad_leave(k); pad_sort(); } pad_state.refused &= ~(1u << k); }
        if (!keys) pad_joins(state); in = pad_read(slots[0], slot_prev[0]); if (in.raw & ~slot_prev[0] & PAD_A) pad_state.by = 0;
        slot_prev[0] = in.raw; if (had && !keys) for (int k = 0; k < PLAYERS; k++) slot_mask[k] = slot_prev[k];   // what is still down when it closes is not for what comes after it
        slot_mask[0] &= in.raw; in.raw &= ~slot_mask[0]; if (keys && pad_hud.keys.player) in = (PadIn){0};
        for (int k = 1; k < PLAYERS; k++) if (pad_state.p[k].joined) pad_other(k, state, turned, &in);
    }
    for (int i = 0; i < 4; i++) if (taps[i].vk && CACurrentMediaTime() - taps[i].at > 0.06) { pad_key(taps[i].vk, 0); taps[i].vk = 0; }
    if (bags != pad_state.want_inventory) { bags = pad_state.want_inventory; pad_tap(pad_binding("inventory", 'I')); }
    float lx = in.lx, ly = in.ly, rx = in.rx, ry = in.ry, lt = in.raw & PAD_LT ? 1 : 0, rt = in.raw & PAD_RT ? 1 : 0; uint32_t raw = in.raw;

    // buttons
    static int together; static double tapped[16], since[16]; double now = CACurrentMediaTime();
    const uint32_t both = PAD_VIEW | PAD_MENU; if ((raw & both) == both) together = 1;
    float len = sqrtf(lx * lx + ly * ly), rlen = sqrtf(rx * rx + ry * ry); if (raw || len > 0.22f || rlen > 0.22f) slot_used = now;
    if (raw || len > 0.22f || rlen > 0.22f) pad_state.hands = 1;         // (0 again when the mouse moves: main.m)
    // LB in the world: a tap (on letting go) is the previous target, held or with the right stick it is for the pointer
    static int lb;                                                       // 1: went down in the world, 2: is or was for the pointer; until it is let go
    if ((raw & PAD_LB) && !(prev & PAD_LB) && state == 1) { lb = 1; since[4] = now; }
    if (lb == 1 && state == 1 && (raw & PAD_LB) && (rlen > 0.22f || now - since[4] > 0.25)) { lb = 2; pad_middle(); }
    if (lb == 1 && state != 1) lb = 2;
    pad_state.pointer = lb == 2 && state == 1 && (raw & PAD_LB);
    if (pad_once(0, state)) { pad_press(11, PAD_VIEW, state); tapped[11] = now; }
    for (int b = 0; b < 16; b++) {
        uint32_t bit = 1u << b; int was = (prev & bit) != 0, is = (raw & bit) != 0;
        if (bit == PAD_LB && lb) { if (!is) { if (lb == 1) pad_press(b, bit, state); lb = 0; } continue; }
        if (is && !was) since[b] = bit == PAD_VIEW && state == 1 && pad_twice(0) ? 0 : now;
        if (bit & both) {                                               // on letting go, held down for a moment
            int menu = bit == PAD_MENU && state && !keys && since[b] && is && !together && now - since[b] > 0.5;   // held: the game's own menu
            if (menu) { pad_down[b].what = DO_KEY; pad_down[b].vk = 0x1b; pad_key(0x1b, 1); tapped[b] = now; since[b] = 0; }
            else if (was && !is && !together && since[b] && bit == PAD_VIEW && state == 1) view_at[0] = now;
            else if (was && !is && !together && since[b]) { pad_press(b, bit, state); tapped[b] = now; }
            else if (pad_down[b].what && now - tapped[b] > 0.06) pad_release(b);
        } else if (is && !was) pad_press(b, bit, state);
        else if (was && !is) pad_release(b);
    }
    if (!(raw & both)) together = 0;
    static double again; static uint32_t to;                             // the D-pad held in a menu goes on; and the pointer goes where the game's side found the next thing
    if (state != 1 && pad_state.stops) for (int b = 6; b < 10; b++) if ((raw >> b & 1) && (prev >> b & 1) && now - since[b] > 0.4 && now - again > 0.1) { pad_state.nav[b - 6]++; again = now; }
    if (to != pad_state.to) { to = pad_state.to; if (state != 1) { rel_motion(pad_state.by_x, pad_state.by_y); pad_moved = 0; } }
    prev = raw; pad_state.p[0].held = raw;

    // the left stick walks in the world and the right one is the camera; elsewhere both move the pointer
    float wx = state == 1 && len > 0.22f ? lx : 0, wy = state == 1 && len > 0.22f ? ly : 0;
    pad_pull(0, raw, state == 1 && pad_state.view != 2 && !pad_state.pointer && !(raw & PAD_A), &wx, &wy); pad_state.p[0].x = wx; pad_state.p[0].y = wy;
    float sx = rx, sy = ry; if (state != 1 && len > rlen) { sx = lx; sy = ly; }
    float px = pad_curve(sx), py = pad_curve(sy);
    pad_state.point_x = state == 4 ? sx : 0; pad_state.point_y = state == 4 ? sy : 0;
    if (((state != 1 && state != 4) || pad_state.pointer) && (px || py)) { uint32_t mw, mh; dsr_mode_size(&mw, &mh); double speed = (mh ? mh : 600) * 1.3 * dt; if (state) pad_point(px * speed, -py * speed); else rel_motion(px * speed, -py * speed); }
    if (pad_state.pointer) { pad_state.turn = pad_state.look = pad_state.zoom = 0; return; }
    if (state == 1 && pad_state.hands && now - pad_moved > 0.3 && (fabsf(pad_state.at_x) > PAD_EDGE + 0.005f || fabsf(pad_state.at_y) > PAD_EDGE + 0.005f)) pad_middle();   // the mouse left it at the edge
    if (state == 1) {                                                    // turning as two fingers on a trackpad do (360 points = the rotate key held for a second), zoom as the zoom keys (hooks.c)
        if (px) w32_camera_turn(px * 360.0 * dt);
        pad_state.turn = px;
        pad_state.look = pad_state.view ? py : 0;
        pad_state.zoom = pad_state.view || fabsf(ry) < 1.3f * fabsf(rx) ? 0 : py;   // the game's own view: up and down zooms, unless it is more of a turn
        if (pad_state.p[0].pulling && !pad_state.view) pad_state.zoom = pad_state.p[0].pull;
        return;
    }
    pad_state.look = pad_state.zoom = pad_state.turn = 0;
    if (!state || state == 4) return;
    int turn = state == 3 ? ((raw & PAD_RB) != 0) - ((raw & PAD_LB) && !lb) : 0;
    if (turn) w32_camera_turn(turn * 360.0 * dt);
    static double zoom; float z = (rt > 0.1f ? rt : 0) - (lt > 0.1f ? lt : 0);   // the wheel's steps are for windows with lists
    int lists = state == 2 && pad_state.lists; pad_state.zoom = lists ? 0 : z; if (!lists) z = 0;
    if (!z) zoom = 0;
    for (zoom += z * dt * 12; zoom >= 1 || zoom <= -1;) { int d = zoom > 0 ? 1 : -1; zoom -= d; post(0x20a, ((uint32_t)(int16_t)(120 * d) << 16) | mk(), pos_lp()); }
}
static void pad_watch(void)                             // reads the controller while there is one
{
    pad_sort(); int have = pad_there(slots[0]);
    if (have && !pad_timer) {
        __block double last = 0; pad_state.connected = 1;
        pad_timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
        dispatch_source_set_timer(pad_timer, DISPATCH_TIME_NOW, 4 * NSEC_PER_MSEC, NSEC_PER_MSEC);
        dispatch_source_set_event_handler(pad_timer, ^{
            double now = CACurrentMediaTime(), dt = last ? fmin(now - last, 0.05) : 0; last = now;
            pad_tick(1, dt);
        });
        dispatch_resume(pad_timer);
        fprintf(stderr, "host: controller connected (%s)\n", slots[0].test ? "test" : slots[0].gc.vendorName.UTF8String ?: "?");
    } else if (!have && pad_timer) {
        dispatch_source_cancel(pad_timer); pad_timer = nil;
        pad_tick(0, 0); for (int b = 0; b < 16; b++) pad_release(b);   // let go of everything
        pad_state.connected = 0; fprintf(stderr, "host: controller disconnected\n");
    }
}
static void controller_start(const char *drive_c)
{
    if (!controller_on()) return;
    const char *exp = getenv("DS_EXPANSION");
    snprintf(pad_keys, sizeof pad_keys, "%s/Users/player/Documents/Dungeon Siege%s/Keys/current.gas", drive_c, exp && *exp ? " LOA" : "");
    for (NSNotificationName n in @[GCControllerDidConnectNotification, GCControllerDidDisconnectNotification])
        [NSNotificationCenter.defaultCenter addObserverForName:n object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *note) { (void)note; pad_watch(); }];
    pad_watch();
}
static void pad_test(int k)                              // the k-th scripted controller has been touched (script_tick, test mode only)
{
    if (!controller_on() || test_in[k].there) return;
    test_in[k].there = test_pad_used = 1; dispatch_async(dispatch_get_main_queue(), ^{ pad_watch(); });
}
static void pad_unplug(int k) { test_in[k].there = 0; dispatch_async(dispatch_get_main_queue(), ^{ pad_watch(); }); }
