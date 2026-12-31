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
enum { F_UL, F_TOP, F_UR, F_L, F_R, F_LL, F_BOT, F_LR, F_FILL, B_LT, B_MID, B_RT, H_LT, H_MID, H_RT, LAMP_OFF, LAMP_ON, ARROW_L, ARROW_R, LIFE, ARTS };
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
        "button5_lt_hov", "button5_center_hov", "button5_rt_hov", "crystal_off_up", "crystal_on_up", "button_left_up", "button_right_up", 0};
    double t = CACurrentMediaTime(); int ok = 1;
    for (int i = 0; i < ARTS; i++) {
        char nm[80]; snprintf(nm, sizeof nm, "b_gui_cmn_%s", names[i] ?: ""); int w, h;
        uint8_t *p = names[i] ? hud_raw("common", nm, &w, &h) : hud_raw("in_game/menus", "b_gui_ig_mnu_status_bars", &w, &h);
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
static CALayer *hud_root, *hud_box[PLAYERS], *hud_say, *hud_panel;
static CALayer *hud_layer(void) { CALayer *l = [CALayer layer]; l.magnificationFilter = l.minificationFilter = kCAFilterLinear; [hud_root addSublayer:l]; return l; }
static void hud_build(NSView *v)
{
    hud_root = [CALayer layer]; hud_root.zPosition = 100; [v.layer addSublayer:hud_root];
    for (int k = 0; k < PLAYERS; k++) hud_box[k] = hud_layer();
    hud_say = hud_layer(); hud_panel = hud_layer();
}
static void hud_place(CALayer *l, int x, int y, int w, int h, double u, CGSize sz) { l.frame = CGRectMake(x * u, sz.height - (y + h) * u, w * u, h * u); }   // u: points of the window for one of the game's
#define HUD_TOP 28                                       // below the line where the game writes its messages
static void hud_target(int k, const PadHud *h, int several, int cx, double u, CGSize sz)   // the name, a lamp in the player's color when there are several, and an enemy's life
{
    NSString *s = @(h->p[k].target); int foe = h->p[k].foe, lamp = several ? 20 : 0, text = hud_width(&hud_text, s), w = text + lamp + 20, tall = foe ? 35 : 24; if (foe && w < 150) w = 150;
    w += w & 1; CGContextRef g = hud_begin(w, tall); hud_frame(g, 0, 0, w, tall); int x = (w - text - lamp) / 2;
    if (lamp) hud_part(g, &hud_lamp[k], 0, 0, hud_lamp[k].w, hud_lamp[k].h, x, 4, 16, 16);
    hud_write(g, &hud_text, s, x + lamp, 5);
    if (foe) {
        int all = w - 20, left = (int)lround((all - 2) * fmax(0, fmin(1, h->p[k].life))); CGContextSetRGBFillColor(g, 0, 0, 0, 1); CGContextFillRect(g, CGRectMake(10, tall - 21 - 7, all, 7));
        if (left > 0) hud_part(g, &hud_art[LIFE], 0, 7, 27, 5, 11, 22, left, 5);   // the red one of the game's two bars
    }
    hud_end(g, hud_box[k]); hud_place(hud_box[k], cx - w / 2, HUD_TOP, w, tall, u, sz);
}
static void hud_message(const PadHud *h, int y, double u, CGSize sz)
{
    NSString *s = @(h->say); int w = hud_width(&hud_text, s) + 24, tall = 25; w += w & 1; CGContextRef g = hud_begin(w, tall);
    hud_frame(g, 0, 0, w, tall); hud_write(g, &hud_text, s, 12, 5); hud_end(g, hud_say); hud_place(hud_say, (int)(sz.width / u / 2) - w / 2, y, w, tall, u, sz);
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
static void hud_update(NSView *v)
{
    static uint32_t seq = ~0u; static CGSize size; static uint32_t wide; static int bars[PLAYERS]; if (!v.layer || hud_ready != 1) return;
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); double now = ts.tv_sec + ts.tv_nsec / 1e9;
    PadHud h; memcpy(&h, (const void *)&pad_hud, sizeof h); h.say[sizeof h.say - 1] = h.who[sizeof h.who - 1] = 0;
    int live = pad_state.connected && now - pad_state.seen < 0.5, name = 0, there = 0;
    for (int k = 0; k < PLAYERS; k++) { h.p[k].target[sizeof h.p[k].target - 1] = 0; if (live && h.p[k].target[0] && pad_state.in_game == 1) name |= 1 << k; there += h.players >> k & 1; }
    double left = live ? h.say_until - now : 0;
    if (!hud_root) { if (!live || (!name && left <= 0 && !h.orders)) return; hud_build(v); }
    CGSize sz = v.bounds.size; uint32_t mw, mh; dsr_mode_size(&mw, &mh); if (!mw || !mh) return;
    int changed = seq != h.seq || !CGSizeEqualToSize(size, sz) || wide != mw; seq = h.seq; size = sz; wide = mw;
    double u = fmin(sz.width / mw, sz.height / mh); CGRect in = CGRectMake((sz.width - mw * u) / 2, (sz.height - mh * u) / 2, mw * u, mh * u); sz = in.size;   // where the game's picture is (main.m: as large as fits)
    [CATransaction begin]; [CATransaction setDisableActions:YES];
    hud_root.hidden = !name && left <= 0 && !(live && h.orders);
    if (!hud_root.hidden) {
        hud_root.frame = in; int pitch = (int)(mw * (there > 2 ? 0.19 : 0.24)), x = (int)mw / 2 - pitch * (there - 1) / 2;   // side by side, in the order of the players
        for (int k = 0; k < PLAYERS; k++) {
            int on = name >> k & 1, bar = h.p[k].foe ? (int)(h.p[k].life * 256) : -1; hud_box[k].hidden = !on;
            if (on && (changed || bar != bars[k])) { bars[k] = bar; hud_target(k, &h, there > 1, there > 1 ? x : (int)mw / 2, u, sz); }
            x += h.players >> k & 1 ? pitch : 0;
        }
        if (changed) hud_message(&h, HUD_TOP + 45, u, sz);
        hud_say.opacity = left <= 0 || h.orders ? 0 : left < 0.4 ? left / 0.4 : 1;
        hud_panel.hidden = !(live && h.orders); if (changed && h.orders) hud_orders(&h, u, sz);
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
    NSBitmapImageRep *under = [NSBitmapImageRep imageRepWithData:[NSData dataWithContentsOfFile:@(path)]]; CGSize sz = v.bounds.size; if (!under || !hud_root || hud_root.hidden) { fprintf(stderr, "DungeonSiegeNative: hud: nothing to show\n"); return; }
    size_t w = (size_t)under.pixelsWide, hh = (size_t)under.pixelsHigh; CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef cg = CGBitmapContextCreate(NULL, w, hh, 8, w * 4, cs, kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
    CGContextDrawImage(cg, CGRectMake(0, 0, w, hh), under.CGImage); CGContextScaleCTM(cg, w / sz.width, hh / sz.height); [hud_root renderInContext:cg];
    CGImageRef img = CGBitmapContextCreateImage(cg); [[[[NSBitmapImageRep alloc] initWithCGImage:img] representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:@(path) atomically:YES];
    CGImageRelease(img); CGContextRelease(cg); CGColorSpaceRelease(cs); fprintf(stderr, "DungeonSiegeNative: hud: drawn over %s\n", path);
}
