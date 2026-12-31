// What a controller needs to see over the game (included by main.m after controller.h): the name of the one the hero is
// about to go for with its life, short messages, and the orders wheel. Core Animation layers over the game's Metal layer,
// filled from pad_hud (runtime/win32/play.c). Without a controller none of it is ever made.
#import <QuartzCore/QuartzCore.h>

static CALayer *hud_root, *hud_box[PLAYERS], *hud_bar[PLAYERS], *hud_life[PLAYERS]; static CATextLayer *hud_name[PLAYERS], *hud_say;
static CALayer *hud_wheel; static CAShapeLayer *hud_wedge[ORDERS]; static CATextLayer *hud_word[ORDERS], *hud_group[3], *hud_who, *hud_help;

static CGColorRef hud_rgb(double r, double g, double b, double a) { return [NSColor colorWithSRGBRed:r green:g blue:b alpha:a].CGColor; }
static CATextLayer *hud_text(CALayer *in, int bold, CGColorRef color)
{
    CATextLayer *t = [CATextLayer layer]; NSFont *f = [NSFont fontWithName:bold ? @"Palatino-Bold" : @"Palatino-Roman" size:16] ?: [NSFont boldSystemFontOfSize:16];
    t.font = (__bridge CFTypeRef)f; t.foregroundColor = color; t.alignmentMode = kCAAlignmentCenter; t.contentsScale = 2; t.wrapped = NO;
    t.shadowOpacity = 0.95; t.shadowRadius = 2; t.shadowOffset = CGSizeMake(0, -1); t.shadowColor = hud_rgb(0, 0, 0, 1);
    [in addSublayer:t]; return t;
}
static void hud_put(CATextLayer *t, NSString *s, double size, double x, double y, double w, int lines)   // centred on x, y
{
    double h = size * 1.28 * lines; t.string = s; t.fontSize = size; t.frame = CGRectMake(x - w / 2, y - h / 2, w, h);
}
static void hud_build(NSView *v)
{
    hud_root = [CALayer layer]; hud_root.zPosition = 100; [v.layer addSublayer:hud_root];
    for (int k = 0; k < PLAYERS; k++) {
        CALayer *b = hud_box[k] = [CALayer layer]; b.backgroundColor = hud_rgb(0.07, 0.06, 0.05, 0.62); b.cornerRadius = 5; b.borderWidth = k ? 2 : 1; [hud_root addSublayer:b];
        b.borderColor = k == 1 ? hud_rgb(0.24, 0.61, 1, 1) : k == 2 ? hud_rgb(1, 0.63, 0.12, 1) : k == 3 ? hud_rgb(0.75, 0.38, 1, 1) : hud_rgb(0.62, 0.47, 0.25, 0.8);   // as the ring under their character (play.c)
        hud_name[k] = hud_text(b, 1, hud_rgb(0.96, 0.90, 0.76, 1));
        hud_bar[k] = [CALayer layer]; hud_bar[k].backgroundColor = hud_rgb(0.18, 0.03, 0.03, 1); [b addSublayer:hud_bar[k]];
        hud_life[k] = [CALayer layer]; hud_life[k].backgroundColor = hud_rgb(0.80, 0.10, 0.08, 1); [hud_bar[k] addSublayer:hud_life[k]];
    }
    hud_say = hud_text(hud_root, 1, hud_rgb(1, 0.9, 0.62, 1));
    hud_wheel = [CALayer layer]; [hud_root addSublayer:hud_wheel];
    for (int i = 0; i < ORDERS; i++) { hud_wedge[i] = [CAShapeLayer layer]; hud_wedge[i].lineWidth = 2; [hud_wheel addSublayer:hud_wedge[i]]; }
    for (int i = 0; i < ORDERS; i++) hud_word[i] = hud_text(hud_wheel, 1, hud_rgb(1, 1, 1, 1));
    for (int i = 0; i < 3; i++) hud_group[i] = hud_text(hud_wheel, 1, hud_rgb(1, 0.9, 0.62, 1));
    hud_who = hud_text(hud_wheel, 1, hud_rgb(1, 0.94, 0.80, 1)); hud_help = hud_text(hud_wheel, 0, hud_rgb(0.95, 0.90, 0.80, 1));
}
static void hud_orders(const PadHud *h, CGSize sz)
{
    static NSString *const words[ORDERS] = {@"Move\nFreely", @"Engage", @"Hold\nGround", @"Fight\nFreely", @"Defend", @"Hold\nFire", @"Closest", @"Farthest", @"Weakest", @"Strongest"};   // the game's own names for them
    static NSString *const groups[3] = {@"Movement", @"Attack", @"Target"}; static const double middle[3] = {0, 108, 234};
    double R = fmin(sz.height * 0.31, sz.width * 0.24), r = R * 0.44, cx = sz.width / 2, cy = sz.height * 0.53, u = R / 10;
    for (int i = 0; i < ORDERS; i++) {
        double mid = i * 36 - 36, gap = i == 0 || i == 3 || i == 6 ? 3.4 : 0.8, end = i == 2 || i == 5 || i == 9 ? 3.4 : 0.8;   // degrees, clockwise from the top; a wider gap between the three groups
        double a = (90 - (mid - 18 + gap)) * M_PI / 180, b = (90 - (mid + 18 - end)) * M_PI / 180, t = mid * M_PI / 180;
        CGMutablePathRef p = CGPathCreateMutable(); CGPathAddArc(p, 0, cx, cy, R, a, b, true); CGPathAddArc(p, 0, cx, cy, r, b, a, false); CGPathCloseSubpath(p);
        int at = h->at == i, set = h->set >> i & 1; hud_wedge[i].path = p; CGPathRelease(p);
        hud_wedge[i].fillColor = set ? hud_rgb(0.46, 0.31, 0.08, 0.93) : hud_rgb(0.08, 0.07, 0.06, 0.88);
        hud_wedge[i].strokeColor = at ? hud_rgb(1, 0.88, 0.50, 1) : hud_rgb(0.50, 0.38, 0.20, 1); hud_wedge[i].lineWidth = at ? 4 : 1.5; hud_wedge[i].zPosition = at;
        int two = [words[i] containsString:@"\n"]; hud_word[i].zPosition = 2; hud_word[i].foregroundColor = set || at ? hud_rgb(1, 0.95, 0.80, 1) : hud_rgb(0.78, 0.72, 0.60, 1);
        hud_put(hud_word[i], words[i], u * 0.92, cx + sin(t) * R * 0.73, cy + cos(t) * R * 0.73, R * 0.5, two ? 2 : 1);
    }
    for (int g = 0; g < 3; g++) { double t = middle[g] * M_PI / 180, k = g ? 1.24 : 1.09; hud_put(hud_group[g], groups[g], u * 1.05, cx + sin(t) * R * k, cy + cos(t) * R * k, R, 1); }
    NSString *who = @(h->who); hud_put(hud_who, h->many ? [NSString stringWithFormat:@"◀\u2002%@\u2002▶", who] : who, u * (who.length > 9 ? 0.85 : 1.1), cx, cy, r * 2, 1);
    hud_put(hud_help, h->many ? @"A  give this order      ◀ ▶  to whom      B  close" : @"A  give this order      B  close", u * 0.95, cx, cy - R * 1.17, R * 3.4, 1);
}
static void hud_update(NSView *v)
{
    static uint32_t seq = ~0u; static CGSize size; if (!v.layer) return;
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); double now = ts.tv_sec + ts.tv_nsec / 1e9;
    PadHud h; memcpy(&h, (const void *)&pad_hud, sizeof h); h.say[sizeof h.say - 1] = h.who[sizeof h.who - 1] = 0;
    int live = pad_state.connected && now - pad_state.seen < 0.5, name = 0, there = 0;
    for (int k = 0; k < PLAYERS; k++) { h.p[k].target[sizeof h.p[k].target - 1] = 0; if (live && h.p[k].target[0] && pad_state.in_game == 1) name |= 1 << k; there += h.players >> k & 1; }
    double left = live ? h.say_until - now : 0;
    if (!hud_root) { if (!live || (!name && left <= 0 && !h.orders)) return; hud_build(v); }
    CGSize sz = v.bounds.size; int changed = seq != h.seq || !CGSizeEqualToSize(size, sz); seq = h.seq; size = sz;
    [CATransaction begin]; [CATransaction setDisableActions:YES];
    hud_root.hidden = !name && left <= 0 && !(live && h.orders);
    if (!hud_root.hidden) {
        hud_root.frame = hud_wheel.frame = v.bounds; double em = fmax(14, sz.height * 0.021);
        hud_wheel.hidden = !(live && h.orders); double pitch = there > 2 ? 0.19 : 0.24, left_edge = 0.5 - pitch * (there - 1) / 2; int nth = 0;   // side by side, in the order of the players
        for (int k = 0; k < PLAYERS; k++) {
            int on = name >> k & 1, foe = h.p[k].foe; double cx = (left_edge + pitch * nth) * sz.width; nth += h.players >> k & 1; hud_box[k].hidden = !on; if (!on) continue;
            if (changed) {
                NSString *s = @(h.p[k].target); NSFont *f = [NSFont fontWithName:@"Palatino-Bold" size:em] ?: [NSFont boldSystemFontOfSize:em];
                double w = fmax([s sizeWithAttributes:@{NSFontAttributeName: f}].width + em * 1.8, foe ? em * 11 : 0), t = em * (foe ? 2.1 : 1.6);
                hud_box[k].frame = CGRectMake((there > 1 ? cx : sz.width / 2) - w / 2, sz.height * 0.955 - t, w, t); hud_put(hud_name[k], s, em, w / 2, t - em * 0.78, w, 1);
                hud_bar[k].hidden = !foe; hud_bar[k].frame = CGRectMake(em * 0.6, em * 0.32, w - em * 1.2, em * 0.32);
            }
            if (foe) hud_life[k].frame = CGRectMake(0, 0, hud_bar[k].bounds.size.width * fmax(0, fmin(1, h.p[k].life)), hud_bar[k].bounds.size.height);
        }
        if (changed) hud_put(hud_say, @(h.say), em * 1.25, sz.width / 2, sz.height * 0.74, sz.width, 1);
        hud_say.opacity = left <= 0 || h.orders ? 0 : left < 0.4 ? left / 0.4 : 1;
        if (changed && h.orders) hud_orders(&h, sz);
    }
    [CATransaction commit];
}
static void hud_start(NSView *v)                        // looks 30 times a second, while there is a controller
{
    static dispatch_source_t t; if (t) return;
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
