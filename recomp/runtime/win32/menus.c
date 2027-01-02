/* The D-pad in menus and windows: a press puts the pointer on the next thing that way.
 *
 * Every screen of the game, from the main menu to the inventory, is made of the same windows (UIShell, [0x7a065c]): buttons,
 * lists, sliders, item slots, grids of items. So nothing here knows a particular screen. The windows that are up are looked
 * through the way the game does it when the mouse moves (0x6e108b): the screens from the last one to the first, a modal one
 * keeps the others out, and in each the windows by their order, where one that "consumes" hides what is under it. What can be
 * pointed at is a stop: a button, a line of a list, a thing in the bags, or, with a thing in hand, every square of the bags.
 *
 * The host moves the pointer there (host/controller.h), so for the game it is the mouse: things light up, tooltips come, and
 * the left click does what it always does. Two things are done here: a list scrolls when the last line in sight is passed,
 * and a slider moves with left and right. */
#include "go.h"
#define SHELL() rt_r32(G_MEM, 0x7a065cu)
#define W(a)    rt_r32(G_MEM, a)
#define B(a)    rt_r8(G_MEM, a)
#define TEXT(a) (W(a) ? GS(W(a)) : "")
/* an interface: +0 modal, +2 visible, +4 name, +0x34 its windows by draw order (a tree: +0 left, +4 parent, +8 right, +0x10 the window), +0x7b active */
/* a window: */
enum { KIND = 4, INPUT = 8, LEFT = 0x60, TOP = 0x64, RIGHT = 0x68, BOTTOM = 0x6c, PARENT = 0x88, NAME = 0x9c, VISIBLE = 0x108, CONSUMES = 0x138, ENABLED = 0x139 };
enum { BUTTON = 1, CHECKBOX, SLIDER, LISTBOX, RADIO, MULTISTAGE, GRID = 10, POPUP, ITEMSLOT = 13, INFOSLOT, EDITBOX = 16, COMBO, LISTREPORT = 19, TAB = 23 };
enum { BUTTON_OFF = 0x1c0, COMBO_LIST = 0x1b0 };
enum { ROW_H = 0x1a4, FIRST = 0x1b0, ROWS = 0x1b8, ROWS_END = 0x1bc, IN_SIGHT = 0x1e0, SCROLLBAR = 0x1f8 };             /* a list; a row is 0x34 long, +0x19: it can be chosen */
enum { LEAST = 0x1dc, MOST = 0x1e0, VALUE = 0x1e8 };                                                                        /* a slider */
enum { BOX_W = 0x1ac, BOX_H = 0x1b0, GRID_H = 0x1b4, GRID_W = 0x1b8, THINGS = 0x3abf0, THINGS_END = 0x3abf4 };                /* a grid; a thing is 0x28 long: x, y, its number at +0x18 */
#define SET_SLIDER 0x6f92a7u                                          /* UISlider: the value, with everything that follows from it */
#define ITEM_BY_ID 0x6e3ef9u                                          /* UIShell: the item window with that number; +0x1bc its height, +0x1c0 its width in squares */

typedef struct { int l, t, r, b; uint32_t w; int row; } Stop;         /* row: of a list, else -1 */
static Stop stops[1200]; static int nstops, party;
typedef struct { int l, t, r, b, order; uint32_t w; } Cover;          /* what hides the things under it */
static Cover covers[300]; static int ncovers;

static void stop(int l, int t, int r, int b, uint32_t w, int row, int order, int W_, int H_)
{
    if (l < 0) l = 0; if (t < 0) t = 0; if (r > W_) r = W_; if (b > H_) b = H_; if (r - l < 3 || b - t < 3 || nstops == (int)(sizeof stops / sizeof *stops)) return;
    int x = (l + r) / 2, y = (t + b) / 2;
    for (int i = 0; i < ncovers; i++) if (covers[i].w != w && covers[i].order < order && x > covers[i].l && x < covers[i].r && y > covers[i].t && y < covers[i].b) return;
    stops[nstops++] = (Stop){l, t, r, b, w, row};
}
static void stops_of(Ctx *c, uint32_t w, int order, int in_hand, int sw, int sh)
{
    int l = (int)W(w + LEFT), t = (int)W(w + TOP), r = (int)W(w + RIGHT), b = (int)W(w + BOTTOM);
    switch (W(w + KIND)) {
    case BUTTON: if (B(w + BUTTON_OFF)) return; break;
    case SLIDER: if (W(w + PARENT)) return; break;                    /* a list's own */
    case LISTBOX: case LISTREPORT: {
        if (W(w + KIND) == LISTREPORT) break;
        int h = (int)W(w + ROW_H), first = (int)W(w + FIRST), n = (int)(W(w + ROWS_END) - W(w + ROWS)) / 0x34, seen = (int)W(w + IN_SIGHT); uint32_t bar = W(w + SCROLLBAR);
        if (h < 3 || n < 1) return;
        if (bar && B(bar + VISIBLE)) r -= (int)(W(bar + RIGHT) - W(bar + LEFT));
        for (int i = first; i < n && i < first + seen; i++) if (B(W(w + ROWS) + 0x34 * (uint32_t)i + 0x19)) stop(l, t + h * (i - first), r, t + h * (i - first + 1), w, i, order, sw, sh);
        return;
    }
    case GRID: {
        float bw = rt_rf32(G_MEM, w + BOX_W), bh = rt_rf32(G_MEM, w + BOX_H); if (bw < 3 || bh < 3) return;
        if (in_hand) { for (int y = 0; y < (int)W(w + GRID_H); y++) for (int x = 0; x < (int)W(w + GRID_W); x++) stop(l + (int)(bw * (float)x), t + (int)(bh * (float)y), l + (int)(bw * (float)(x + 1)), t + (int)(bh * (float)(y + 1)), w, -1, order, sw, sh); return; }
        for (uint32_t i = W(w + THINGS), e = W(w + THINGS_END); i < e; i += 0x28) {
            uint32_t id = W(i + 0x18), it = ext_thiscall(c, ITEM_BY_ID, SHELL(), 1, &id); if (!it) continue;
            int x = (int)W(i), y = (int)W(i + 4); stop(x, y, x + (int)(bw * (float)W(it + 0x1c0)), y + (int)(bh * (float)W(it + 0x1bc)), w, -1, order, sw, sh);
        }
        return;
    }
    case CHECKBOX: case RADIO: case MULTISTAGE: case POPUP: case ITEMSLOT: case INFOSLOT: case EDITBOX: case COMBO: case TAB: break;
    default: return;
    }
    stop(l, t, r, b, w, -1, order, sw, sh);
}
/* what is always on the screen in the world: reached with the pointer, and passed over here. With a thing in hand the portraits count, too: it is given to somebody there */
static int around(const char *screen)
{
    static const char *const all[] = {"character_awp", "data_bar", "field_commands", "compass_hotpoints", "member_labels", "status_bars", "mini_map", "console_output", "team_portraits", "cursors", "game_console"};
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) if (!strcmp(screen, all[i])) return 1;
    return 0;
}
static void look(Ctx *c, int in_hand, int sw, int sh)
{
    uint32_t shell = SHELL(), from = W(shell + 4), to = W(shell + 8), nil = W(0x7a70ccu); int order = 0; nstops = ncovers = 0;
    int modal = 0; for (uint32_t i = from; i < to; i += 4) { uint32_t f = W(i); if (B(f) && B(f + 2) && B(f + 0x7b)) modal = 1; }
    for (int pass = 0; pass < 2; pass++) { order = 0; for (uint32_t i = to; i > from; i -= 4) {   /* 0: what covers, 1: the stops, with the same numbers */
        uint32_t f = W(i - 4); if (!B(f + 2) || !B(f + 0x7b) || (modal && !B(f))) continue;
        int hud = around(TEXT(f + 4)), awp = hud && in_hand && !strcmp(TEXT(f + 4), "character_awp"); uint32_t st[64], n = W(W(f + 0x38) + 4); int sp = 0;
        while (n != nil || sp) {
            while (n != nil && sp < 64) { st[sp++] = n; n = W(n + 8); }
            n = st[--sp]; uint32_t w = W(n + 0x10); n = W(n); order++;
            if (!w || !B(w + VISIBLE) || !B(w + ENABLED) || (W(w + INPUT) != 1 && W(w + INPUT) != 2)) continue;
            if (!pass) { if (B(w + CONSUMES) && ncovers < 300) covers[ncovers++] = (Cover){(int)W(w + LEFT), (int)W(w + TOP), (int)W(w + RIGHT), (int)W(w + BOTTOM), order, w}; continue; }
            int who; if (hud && !(awp && sscanf(TEXT(w + NAME), "awp_itemslot_portrait_%d", &who) == 1 && who <= party)) continue;
            if (W(w + KIND) == COMBO && B(w + 0x1a1)) { uint32_t list = W(w + COMBO_LIST); if (list) { nstops = 0; stops_of(c, list, 0, 0, sw, sh); if (nstops) return; } }   /* let down: only its lines */
            stops_of(c, w, order, in_hand, sw, sh);
        }
        if (modal) break;                                            /* the uppermost modal one is the only one that hears anything */
    } }
}

/* the best stop from a rectangle (what the pointer is on, or just the pointer) in a direction: near, and rather straight ahead than aside */
static int next(int l, int t, int r, int b, uint32_t w, int row, int dx, int dy)
{
    int best = -1; float least = 1e9f;
    for (int i = 0; i < nstops; i++) {
        Stop *s = &stops[i]; if (s->w == w && s->row == row && s->l == l && s->t == t) continue;
        float ahead, aside, off, size;                               /* the gap to it, how far it is beside the way, and between the middles; what may overlap */
        int sl = s->l, st = s->t, sr = s->r, sb = s->b;              /* from elsewhere the bags are one big thing, whatever lies in them: into them first, then to the nearest */
        if (s->w != w && W(s->w + KIND) == GRID) { if (dx) { st = (int)W(s->w + TOP); sb = (int)W(s->w + BOTTOM); } else { sl = (int)W(s->w + LEFT); sr = (int)W(s->w + RIGHT); } }
        if (dy) { ahead = dy > 0 ? (float)(s->t - b) : (float)(t - s->b); aside = fmaxf(0, fmaxf((float)(sl - r), (float)(l - sr))); off = fabsf((float)(sl + sr - l - r) / 2) + 0.1f * fabsf((float)(s->l + s->r - l - r) / 2); size = fminf((float)(b - t), (float)(s->b - s->t)); if ((s->t + s->b - t - b) * dy <= 2) continue;
                  if (w && W(w + KIND) == LISTBOX && s->w != w) off = fabsf((float)(sl - l)); }   /* from a list to the first button below it, the one that loads or saves, and not to the middle one, which deletes */
        else    { ahead = dx > 0 ? (float)(s->l - r) : (float)(l - s->r); aside = fmaxf(0, fmaxf((float)(st - b), (float)(t - sb))); off = fabsf((float)(st + sb - t - b) / 2) + 0.1f * fabsf((float)(s->t + s->b - t - b) / 2); size = fminf((float)(r - l), (float)(s->r - s->l)); if ((s->l + s->r - l - r) * dx <= 2) continue; }
        if (ahead < -0.35f * size - 2) continue;
        float d = fmaxf(0, ahead) + 2.5f * aside + 0.15f * off; if (d < least) { least = d; best = i; }
    }
    return best;
}
/* The game's own pointer (+0x78, +0x7c) is what counts; the system's is put back to the middle all the time. The host moves it
 * by what is missing, and the game takes that up a picture or two later, so a place it is on the way to is kept in mind. */
static struct { int on, x, y, tries, wait; } way;
static void ask(void) { pad_state.by_x = way.x - (int)W(SHELL() + 0x78); pad_state.by_y = way.y - (int)W(SHELL() + 0x7c); pad_state.to++; way.wait = 6; }
static void go_to(const Stop *s) { way.on = 1; way.x = (s->l + s->r) / 2; way.y = (s->t + s->b) / 2; way.tries = 3; ask(); }
static void under_way(void)
{
    if (!way.on) return;
    if (abs(way.x - (int)W(SHELL() + 0x78)) < 2 && abs(way.y - (int)W(SHELL() + 0x7c)) < 2) way.on = 0;
    else if (--way.wait <= 0) { if (way.tries-- > 0) ask(); else way.on = 0; }
}
static int scroll(Ctx *c, const Stop *s, int dy)                      /* a list with more lines than it shows, at its first or last one in sight */
{
    if (s->row < 0) return 0;
    int first = (int)W(s->w + FIRST), seen = (int)W(s->w + IN_SIGHT), n = (int)(W(s->w + ROWS_END) - W(s->w + ROWS)) / 0x34, to = first + dy;
    if (dy > 0 ? s->row != first + seen - 1 || to + seen > n : s->row != first || to < 0) return 0;
    uint32_t bar = W(s->w + SCROLLBAR), v = (uint32_t)to; if (bar) ext_thiscall(c, SET_SLIDER, bar, 1, &v); if ((int)W(s->w + FIRST) != to) rt_w32(G_MEM, s->w + FIRST, v);
    LOG("menus: the list goes to line %d of %d\n", to, n); return 1;
}
static int first_stop(void)                                           /* what is in the bags, else a list's line, else what is worn, else a button with words, else a small one (closing, scrolling); of those the uppermost, and the leftmost */
{
    int best = -1, least = 1 << 30;
    for (int i = 0; i < nstops; i++) {
        uint32_t kind = W(stops[i].w + KIND); int d = (kind == GRID ? 0 : kind == LISTBOX ? 1 : kind == ITEMSLOT ? 2 : stops[i].r - stops[i].l >= 2 * (stops[i].b - stops[i].t) ? 3 : 4) * 100000000 + stops[i].t * 10000 + stops[i].l; if (d < least) { least = d; best = i; }
    }
    return best;
}
/* Where a hero is made, the name is beside the arrows for the looks, though not at their height: to the side from an arrow is
 * the name, and in the multiplayer game's window back again. -1: it is no such screen, or another stop */
static int to_name(int at, int dx)
{
    static const struct { const char *box, *left, *right, *back; } heroes[] = {{"name_edit_box", "_left", "_right", 0}, {"staging_char_name_edit_box", "button_prev_", 0, "button_prev_"}};
    for (size_t h = 0; h < 2; h++) for (int box = 0; box < nstops; box++) if (!strcmp(TEXT(stops[box].w + NAME), heroes[h].box)) {
        const char *nm = TEXT(stops[at].w + NAME), *arrow = dx > 0 ? heroes[h].right : heroes[h].left; int top = -1;
        if (at != box) return arrow && !strncmp(nm, "button_", 7) && strstr(nm, arrow) ? box : -1;
        for (int i = 0; dx > 0 && heroes[h].back && i < nstops; i++) if (!strncmp(TEXT(stops[i].w + NAME), heroes[h].back, strlen(heroes[h].back)) && (top < 0 || stops[i].t < stops[top].t)) top = i;
        return top;
    }
    return -1;
}
static void step(Ctx *c, int dx, int dy)
{
    int x = way.on ? way.x : (int)W(SHELL() + 0x78), y = way.on ? way.y : (int)W(SHELL() + 0x7c), at = -1;
    for (int i = 0; i < nstops; i++) { Stop *s = &stops[i]; if (x >= s->l && x < s->r && y >= s->t && y < s->b && (at < 0 || (s->r - s->l) * (s->b - s->t) < (stops[at].r - stops[at].l) * (stops[at].b - stops[at].t))) at = i; }
    if (at >= 0) {
        Stop *s = &stops[at];
        if (dx && W(s->w + KIND) == SLIDER) {
            int least = (int)W(s->w + LEAST), most = (int)W(s->w + MOST), by = (most - least) / 20, v = (int)W(s->w + VALUE) + dx * (by > 1 ? by : 1); v = v < least ? least : v > most ? most : v;
            uint32_t a = (uint32_t)v; ext_thiscall(c, SET_SLIDER, s->w, 1, &a); LOG("menus: %s is %d of %d\n", TEXT(s->w + NAME), v, most); return;
        }
        if (dy && scroll(c, s, dy)) return;
    }
    int k = at >= 0 ? next(stops[at].l, stops[at].t, stops[at].r, stops[at].b, stops[at].w, stops[at].row, dx, dy) : next(x, y, x, y, 0, -1, dx, dy);
    int hero = at >= 0 && dx ? to_name(at, dx) : -1; if (hero >= 0) k = hero;
    if (at < 0) {                                                     /* the pointer is on nothing, and nowhere near it: to the first thing there is */
        int near = 0; for (int i = 0; i < nstops; i++) near |= x > stops[i].l - 60 && x < stops[i].r + 60 && y > stops[i].t - 60 && y < stops[i].b + 60;
        if (k < 0 || !near) k = first_stop();
    }
    if (k < 0) return;
    go_to(&stops[k]); LOG("menus: %s, line %d, at %d %d\n", TEXT(stops[k].w + NAME), stops[k].row, way.x, way.y);
}
/* ---------------------------------------------------------------- the keyboard on the screen (keys.c) */
void keys_frame(Ctx *c); void keys_for_box(Ctx *c, uint32_t box, const char *name); int keys_open(void);
int menus_has(uint32_t box)                                          /* that text box is still there to be written in */
{
    uint32_t shell = SHELL(), nil = W(0x7a70ccu); if (!shell) return 0;
    for (uint32_t i = W(shell + 4), to = W(shell + 8); i < to; i += 4) {
        uint32_t f = W(i); if (!B(f + 2) || !B(f + 0x7b)) continue;
        uint32_t st[64], n = W(W(f + 0x38) + 4); int sp = 0;
        while (n != nil || sp) { while (n != nil && sp < 64) { st[sp++] = n; n = W(n + 8); } n = st[--sp]; uint32_t w = W(n + 0x10); n = W(n); if (w == box) return B(w + VISIBLE) && B(w + ENABLED) && W(w + KIND) == EDITBOX; }
    }
    return 0;
}
static char after[48];
void menus_after(const char *box) { snprintf(after, sizeof after, "%s", box); }
static int at_pointer(void)                                          /* the stop under the pointer, the smallest one */
{
    int x = (int)W(SHELL() + 0x78), y = (int)W(SHELL() + 0x7c), at = -1;
    for (int i = 0; i < nstops; i++) { Stop *s = &stops[i]; if (x >= s->l && x < s->r && y >= s->t && y < s->b && (at < 0 || (s->r - s->l) * (s->b - s->t) < (stops[at].r - stops[at].l) * (stops[at].b - stops[at].t))) at = i; }
    return at;
}
void menus_frame(Ctx *c)                                              /* at the end of every picture (ddraw.c), in and out of the world */
{
    static uint32_t seen[4], clicked; static double looked; keys_frame(c);
    if (!pad_state.connected || !SHELL()) { clicked = pad_state.clicked; return; }
    double now = now_s(); int in_world = now - pad_state.seen < 0.5, playing = in_world && (pad_state.in_game == 1 || pad_state.in_game == 4), pressed = 0;
    if (playing) way.on = 0; under_way();
    for (int k = 0; k < 4; k++) pressed |= seen[k] != pad_state.nav[k];
    int click = clicked != pad_state.clicked; clicked = pad_state.clicked;
    if (keys_open()) { for (int k = 0; k < 4; k++) seen[k] = pad_state.nav[k]; return; }
    if (playing) { pad_state.stops = 0; for (int k = 0; k < 4; k++) seen[k] = pad_state.nav[k]; return; }
    if (!pressed && !click && !after[0] && now - looked < 0.1 && now >= looked) return;
    looked = now; uint32_t mw, mh; void dsr_mode_size(uint32_t *, uint32_t *); dsr_mode_size(&mw, &mh);
    uint32_t m[16]; party = in_world ? party_members(c, m, 16) : 0;
    look(c, W(SHELL() + 0x3c) != 0, (int)mw, (int)mh);   /* +0x30: the things in hand */
    pad_state.stops = nstops;
    if (click) { int at = at_pointer(); if (at >= 0 && W(stops[at].w + KIND) == EDITBOX) { keys_for_box(c, stops[at].w, TEXT(stops[at].w + NAME)); return; } }
    if (after[0]) {                                                  /* the text is written: on to what comes after it */
        static const char *const then[][2] = {{"name_edit_box", "button_next"}, {"loadsave_game_name_edit_box", "button_save_okay"}, {"internet_player_name_edit_box", "ip_edit_box"}, {"ip_edit_box", "button_connect"}};
        const char *to = "ok"; for (size_t i = 0; i < sizeof then / sizeof *then; i++) if (!strcmp(after, then[i][0])) to = then[i][1];
        for (int i = 0; i < nstops; i++) { const char *nm = TEXT(stops[i].w + NAME); if (to[2] ? !strcmp(nm, to) : W(stops[i].w + KIND) == BUTTON && strstr(nm, "_ok")) { go_to(&stops[i]); LOG("menus: after %s to %s\n", after, nm); break; } }
        after[0] = 0;
    }
    for (int k = 0; k < 4; k++) if (seen[k] != pad_state.nav[k]) { seen[k] = pad_state.nav[k]; if (nstops) { step(c, (k == 3) - (k == 2), (k == 1) - (k == 0)); break; } }
}
