// What a controller needs to see over the game (included by main.m after controller.h): the name of the one each hero is
// about to go for with its life, short messages, and the panel with the orders. They are put together from the game's own
// pictures, read from its Objects.dsres: the frame, buttons, lamps and life bar of its windows and its Copperplate letters
// (ui/interfaces/common, ui/fonts), one picture point for one of the game's, so they are as large as its own windows at
// every resolution and interface size. Core Animation layers over the game's Metal layer show them, filled from pad_hud
// (runtime/win32/play.c). Without a controller none of it is ever made.
#import <QuartzCore/QuartzCore.h>
#include "../runtime/win32/tank.h"

// ---------------------------------------------------------------- the game's pictures
typedef struct { CGImageRef im; int w, h; } HudArt;
typedef struct { HudArt a; int high; struct { short x, y, w; } at[256]; } HudFont;   // y from the top
enum { F_UL, F_TOP, F_UR, F_L, F_R, F_LL, F_BOT, F_LR, F_FILL, B_LT, B_MID, B_RT, H_LT, H_MID, H_RT, LAMP_OFF, LAMP_ON, ARROW_L, ARROW_R, HOVER_L, HOVER_R, S_LT, S_MID, S_RT, SH_LT, SH_MID, SH_RT, UP, DOWN, SLIDE, KNOB_T, KNOB_M, KNOB_B, LIFE, ROW, MELEE, RANGED, NATURE, COMBAT, ARTS };
static HudArt hud_art[ARTS], hud_lamp[PLAYERS]; static HudFont hud_small, hud_text, hud_large; static int hud_ready;   // written before hud_ready, on another queue
static const uint8_t hud_tint[PLAYERS][3] = {{0, 0, 0}, {60, 130, 235}, {235, 140, 30}, {175, 90, 230}};              // the lamps: as the rings under the characters (play.c); the first one's is green as it is

static char pad_game[1100];                              // the folder with the game (main.m)
static uint8_t *hud_raw(const char *group, const char *name, int *w, int *h)   // "ihgR": BGRA, the lowest row first
{
    char ar[1300], path[200]; uint8_t *d; size_t n; uint16_t v[2];
    snprintf(ar, sizeof ar, "%s/Resources/Objects.dsres", pad_game); snprintf(path, sizeof path, "art/bitmaps/gui/%s/%s.raw", group, name);
    if (tank_read(ar, path, &d, &n)) return 0;
    if (n >= 16) memcpy(v, d + 12, 4);
    if (n < 16 || memcmp(d + 4, "8888", 4) || !v[0] || !v[1] || n < 16 + 4u * v[0] * v[1]) { free(d); return 0; }
    *w = v[0]; *h = v[1]; uint8_t *p = malloc(4u * v[0] * v[1]); if (p) for (int y = 0; y < *h; y++) memcpy(p + 4 * *w * y, d + 16 + 4 * *w * (*h - 1 - y), 4u * (unsigned)*w);
    free(d); return p;
}
static HudArt hud_image(uint8_t *p, int w, int h)        // p: BGRA from the top; it is freed
{
    HudArt a = {0, w, h}; if (!p) return a;
    for (int i = 0; i < w * h; i++) for (int k = 0; k < 3; k++) p[4 * i + k] = (uint8_t)(p[4 * i + k] * p[4 * i + 3] / 255);
    CFDataRef d = CFDataCreate(0, p, 4 * w * h); CGDataProviderRef s = CGDataProviderCreateWithCFData(d); CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB(); free(p);
    a.im = CGImageCreate((size_t)w, (size_t)h, 8, 32, 4 * (size_t)w, cs, kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little, s, 0, false, kCGRenderingIntentDefault);
    CGColorSpaceRelease(cs); CGDataProviderRelease(s); CFRelease(d); return a;
}
static int hud_letters(HudFont *f, const char *name, int high)   // lines of letters, `high` with the row above them, where a point of ff00ff marks where each letter ends and the next begins, from the space on
{
    int w, h, n = 32; uint8_t *p = hud_raw("fonts", name, &w, &h); if (!p) return 0;
    for (int y = 0; y + high <= h; y += high) for (int x = 1, from = 0; x < w && n < 256; x++) {
        const uint8_t *q = p + 4 * (y * w + x); if (!(q[0] == 255 && !q[1] && q[2] == 255 && !q[3])) continue;
        f->at[n].x = (short)from; f->at[n].y = (short)(y + 1); f->at[n++].w = (short)(x - from); from = x;
    }
    f->high = high - 1; f->a = hud_image(p, w, h); return n == 256;
}
static void hud_load(void)
{
    static const char *const names[ARTS] = {"cpbox_ul", "cpbox_top", "cpbox_ur", "cpbox_l", "cpbox_r", "cpbox_ll", "cpbox_bot", "cpbox_lr", "box_alpha_154", "button5_lt_up", "button5_center_up", "button5_rt_up",
        "button5_lt_hov", "button5_center_hov", "button5_rt_hov", "crystal_off_up", "crystal_on_up", "button_left_up", "button_right_up", "button_left_hov", "button_right_hov", "button4_lt_up", "button4_center_up", "button4_rt_up", "button4_lt_hov", "button4_center_hov", "button4_rt_hov", "button_up_up", "button_down_up", "slider_bg", "slider_button_up_top", "slider_button_up_mid", "slider_button_up_bottom"};
    static const char *const others[][2] = {{"in_game/menus", "b_gui_ig_mnu_status_bars"}, {"front_end/menus/multiplayer", "b_gui_fe_m_mp_staging_player_bg"}, {"in_game/menus", "b_gui_ig_mnu_combat"}, {"in_game/menus", "b_gui_ig_mnu_ranged"}, {"in_game/menus", "b_gui_ig_mnu_nature-magic"}, {"in_game/menus", "b_gui_ig_mnu_combat-magic"}};
    double t = CACurrentMediaTime(); int ok = 1;
    for (int i = 0; i < ARTS; i++) {
        char nm[80]; snprintf(nm, sizeof nm, "b_gui_cmn_%s", names[i] ?: ""); int w, h;
        uint8_t *p = names[i] ? hud_raw("common", nm, &w, &h) : hud_raw(others[i - LIFE][0], others[i - LIFE][1], &w, &h);
        if (i == LAMP_ON && p) for (int k = 1; k < PLAYERS; k++) {     // the green of the glass in another player's color, the metal round it as it is
            uint8_t *q = malloc(4u * (unsigned)(w * h)); memcpy(q, p, 4u * (unsigned)(w * h));
            for (int j = 0; j < w * h; j++) {
                uint8_t *c = q + 4 * j; int low = c[0] > c[2] ? c[0] : c[2], glass = c[1] - low; if (glass < 12) continue;
                for (int m = 0; m < 3; m++) { int v = low / 4 + (low + glass) * hud_tint[k][2 - m] / 220; c[m] = (uint8_t)(v > 255 ? 255 : v); }
            }
            hud_lamp[k] = hud_image(q, w, h);
        }
        ok &= p != 0; hud_art[i] = hud_image(p, w, h);
    }
    hud_lamp[0] = hud_art[LAMP_ON];
    ok &= hud_letters(&hud_small, "b_gui_fnt_12p_copperplate-light", 13) & hud_letters(&hud_text, "b_gui_fnt_14p_copperplate-light", 15) & hud_letters(&hud_large, "b_gui_fnt_20p_copperplate-light", 21);
    fprintf(stderr, "host: the game's frames and letters %s (%.0f ms)\n", ok ? "read" : "are not all there", (CACurrentMediaTime() - t) * 1000);
    dispatch_async(dispatch_get_main_queue(), ^{ hud_ready = ok ? 1 : -1; });
}

// ---------------------------------------------------------------- drawing with them, in the game's points, y down
static CGContextRef hud_begin(int w, int h)
{
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB(); CGContextRef g = CGBitmapContextCreate(0, (size_t)w, (size_t)h, 8, 4 * (size_t)w, cs, kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
    CGColorSpaceRelease(cs); CGContextSetInterpolationQuality(g, kCGInterpolationNone); return g;
}
static void hud_part(CGContextRef g, const HudArt *a, int sx, int sy, int sw, int sh, int x, int y, int w, int h)
{
    if (!a->im) return;
    CGImageRef p = CGImageCreateWithImageInRect(a->im, CGRectMake(sx, sy, sw, sh)); CGContextDrawImage(g, CGRectMake(x, (int)CGBitmapContextGetHeight(g) - y - h, w, h), p); CGImageRelease(p);
}
static void hud_draw(CGContextRef g, int what, int x, int y, int w, int h) { const HudArt *a = &hud_art[what]; hud_part(g, a, 0, 0, a->w, a->h, x, y, w ? w : a->w, h ? h : a->h); }
static void hud_frame(CGContextRef g, int x, int y, int w, int h)      // the frame of the game's windows, and its dark glass
{
    hud_draw(g, F_FILL, x + 2, y + 2, w - 4, h - 4);
    hud_draw(g, F_TOP, x + 4, y, w - 8, 4); hud_draw(g, F_BOT, x + 4, y + h - 4, w - 8, 4); hud_draw(g, F_L, x, y + 4, 4, h - 8); hud_draw(g, F_R, x + w - 4, y + 4, 4, h - 8);
    hud_draw(g, F_UL, x, y, 0, 0); hud_draw(g, F_UR, x + w - 4, y, 0, 0); hud_draw(g, F_LL, x, y + h - 4, 0, 0); hud_draw(g, F_LR, x + w - 4, y + h - 4, 0, 0);
}
static NSData *hud_bytes(NSString *s) { return [s dataUsingEncoding:NSWindowsCP1252StringEncoding allowLossyConversion:YES]; }
static int hud_width(const HudFont *f, NSString *s) { NSData *d = hud_bytes(s); const uint8_t *p = d.bytes; int w = 0; for (NSUInteger i = 0; i < d.length; i++) w += f->at[p[i]].w; return w; }
static void hud_write(CGContextRef g, const HudFont *f, NSString *s, int x, int y)
{
    NSData *d = hud_bytes(s); const uint8_t *p = d.bytes;
    for (NSUInteger i = 0; i < d.length; i++) { int c = p[i], w = f->at[c].w; if (w > 0 && c != ' ') hud_part(g, &f->a, f->at[c].x, f->at[c].y, w, f->high, x, y, w, f->high); x += w; }
}
static void hud_middle(CGContextRef g, const HudFont *f, NSString *s, int x, int y) { hud_write(g, f, s, x - hud_width(f, s) / 2, y); }
static void hud_end(CGContextRef g, CALayer *l) { CGImageRef im = CGBitmapContextCreateImage(g); l.contents = (__bridge id)im; CGImageRelease(im); CGContextRelease(g); }

// ---------------------------------------------------------------- what is shown
static CALayer *hud_root, *hud_box, *hud_say, *hud_panel, *hud_make, *hud_keys, *hud_down[PLAYERS], *hud_go[PLAYERS];
static CALayer *hud_layer(void) { CALayer *l = [CALayer layer]; l.magnificationFilter = l.minificationFilter = kCAFilterLinear; [hud_root addSublayer:l]; return l; }
static void hud_build(NSView *v)
{
    hud_root = [CALayer layer]; hud_root.zPosition = 100; [v.layer addSublayer:hud_root];
    hud_box = hud_layer(); hud_say = hud_layer(); hud_panel = hud_layer(); hud_make = hud_layer(); hud_keys = hud_layer(); hud_keys.zPosition = 1; for (int k = 0; k < PLAYERS; k++) { hud_down[k] = hud_layer(); hud_go[k] = hud_layer(); }
}
static void hud_place(CALayer *l, int x, int y, int w, int h, double u, CGSize sz) { l.frame = CGRectMake(x * u, sz.height - (y + h) * u, w * u, h * u); }   // u: points of the window for one of the game's
#define HUD_TOP 28                                       // below the line where the game writes its messages
static void hud_target(const PadHud *h, int cx, double u, CGSize sz)   // the name, and an enemy's life
{
    NSString *s = @(h->p[0].target); int foe = h->p[0].foe, text = hud_width(&hud_text, s), w = text + 20, tall = foe ? 35 : 24; if (foe && w < 150) w = 150;
    w += w & 1; CGContextRef g = hud_begin(w, tall); hud_frame(g, 0, 0, w, tall); hud_write(g, &hud_text, s, (w - text) / 2, 5);
    if (foe) {
        int all = w - 20, left = (int)lround((all - 2) * fmax(0, fmin(1, h->p[0].life))); CGContextSetRGBFillColor(g, 0, 0, 0, 1); CGContextFillRect(g, CGRectMake(10, tall - 21 - 7, all, 7));
        if (left > 0) hud_part(g, &hud_art[LIFE], 0, 7, 27, 5, 11, 22, left, 5);   // the red one of the game's two bars
    }
    hud_end(g, hud_box); hud_place(hud_box, cx - w / 2, HUD_TOP, w, tall, u, sz);
}
static void hud_message(const PadHud *h, int y, double u, CGSize sz)
{
    NSString *s = @(h->say); int w = hud_width(&hud_text, s) + 24, tall = 25; w += w & 1; CGContextRef g = hud_begin(w, tall);
    hud_frame(g, 0, 0, w, tall); hud_write(g, &hud_text, s, 12, 5); hud_end(g, hud_say); hud_place(hud_say, (int)(sz.width / u / 2) - w / 2, y, w, tall, u, sz);
}
static void hud_fallen(const PadHud *h, int k, int several, int cx, int y, double u, CGSize sz)   // the game's "Respawn as Ghost", for one of the players
{
    NSString *s = several ? [NSString stringWithFormat:@"Player %d:  A: Respawn as Ghost", k + 1] : @"A: Respawn as Ghost"; int w = hud_width(&hud_text, s) + 24, tall = 25; w += w & 1;
    CGContextRef g = hud_begin(w, tall); hud_frame(g, 0, 0, w, tall); hud_write(g, &hud_text, s, 12, 5); hud_end(g, hud_down[k]); hud_place(hud_down[k], cx - w / 2, y, w, tall, u, sz);
}
static void hud_leaving(int k, float way, int cx, int y, double u, CGSize sz)   // Menu is held: how long until they have dropped out
{
    NSString *s = [NSString stringWithFormat:@"Player %d:   Keep holding Menu to drop out", k + 1]; int text = hud_width(&hud_text, s), w = text + 50, tall = 41; w += w & 1;
    CGContextRef g = hud_begin(w, tall); hud_frame(g, 0, 0, w, tall); hud_part(g, &hud_lamp[k], 0, 0, 16, 16, 12, 5, 16, 16); hud_write(g, &hud_text, s, 36, 5);
    CGContextSetRGBFillColor(g, 0, 0, 0, 1); CGContextFillRect(g, CGRectMake(12, 9, w - 24, 7)); const uint8_t *t = hud_tint[k];
    CGContextSetRGBFillColor(g, t[0] / 255.0, t[1] / 255.0, t[2] / 255.0, 1); CGContextFillRect(g, CGRectMake(13, 10, (w - 26) * fmin(1, way), 5));
    hud_end(g, hud_go[k]); hud_place(hud_go[k], cx - w / 2, y, w, tall, u, sz);
}
static void hud_orders(const PadHud *h, double u, CGSize sz)   // ten buttons round the name of the one they are for, each where the stick points for it
{
    static NSString *const words[ORDERS] = {@"Move Freely", @"Engage", @"Hold Ground", @"Fight Freely", @"Defend", @"Hold Fire", @"Closest", @"Farthest", @"Weakest", @"Strongest"};   // the game's own names for them
    static const struct { int col, row; } at[ORDERS] = {{0, 0}, {1, 0}, {2, 0}, {2, 1}, {2, 2}, {2, 3}, {1, 3}, {0, 3}, {0, 2}, {0, 1}};
    enum { W = 142, H = 32, GAP = 8, EDGE = 18, TITLE = 14, FIRST = 66, SECOND = 128, ALL = 2 * EDGE + 3 * W + 2 * GAP, TALL = SECOND + 3 * (H + 6) + 40 };
    CGContextRef g = hud_begin(ALL, TALL); hud_frame(g, 0, 0, ALL, TALL); hud_middle(g, &hud_large, @"Orders", ALL / 2, TITLE);
    hud_middle(g, &hud_text, @"Movement", ALL / 2, FIRST - 19); hud_middle(g, &hud_text, @"Target", EDGE + W / 2, SECOND - 19); hud_middle(g, &hud_text, @"Attack", ALL - EDGE - W / 2, SECOND - 19);
    for (int i = 0; i < ORDERS; i++) {
        int x = EDGE + at[i].col * (W + GAP), y = at[i].row ? SECOND + (at[i].row - 1) * (H + 6) : FIRST, b = h->at == i ? H_LT : B_LT;
        hud_draw(g, b, x, y, 0, 0); hud_draw(g, b + 1, x + 16, y, W - 32, H); hud_draw(g, b + 2, x + W - 16, y, 0, 0);
        hud_draw(g, h->set >> i & 1 ? LAMP_ON : LAMP_OFF, x + 8, y + 8, 0, 0); hud_write(g, &hud_text, words[i], x + 30, y + 9);
    }
    NSString *who = @(h->who); int cx = ALL / 2, y = SECOND + H - 9; hud_middle(g, hud_width(&hud_text, who) > W - 50 ? &hud_small : &hud_text, who, cx, y + 1);
    if (h->many) { hud_draw(g, ARROW_L, cx - W / 2, y, 0, 0); hud_draw(g, ARROW_R, cx + W / 2 - 16, y, 0, 0); }
    hud_middle(g, &hud_small, h->many ? @"A: Give order     D-pad: For whom     B: Close" : @"A: Give order     B: Close", cx, TALL - 25);
    hud_end(g, hud_panel); hud_place(hud_panel, (int)(sz.width / u / 2) - ALL / 2, (int)(sz.height / u / 2) - TALL / 2, ALL, TALL, u, sz);
}
static void hud_plate(CGContextRef g, int over, NSString *s, int x, int y, int w)   // the small button of the game's windows
{
    int b = over ? SH_LT : S_LT; hud_draw(g, b, x, y, 0, 0); hud_draw(g, b + 1, x + 16, y, w - 32, 16); hud_draw(g, b + 2, x + w - 16, y, 0, 0); hud_middle(g, &hud_small, s, x + w / 2, y + 2);
}
static void hud_picker(const PadHud *h, double u, CGSize sz)   // "Select Character" as in the multiplayer game: who was saved, with portrait, class and skills
{
    enum { L = 20, W = MAKE_W - 2 * L, T = 50, ROWS = 4, STEP = 40, TALL = 24 + ROWS * STEP + 6, BAR = L + W - 20 };
    static int from; int n = h->make.saved, at = h->make.at, pick = h->make.pick; if (from > at) from = at; if (from < at - ROWS + 1) from = at - ROWS + 1; if (from > n - ROWS) from = n > ROWS ? n - ROWS : 0;
    CGContextRef g = hud_begin(MAKE_W, MAKE_H); hud_frame(g, 0, 0, MAKE_W, MAKE_H); hud_frame(g, L, T, W, TALL); hud_middle(g, &hud_large, @"Select Character", MAKE_W / 2, 18);
    int lamp = hud_width(&hud_large, @"Select Character") / 2 + 26; hud_part(g, &hud_lamp[h->make.player], 0, 0, 16, 16, MAKE_W / 2 - lamp, 20, 16, 16); hud_part(g, &hud_lamp[h->make.player], 0, 0, 16, 16, MAKE_W / 2 + lamp - 16, 20, 16, 16);
    hud_write(g, &hud_text, @"Character", L + 12, T + 7); hud_write(g, &hud_text, @"Class", L + 240, T + 7); hud_write(g, &hud_text, @"Skills", L + 440, T + 7);
    for (int i = 0; i < ROWS && from + i < n && from + i < SAVED; i++) {
        static PadSaved s; memcpy(&s, (const void *)&pad_saved[from + i], sizeof s); s.name[sizeof s.name - 1] = s.kind[sizeof s.kind - 1] = 0;
        int y = T + 25 + i * STEP, x = L + 8, w = BAR - 6 - x; CGContextSetAlpha(g, 0.3); hud_draw(g, ROW, x, y + 3, w, 32); CGContextSetAlpha(g, s.fits ? 1 : 0.4);
        if (s.w > 0 && s.h > 0 && s.w <= FACE && s.h <= FACE) {
            uint8_t *p = malloc(4u * (unsigned)(s.w * s.h)); for (int r = 0; r < s.h; r++) memcpy(p + 4 * s.w * r, s.px + s.w * (s.h - 1 - r), 4u * (unsigned)s.w);   /* the lowest row is first */
            for (int k = 0; k < s.w * s.h; k++) p[4 * k + 3] = 255;
            HudArt f = hud_image(p, s.w, s.h); CGContextSetInterpolationQuality(g, kCGInterpolationHigh); hud_part(g, &f, 0, 0, s.w * 39 / 64, s.h * 46 / 64, x + 9, y + 3, 27, 32); CGContextSetInterpolationQuality(g, kCGInterpolationNone); CGImageRelease(f.im);   // the part the game shows of it
        }
        NSString *name = [[NSString alloc] initWithCString:s.name encoding:NSWindowsCP1252StringEncoding] ?: @"", *kind = [[NSString alloc] initWithCString:s.kind encoding:NSWindowsCP1252StringEncoding] ?: @"";
        hud_write(g, &hud_small, name, x + 46, y + 13); hud_write(g, &hud_small, kind, L + 240, y + 13);
        for (int k = 0; k < SKILLS; k++) { hud_draw(g, MELEE + k, L + 440 + k * 50, y + 11, 16, 16); hud_write(g, &hud_small, [NSString stringWithFormat:@"%d", s.skill[k]], L + 460 + k * 50, y + 13); }
        CGContextSetAlpha(g, 1);
        if (from + i == at) {                            // the game's green border
            int b = MAKE_H - y - STEP + 1, tall = STEP - 2; CGContextSetRGBFillColor(g, 0, 1, 0, pick == PICK_LIST ? 1 : 0.45);
            CGContextFillRect(g, CGRectMake(x, b, w, 1)); CGContextFillRect(g, CGRectMake(x, b + tall - 1, w, 1)); CGContextFillRect(g, CGRectMake(x, b, 1, tall)); CGContextFillRect(g, CGRectMake(x + w - 1, b, 1, tall));
        }
    }
    if (n > ROWS) {                                      // the bar beside a longer list
        int y = T + 25, tall = ROWS * STEP, run = tall - 32, knob = run * ROWS / n, top = (run - knob) * from / (n - ROWS); if (knob < 16) knob = 16;
        hud_draw(g, UP, BAR, y, 16, 16); hud_draw(g, SLIDE, BAR, y + 16, 16, run); hud_draw(g, DOWN, BAR, y + tall - 16, 16, 16);
        hud_draw(g, KNOB_T, BAR, y + 16 + top, 16, 4); hud_draw(g, KNOB_M, BAR, y + 20 + top, 16, knob - 8); hud_draw(g, KNOB_B, BAR, y + 12 + top + knob, 16, 4);
    }
    int y = T + TALL + 6, x = MAKE_W / 2; hud_plate(g, pick == PICK_ACCEPT, @"Accept", x - 250, y, 140); CGContextSetAlpha(g, h->make.news ? 1 : 0.35); hud_plate(g, pick == PICK_NEW, @"Create New Character", x - 100, y, 200); CGContextSetAlpha(g, 1); hud_plate(g, pick == PICK_CANCEL, @"Cancel", x + 110, y, 140);
    hud_middle(g, &hud_small, h->make.note[0] ? @(h->make.note) : @"D-pad: Choose     A: Accept     Y: Create new character     B: Cancel", x, MAKE_H - 17);
    hud_end(g, hud_make); uint32_t mw, mh; dsr_mode_size(&mw, &mh); hud_place(hud_make, (int)mw / 2 - MAKE_W / 2, (int)mh / 2 - MAKE_H / 2, MAKE_W, MAKE_H, u, sz);
}
static void hud_maker(const PadHud *h, double u, CGSize sz)   // "Create New Character" as in the multiplayer game: the name, the character in its box (the game draws it: creator.c), what it looks like
{
    static NSString *const words[] = {@"Character", @"Head", @"Skin", @"Hair", @"Shirt", @"Pants"};
    enum { L = 20, LW = 190, R = MAKE_BOX_X + MAKE_BOX_W + 20, RW = 190 }; int bx = MAKE_BOX_X, by = MAKE_BOX_Y, bw = MAKE_BOX_W, bh = MAKE_BOX_H, row = h->make.row;
    CGContextRef g = hud_begin(MAKE_W, MAKE_H); hud_frame(g, 0, 0, MAKE_W, MAKE_H);
    CGContextClearRect(g, CGRectMake(bx, MAKE_H - by - bh, bw, bh));
    hud_middle(g, &hud_large, @"Create New Character", MAKE_W / 2, 20);
    int lamp = hud_width(&hud_large, @"Create New Character") / 2 + 26; hud_part(g, &hud_lamp[h->make.player], 0, 0, 16, 16, MAKE_W / 2 - lamp, 22, 16, 16); hud_part(g, &hud_lamp[h->make.player], 0, 0, 16, 16, MAKE_W / 2 + lamp - 16, 22, 16, 16);
    hud_draw(g, F_TOP, bx + 4, by, bw - 8, 4); hud_draw(g, F_BOT, bx + 4, by + bh - 4, bw - 8, 4); hud_draw(g, F_L, bx, by + 4, 4, bh - 8); hud_draw(g, F_R, bx + bw - 4, by + 4, 4, bh - 8);
    hud_draw(g, F_UL, bx, by, 0, 0); hud_draw(g, F_UR, bx + bw - 4, by, 0, 0); hud_draw(g, F_LL, bx, by + bh - 4, 0, 0); hud_draw(g, F_LR, bx + bw - 4, by + bh - 4, 0, 0);
    // the name
    int over = row == MAKE_NAMED, ny = by + 74; NSString *name = [[NSString alloc] initWithCString:h->make.name encoding:NSWindowsCP1252StringEncoding] ?: @"";
    hud_middle(g, &hud_small, @"Enter Hero Name", L + LW / 2, ny - 20); hud_frame(g, L + 18, ny, LW - 36, 24);
    if (over) hud_plate(g, 1, @"", L + 22, ny + 4, LW - 44);
    hud_middle(g, &hud_small, name, L + LW / 2, ny + 6);
    if (over) hud_middle(g, &hud_small, @"A: Write it     X: Another", L + LW / 2, ny + 32);
    // the looks
    hud_frame(g, R, by, RW, bh);
    for (int i = 0; i <= MAKE_PANTS; i++) {
        int y = by + 17 + i * 26, on = h->make.rows >> i & 1, at = row == i; CGContextSetAlpha(g, on ? 1 : 0.35);
        if (at) hud_plate(g, 0, words[i], R + 36, y, RW - 72); else hud_middle(g, &hud_small, words[i], R + RW / 2, y + 2);
        hud_draw(g, at && h->make.left ? HOVER_L : ARROW_L, R + 18, y, 0, 0); hud_draw(g, at && !h->make.left ? HOVER_R : ARROW_R, R + RW - 34, y, 0, 0); CGContextSetAlpha(g, 1);
    }
    hud_plate(g, row == MAKE_ACCEPT, @"Accept", MAKE_W / 2 - 148, by + bh + 10, 140); hud_plate(g, row == MAKE_CANCEL, @"Cancel", MAKE_W / 2 + 8, by + bh + 10, 140);
    hud_middle(g, &hud_small, h->make.note[0] ? @(h->make.note) : @"D-pad: Choose     A: Change     LB, RB: Turn     Y: Random look     Menu: Accept     B: Cancel", MAKE_W / 2, MAKE_H - 21);
    hud_end(g, hud_make); uint32_t mw, mh; dsr_mode_size(&mw, &mh); hud_place(hud_make, (int)mw / 2 - MAKE_W / 2, (int)mh / 2 - MAKE_H / 2, MAKE_W, MAKE_H, u, sz);
}
static void hud_keyboard(const PadHud *h, int half, double u, CGSize sz)   // the keyboard on the screen: the text, the keys, and what can be done with it, each with its button (runtime/win32/keys.c)
{
    enum { KEY = 32, STEP = 36, EDGE = 14, W = 2 * EDGE + KEY_COLS * STEP - 4, TITLE = 12, FIELD = 36, KEYS = 68, ACTS = KEYS + KEY_ROWS * STEP + 2, TALL = ACTS + 46 };
    const PadKeys *k = &h->keys; static NSString *const pages[] = {@"Letters", @"Signs", @"Accents", @"Numbers"}; CGContextRef g = hud_begin(W, TALL); hud_frame(g, 0, 0, W, TALL); hud_draw(g, F_FILL, 2, 2, W - 4, TALL - 4);
    NSString *title = @(k->title); int lamp = hud_width(&hud_text, title) / 2 + 26; hud_middle(g, &hud_text, title, W / 2, TITLE);
    hud_part(g, &hud_lamp[k->player], 0, 0, 16, 16, W / 2 - lamp, TITLE - 1, 16, 16); hud_part(g, &hud_lamp[k->player], 0, 0, 16, 16, W / 2 + lamp - 16, TITLE - 1, 16, 16);
    hud_frame(g, EDGE, FIELD, W - 2 * EDGE, 24);                         // the text; of a long one the end that is written at
    NSString *all = [[NSString alloc] initWithCString:k->text encoding:NSWindowsCP1252StringEncoding] ?: @"", *s = all; int room = W - 2 * EDGE - 20, from = 0, caret = k->caret < 0 || k->caret > (int)all.length ? (int)all.length : k->caret;
    while (from < caret && hud_width(&hud_text, [all substringWithRange:NSMakeRange((NSUInteger)from, (NSUInteger)(caret - from))]) > room) from++;
    s = [all substringFromIndex:(NSUInteger)from]; while (s.length && hud_width(&hud_text, s) > room) s = [s substringToIndex:s.length - 1];
    if (k->given && s.length) { CGContextSetRGBFillColor(g, 0.25, 0.4, 0.2, 1); CGContextFillRect(g, CGRectMake(EDGE + 7, TALL - FIELD - 20, hud_width(&hud_text, s) + 6, 16)); }   // suggested: the first letter takes its place
    hud_write(g, &hud_text, s, EDGE + 10, FIELD + 5);
    int x = EDGE + 10 + hud_width(&hud_text, [all substringWithRange:NSMakeRange((NSUInteger)from, (NSUInteger)(caret - from))]); CGContextSetRGBFillColor(g, 1, 1, 1, 1); CGContextFillRect(g, CGRectMake(x + (k->given ? 4 : 1), TALL - FIELD - 19, 1, 14));
    for (int r = 0; r < KEY_ROWS; r++) for (int c = 0; c < KEY_COLS; c++) {
        uint8_t ch = (uint8_t)keys_rows[k->page][r][c]; if (ch == ' ') continue;
        int at = k->row == r && k->col == c, b = at ? H_LT : B_LT, px = EDGE + c * STEP, py = KEYS + r * STEP; char t[2] = {(char)ch, 0}; NSString *one = [[NSString alloc] initWithCString:t encoding:NSWindowsCP1252StringEncoding] ?: @"";
        if (k->caps && ![one isEqualToString:@"ß"]) one = one.uppercaseString;
        CGContextSetAlpha(g, k->off[r * KEY_COLS + c] ? 0.3 : 1); hud_draw(g, b, px, py, 0, 0); hud_draw(g, b + 2, px + KEY - 16, py, 0, 0); int fine = k->page == KEYS_ACCENTS; hud_middle(g, fine ? &hud_text : &hud_large, one, px + KEY / 2, py + (fine ? 9 : 6));   // the large letters have no good small accents
        CGContextSetAlpha(g, 1);
    }
    NSString *const words[KEY_ACTIONS] = {k->caps ? @"Small" : @"Capitals", pages[k->next], @"Space", @"Delete", @"Done"}, *const by[KEY_ACTIONS] = {@"LB", @"RB", @"Y", @"X", @"Menu"};
    for (int i = 0; i < KEY_ACTIONS; i++) { int px = EDGE + i * 2 * STEP; CGContextSetAlpha(g, k->idle >> i & 1 ? 0.3 : 1); hud_plate(g, k->row == KEY_ROWS && k->col / 2 == i, words[i], px, ACTS, 2 * STEP - 4); hud_middle(g, &hud_small, by[i], px + STEP - 2, ACTS + 18); }
    CGContextSetAlpha(g, 1); hud_end(g, hud_keys);
    uint32_t mw, mh; dsr_mode_size(&mw, &mh); int side = !half || k->player > 1 ? 0 : (k->player == 0) == (half == 1) ? -1 : 1, top = k->bottom ? k->top : (int)mh / 2 - MAKE_H / 2, low = k->bottom ? k->bottom : top + MAKE_H;
    int at = (int)mw / 2 + side * (int)mw / 4 - W / 2, y = low + 10; if (!side && k->bottom) at = k->middle - W / 2; if (at > (int)mw - W - 4) at = (int)mw - W - 4; if (at < 4) at = 4;
    if (y + TALL > (int)mh - 4) y = k->bottom && top - 10 - TALL >= 4 ? top - 10 - TALL : (int)mh - TALL - 4;   // under the box, else over it, else at the bottom
    hud_place(hud_keys, at, y, W, TALL, u, sz);
}
static void hud_update(NSView *v)
{
    static uint32_t seq = ~0u; static CGSize size; static uint32_t wide; static int bars; if (!v.layer || hud_ready != 1) return;
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); double now = ts.tv_sec + ts.tv_nsec / 1e9;
    PadHud h; memcpy(&h, (const void *)&pad_hud, sizeof h); h.say[sizeof h.say - 1] = h.who[sizeof h.who - 1] = h.make.note[sizeof h.make.note - 1] = 0;
    int live = pad_state.connected && now - pad_state.seen < 0.5, name = 0, there = 0;
    for (int k = 0; k < PLAYERS; k++) there += h.players >> k & 1;
    h.p[0].target[sizeof h.p[0].target - 1] = 0; name = live && there < 2 && h.p[0].target[0] && pad_state.in_game == 1;   // one player only: with several, the rings on the ground say who is after what
    double left = live ? h.say_until - now : 0; int downs = 0, half = pad_state.split; static int halves; for (int k = 0; k < PLAYERS; k++) if (live && h.p[k].down && !h.make.open && pad_state.in_game == 1) downs |= 1 << k;
    int goes = 0; for (int k = 1; k < PLAYERS; k++) if (live && pad_state.p[k].leaving > 0) goes |= 1 << k;
    int keys = pad_state.connected && h.keys.open; h.keys.title[sizeof h.keys.title - 1] = h.keys.text[sizeof h.keys.text - 1] = 0;   // in the front end, too
    if (!hud_root) { if (!keys && (!live || (!name && !downs && !goes && left <= 0 && !h.orders && !h.make.open))) return; hud_build(v); }
    CGSize sz = v.bounds.size; uint32_t mw, mh; dsr_mode_size(&mw, &mh); if (!mw || !mh) return;
    int changed = seq != h.seq || !CGSizeEqualToSize(size, sz) || wide != mw || half != halves; halves = half; seq = h.seq; size = sz; wide = mw;
    double u = fmin(sz.width / mw, sz.height / mh); CGRect in = CGRectMake((sz.width - mw * u) / 2, (sz.height - mh * u) / 2, mw * u, mh * u); sz = in.size;   // where the game's picture is (main.m: as large as fits)
    [CATransaction begin]; [CATransaction setDisableActions:YES];
    hud_root.hidden = !keys && !name && !downs && !goes && left <= 0 && !(live && (h.orders || h.make.open));
    if (!hud_root.hidden) {
        hud_root.frame = in; int bar = h.p[0].foe ? (int)(h.p[0].life * 256) : -1; hud_box.hidden = !name;
        if (name && (changed || bar != bars)) { bars = bar; hud_target(&h, (int)mw / 2, u, sz); }
        if (changed) hud_message(&h, there < 2 ? HUD_TOP + 45 : HUD_TOP, u, sz);
        for (int k = 0, line = 0; k < PLAYERS; k++) {
            hud_down[k].hidden = !(downs >> k & 1); if (hud_down[k].hidden) continue;
            int side = !half || k > 1 ? 0 : (k == 0) == (half == 1) ? -1 : 1; if (changed) hud_fallen(&h, k, there > 1, (int)mw / 2 + side * (int)mw / 4, (int)mh * 3 / 5 + (side ? 0 : line++) * 30, u, sz);
        }
        for (int k = 1, line = 0; k < PLAYERS; k++) {
            hud_go[k].hidden = !(goes >> k & 1); if (hud_go[k].hidden) continue;
            int side = !half || k > 1 ? 0 : half == 1 ? 1 : -1; hud_leaving(k, pad_state.p[k].leaving, (int)mw / 2 + side * (int)mw / 4, (int)mh * 7 / 10 + (side ? 0 : line++) * 46, u, sz);
        }
        hud_say.opacity = left <= 0 || h.orders || h.make.open ? 0 : left < 0.4 ? left / 0.4 : 1;
        hud_panel.hidden = !(live && h.orders); if (changed && h.orders) hud_orders(&h, u, sz);
        hud_make.hidden = !(live && h.make.open); if (changed && h.make.open) (h.make.pick ? hud_picker : hud_maker)(&h, u, sz);
        hud_keys.hidden = !keys; if (changed && keys) hud_keyboard(&h, live ? half : 0, u, sz);
    }
    [CATransaction commit];
}
static void hud_start(NSView *v)                        // looks 30 times a second, while there is a controller
{
    static dispatch_source_t t; if (t) return;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{ hud_load(); });
    t = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
    dispatch_source_set_timer(t, DISPATCH_TIME_NOW, 33 * NSEC_PER_MSEC, 5 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(t, ^{ if (pad_state.connected || (hud_root && !hud_root.hidden)) hud_update(v); }); dispatch_resume(t);
}
static void hud_shot(NSView *v, const char *path)       // test mode, "hud:<png>": draws it over the picture that is there already
{
    NSBitmapImageRep *under = [NSBitmapImageRep imageRepWithData:[NSData dataWithContentsOfFile:@(path)]]; CGSize sz = hud_root.bounds.size; if (!under || !hud_root || hud_root.hidden) { fprintf(stderr, "DungeonSiegeNative: hud: nothing to show\n"); return; }
    size_t w = (size_t)under.pixelsWide, hh = (size_t)under.pixelsHigh; CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef cg = CGBitmapContextCreate(NULL, w, hh, 8, w * 4, cs, kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
    CGContextDrawImage(cg, CGRectMake(0, 0, w, hh), under.CGImage); CGContextScaleCTM(cg, w / sz.width, hh / sz.height); [hud_root renderInContext:cg];
    CGImageRef img = CGBitmapContextCreateImage(cg); [[[[NSBitmapImageRep alloc] initWithCGImage:img] representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:@(path) atomically:YES];
    CGImageRelease(img); CGContextRelease(cg); CGColorSpaceRelease(cs); fprintf(stderr, "DungeonSiegeNative: hud: drawn over %s\n", path);
}
