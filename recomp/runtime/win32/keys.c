/* A small keyboard on the screen, for names, saves, addresses and passwords with a controller.
 *
 * It opens when a controller presses A on a text box: one of the game's own (UIEditBox, found by menus.c) or the name in the
 * window for a new character (creator.c). Only the controller that opened it has it; the host sends that one's buttons here
 * and nowhere else (host/controller.h), and draws it (host/pad_hud.h) from the same table of keys (pad.h).
 *
 * The letters go into the game's box as its own key messages, one at a time. So the game's rules hold, how long a name may be
 * and which letters it may have, and a real keyboard goes on working beside this one. What the box doesn't take is grey. */
#include "go.h"
#define W(a) rt_r32(G_MEM, a)
#define B(a) rt_r8(G_MEM, a)
enum { ACTIVE = 0x1a1, FOCUS = 0x1a2, SECRET = 0x1a3, TEXT = 0x1a8, CARET = 0x1cc, LIMITED = 0x1e5, LEAST = 0x1e8, MOST = 0x1ec, NEVER = 0x1f4, ONLY = 0x1fc };   /* a UIEditBox */
#define MESSAGE   0x6f0a86u                                           /* UIEditBox: a message, +0 which, +8 the key */
#define PUT_CARET 0x6f1dceu
enum { KEY_DOWN = 0x20, KEY_CHAR = 0x21 };
void w32_tap_return(void);                                            /* user32.c */
int menus_has(uint32_t box); void menus_after(const char *box);      /* menus.c */
void creator_type(Ctx *c, int ch); const char *creator_typed(int *own); void ui_click(Ctx *c);   /* creator.c */

static struct {
    int on, player, row, col, page, lock, unlock, names, address, given;      /* given: the text was suggested, and the first letter takes its place */
    uint32_t box; char name[48], first[128];                         /* the game's box, 0: the new character's name; its name; what it said at first */
    uint32_t seen[16]; double away; int dir; double again, del;
} k;

/* ---------------------------------------------------------------- the text */
static int wide(uint32_t at, uint16_t *out, int max)                  /* a wide gpstring: the letters, and their number 10 bytes before them */
{
    uint32_t p = W(at); int n = p ? (int)W(p - 10) : 0; if (n < 0 || n > max) n = n < 0 ? 0 : max;
    memcpy(out, GP(p), 2 * (size_t)n); return n;
}
static int text(char *out, int max)                                   /* in Windows-1252 */
{
    if (!k.box) { int own; return snprintf(out, (size_t)max, "%s", creator_typed(&own)); }
    uint16_t w[128]; int n = wide(k.box + TEXT, w, 127); if (n > max - 1) n = max - 1;
    n = n ? w32_wide_to_mb(1252, w, n, (uint8_t *)out, max - 1) : 0; out[n] = 0; return n;
}
static int within(uint32_t at, uint16_t ch) { uint16_t w[128]; int n = wide(at, w, 128); for (int i = 0; i < n; i++) if (w[i] == ch) return 1; return 0; }
static uint16_t unicode(int ch) { uint16_t w = 0; uint8_t b = (uint8_t)ch; w32_mb_to_wide(1252, &b, 1, &w, 1); return w; }
static int takes(int ch)                                              /* whether the box does, by its own rules */
{
    if (!k.box) return ch == 8 || (ch >= 32 && !strchr("\"<>:/\\|?*.%;", ch));
    uint16_t w = unicode(ch); if (!w) return 0;
    if (B(k.box + LIMITED) && (w < (int)W(k.box + LEAST) || w > (int)W(k.box + MOST))) return 0;
    return (!W(k.box + ONLY) || within(k.box + ONLY, w)) && !within(k.box + NEVER, w);
}
static void message(Ctx *c, uint32_t which, uint32_t key)
{
    uint32_t esp = c->esp, m = scratch(c, 48); memset(GP(m), 0, 48); rt_w32(G_MEM, m, which); rt_w32(G_MEM, m + 8, key); ext_thiscall(c, MESSAGE, k.box, 1, &m); c->esp = esp;
}
static void put(Ctx *c, int ch) { if (!k.box) creator_type(c, ch); else if (ch == 8) message(c, KEY_DOWN, 8); else message(c, KEY_CHAR, unicode(ch)); }
static void to_end(Ctx *c) { uint16_t w[128]; uint32_t n = (uint32_t)wide(k.box + TEXT, w, 128); ext_thiscall(c, PUT_CARET, k.box, 1, &n); }
static void instead(Ctx *c, const char *t)                            /* that text in place of what is there */
{
    char now[128]; if (k.box) to_end(c); for (int i = text(now, sizeof now); i > 0; i--) put(c, 8);
    for (; *t; t++) put(c, (uint8_t)*t);
}

/* ---------------------------------------------------------------- the keys */
static int big(int ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 0xe0 && ch <= 0xfe && ch != 0xf7) ? ch - 32 : ch == 0xff ? 0x9f : ch == 0x9a || ch == 0x9c || ch == 0x9e ? ch - 16 : ch; }
static int capitals(void)
{
    if (k.lock) return 1; if (!k.names || k.unlock) return 0;
    char t[128]; int n = text(t, sizeof t); return k.given || !n || t[n - 1] == ' ';   /* a name begins with one */
}
static int key(int row, int col) { int ch = (uint8_t)keys_rows[k.page][row][col]; return ch == ' ' ? 0 : capitals() ? big(ch) : ch; }
static int usable(int row, int col) { if (row == KEY_ROWS) return 1; int ch = key(row, col); return ch && takes(ch); }
static int page_has(int page)                                         /* something the box takes; beside the numbers of an address, something more than those */
{
    int was = k.page, any = 0; k.page = page;
    for (int i = 0; i < KEY_ROWS * KEY_COLS; i++) any |= usable(i / KEY_COLS, i % KEY_COLS) && !(k.address && page != KEYS_NUMBERS && strchr("0123456789.", key(i / KEY_COLS, i % KEY_COLS)));
    k.page = was; return any;
}
static int next_page(void) { int p = k.page; do p = (p + 1) % KEYS_PAGES; while (p != k.page && (!page_has(p) || (p == KEYS_NUMBERS && !k.address))); return p; }
static uint32_t idle(void)                                            /* what does nothing here */
{
    int letters = 0; for (int ch = 'A'; ch <= 'Z'; ch++) letters |= takes(ch) || takes(ch + 32);
    return (letters ? 0 : 1u << KEY_CAPITALS) | (next_page() != k.page ? 0 : 1u << KEY_PAGE) | (takes(' ') ? 0 : 1u << KEY_SPACE);
}
static void settle(void)                                              /* onto a key that can be used, the nearest one */
{
    if (usable(k.row, k.col)) return; int best = 1 << 20, r = KEY_ROWS, o = k.col;
    for (int i = 0; i < KEY_ROWS * KEY_COLS; i++) if (usable(i / KEY_COLS, i % KEY_COLS)) { int d = 3 * abs(i / KEY_COLS - k.row) + abs(i % KEY_COLS - k.col); if (d < best) { best = d; r = i / KEY_COLS; o = i % KEY_COLS; } }
    k.row = r; k.col = o;
}
static void move(int dx, int dy)
{
    if (dy) for (int i = 1; i <= KEY_ROWS; i++) {
        int r = (k.row + dy * i + i * (KEY_ROWS + 1)) % (KEY_ROWS + 1); if (r == KEY_ROWS) { k.row = r; return; }
        for (int d = 0; d < KEY_COLS; d++) for (int s = -1; s <= 1; s += 2) { int o = k.col + s * d; if (o >= 0 && o < KEY_COLS && usable(r, o)) { k.row = r; k.col = o; return; } }
    }
    if (dx && k.row == KEY_ROWS) { k.col = (k.col / 2 + dx + KEY_ACTIONS) % KEY_ACTIONS * 2; return; }
    if (dx) for (int i = 1; i <= KEY_COLS; i++) { int o = (k.col + dx * i + KEY_COLS * 2) % KEY_COLS; if (usable(k.row, o)) { k.col = o; return; } }
}
static void show(void)
{
    char t[128]; int n = text(t, sizeof t); if (n > KEYS_TEXT) n = KEYS_TEXT;
    int secret = k.box && B(k.box + SECRET), own = 1; if (!k.box) creator_typed(&own);
    if (secret) memset(t, '*', (size_t)n); t[n] = 0;
    int caret = k.box ? (int)W(k.box + CARET) : n, caps = capitals(); if (caret > n || caret < 0) caret = n;
    uint8_t off[KEY_ROWS * KEY_COLS]; for (int i = 0; i < KEY_ROWS * KEY_COLS; i++) off[i] = !usable(i / KEY_COLS, i % KEY_COLS);
    volatile PadKeys *h = &pad_hud.keys; int l = 0, tp = 0, b = 0; if (k.box) { l = (int)(W(k.box + 0x60) + W(k.box + 0x68)) / 2; tp = (int)W(k.box + 0x64); b = (int)W(k.box + 0x6c); if (strstr(k.name, "chat")) l += 4096; }   /* beside what the others write: as far to the right as the screen goes */
    if (h->open && !strcmp((const char *)h->text, t) && h->row == k.row && h->col == k.col && h->page == k.page && h->caps == caps && h->caret == caret && h->given == k.given && !memcmp((const void *)h->off, off, sizeof off) && h->top == tp) return;
    snprintf((char *)h->text, sizeof h->text, "%s", t); memcpy((void *)h->off, off, sizeof off); h->row = k.row; h->col = k.col; h->page = k.page; h->caps = caps; h->caret = caret; h->given = k.given; h->next = next_page(); h->idle = idle();
    h->player = k.player; h->middle = l; h->top = tp; h->bottom = b; h->open = 1; pad_hud.seq++;
}

/* ---------------------------------------------------------------- opening and closing */
static int of(const char *what) { return strstr(k.name, what) != 0; }
int keys_open(void) { return k.on; }
void keys_close(void) { if (!k.on) return; k.on = 0; pad_hud.keys.open = 0; pad_hud.seq++; LOG("keys: closed\n"); }
static void begin(Ctx *c, uint32_t box, const char *name)
{
    memset(&k, 0, sizeof k); k.box = box; snprintf(k.name, sizeof k.name, "%s", name); k.player = pad_state.by; k.on = 1;
    for (int b = 0; b < 16; b++) k.seen[b] = pad_state.keyed[b];
    int address = of("ip_edit"), password = of("password"), own = 1; k.address = address; k.names = !address && !password && !of("chat") && !of("message");
    if (!box) { creator_typed(&own); k.given = !own; } else { rt_w8(G_MEM, box + FOCUS, 1); to_end(c); }
    int n = text(k.first, sizeof k.first), t[3], end = 0; const char *at = strrchr(k.first, '('); if (of("save") && at && sscanf(at, "(%d-%d-%d)%n", t, t + 1, t + 2, &end) == 3 && at + end == k.first + n) k.given = 1;   /* "Harker (0-14-14)": the game's own suggestion */
    k.page = address ? KEYS_NUMBERS : KEYS_LETTERS; k.row = 1; k.col = address ? 4 : 0;
    for (int i = 0; i < KEYS_PAGES && !page_has(k.page); i++) k.page = (k.page + 1) % KEYS_PAGES;
    const char *title = address ? "Address" : password ? "Password" : of("save") ? "Name of the Saved Game" : of("player_name") ? "Player Name" : of("game_name") ? "Game Name" : of("chat") || of("message") ? "Message" : !box || of("char") || of("name_edit") ? "Hero Name" : "";
    snprintf((char *)pad_hud.keys.title, sizeof pad_hud.keys.title, "%s", title); settle(); LOG("keys: %s, for player %d: \"%s\"\n", box ? k.name : "a new character", k.player + 1, password ? "" : k.first); show();
}
void keys_for_box(Ctx *c, uint32_t box, const char *name) { begin(c, box, name); }
void keys_for_name(Ctx *c) { begin(c, 0, ""); }

/* ---------------------------------------------------------------- once a picture (menus.c) */
static void letter(Ctx *c, int ch)
{
    if (!takes(ch)) return;
    if (k.given) { if (k.box) instead(c, ""); k.given = 0; }          /* (the new character's name does that by itself) */
    put(c, ch); k.unlock = 0;
}
static void erase(Ctx *c) { if (k.given) { instead(c, ""); k.given = 0; } else put(c, 8); k.unlock = 0; }
static void act(int which, Ctx *c)
{
    if (which == KEY_CAPITALS) { int on = capitals(); k.lock = !on; k.unlock = on; }
    else if (which == KEY_PAGE) { k.page = next_page(); settle(); }
    else if (which == KEY_SPACE) letter(c, ' ');
    else if (which == KEY_DELETE) erase(c);
    else { char name[48]; snprintf(name, sizeof name, "%s", k.name); int box = k.box != 0; if (box && of("chat")) { w32_tap_return(); return; }   /* said; and on to the next line */
           keys_close(); if (box) menus_after(name); else creator_type(c, 13); }
}
void keys_frame(Ctx *c)
{
    if (!k.on) return;
    double now = now_s(); if (!pad_state.connected || !pad_state.p[k.player].joined) { keys_close(); return; }
    if (k.box) {                                                      /* the window was closed, or something else has the letters now */
        if (!menus_has(k.box)) { keys_close(); return; }
        if (B(k.box + ACTIVE)) k.away = 0; else if (!k.away) k.away = now; else if (now - k.away > 0.5) { keys_close(); return; }
    }
    if (k.given) { char t[128]; text(t, sizeof t); if (strcmp(t, k.first)) k.given = 0; }   /* a real keyboard wrote something else */
    int hit[16]; for (int b = 0; b < 16; b++) { hit[b] = k.seen[b] != pad_state.keyed[b]; k.seen[b] = pad_state.keyed[b]; }
    uint32_t held = pad_state.p[0].held; float x = pad_state.point_x, y = pad_state.point_y; int moved = 0;
    int dir = held & PAD_UP ? 1 : held & PAD_DOWN ? 2 : held & PAD_LEFT ? 3 : held & PAD_RIGHT ? 4 : fabsf(x) > fabsf(y) ? (x > 0.55f ? 4 : x < -0.55f ? 3 : 0) : (y > 0.55f ? 1 : y < -0.55f ? 2 : 0);
    for (int d = 1; d <= 4; d++) if (hit[5 + d]) { move((d == 4) - (d == 3), (d == 2) - (d == 1)); moved = 1; }
    if (dir != k.dir) { k.dir = dir; k.again = now + 0.4; if (dir && !moved && !(held & (PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT))) { move((dir == 4) - (dir == 3), (dir == 2) - (dir == 1)); moved = 1; } }
    else if (dir && now > k.again) { k.again = now + 0.1; move((dir == 4) - (dir == 3), (dir == 2) - (dir == 1)); }
    if (hit[0]) { ui_click(c); if (k.row == KEY_ROWS) act(k.col / 2, c); else letter(c, key(k.row, k.col)); }
    if (!k.on) return;
    if (hit[2]) { ui_click(c); act(KEY_DELETE, c); k.del = now + 0.4; } else if ((held & PAD_X) && k.del && now > k.del) { k.del = now + 0.07; act(KEY_DELETE, c); } else if (!(held & PAD_X)) k.del = 0;
    if (hit[3]) { ui_click(c); act(KEY_SPACE, c); }
    if (hit[4]) { ui_click(c); act(KEY_CAPITALS, c); }
    if (hit[5]) { ui_click(c); act(KEY_PAGE, c); }
    if (hit[10]) { ui_click(c); act(KEY_DONE, c); return; }
    if (hit[1]) { ui_click(c); if (k.box) instead(c, k.first); else creator_type(c, 27); keys_close(); return; }   /* as it was */
    if (!usable(k.row, k.col)) settle(); show();
}
