// The motors of the players' controllers (included by controller.h). The game's side (runtime/win32/rumble.c) says what each
// player's hands feel, as shocks that fade, and how much the ground shakes. Here they are added up, and one endless vibration
// per controller is made stronger, weaker, sharper and duller to match: that goes the same way on every kind of controller.
// DS_RUMBLE=0 (the launch window's Controller row) leaves the motors still.

typedef struct { float power, sharp, time; double at; } Shock;
static struct {
    GCController *gc; CHHapticEngine *engine; id<CHHapticPatternPlayer> player; int ready, playing; double retry;   // the motors
    uint32_t seen; Shock s[SHOCKS];                                                                                   // what is still to be felt
    float sent, sent_sharp; double sent_at, still;
} hands[PLAYERS];

static int rumble_on(void) { static int v = -1; if (v < 0) { const char *e = getenv("DS_RUMBLE"); v = !e || strcmp(e, "0"); } return v; }

static void motors_off(int k) { if (hands[k].engine) [hands[k].engine stopWithCompletionHandler:nil]; hands[k].engine = nil; hands[k].player = nil; hands[k].ready = hands[k].playing = 0; }
static void motors_on(int k, GCController *gc)
{
    hands[k].retry = CACurrentMediaTime() + 2;
    CHHapticEngine *e = [gc.haptics createEngineWithLocality:GCHapticsLocalityDefault]; if (!e) { hands[k].retry = INFINITY; fprintf(stderr, "host: player %d's controller has no rumble\n", k + 1); return; }
    hands[k].engine = e; __weak CHHapticEngine *weak = e;
    void (^gone)(void) = ^{ dispatch_async(dispatch_get_main_queue(), ^{ CHHapticEngine *x = weak; if (x && hands[k].engine == x) { hands[k].engine = nil; hands[k].player = nil; hands[k].ready = hands[k].playing = 0; hands[k].retry = CACurrentMediaTime() + 1; } }); };
    e.stoppedHandler = ^(CHHapticEngineStoppedReason r) { (void)r; gone(); }; e.resetHandler = ^{ gone(); };
    [e startWithCompletionHandler:^(NSError *err) { dispatch_async(dispatch_get_main_queue(), ^{
        CHHapticEngine *x = weak; if (!x || hands[k].engine != x) return;
        if (err) { hands[k].engine = nil; fprintf(stderr, "host: player %d's rumble did not start: %s\n", k + 1, err.localizedDescription.UTF8String); return; }
        NSError *bad = nil;
        CHHapticEvent *ev = [[CHHapticEvent alloc] initWithEventType:CHHapticEventTypeHapticContinuous parameters:@[
            [[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticIntensity value:1], [[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticSharpness value:0.5f]]
            relativeTime:0 duration:GCHapticDurationInfinite];
        CHHapticPattern *p = [[CHHapticPattern alloc] initWithEvents:@[ev] parameters:@[[[CHHapticDynamicParameter alloc] initWithParameterID:CHHapticDynamicParameterIDHapticIntensityControl value:0 relativeTime:0]] error:&bad];
        hands[k].player = p ? [x createPlayerWithPattern:p error:&bad] : nil; hands[k].ready = hands[k].player != nil;
        if (hands[k].ready) fprintf(stderr, "host: player %d's controller rumbles\n", k + 1); else { hands[k].retry = INFINITY; fprintf(stderr, "host: player %d's rumble: %s\n", k + 1, bad.localizedDescription.UTF8String ?: "?"); }
    }); }];
}
static void motors_set(int k, float power, float sharp, double now)
{
    if (!hands[k].ready) return;
    if (power > 0 && !hands[k].playing) hands[k].playing = [hands[k].player startAtTime:CHHapticTimeImmediate error:nil];
    if (!hands[k].playing) return;
    [hands[k].player sendParameters:@[[[CHHapticDynamicParameter alloc] initWithParameterID:CHHapticDynamicParameterIDHapticIntensityControl value:power relativeTime:0],
                                      [[CHHapticDynamicParameter alloc] initWithParameterID:CHHapticDynamicParameterIDHapticSharpnessControl value:sharp - 0.5f relativeTime:0]] atTime:CHHapticTimeImmediate error:nil];
    if (power <= 0 && now - hands[k].still > 0.5) { [hands[k].player stopAtTime:CHHapticTimeImmediate error:nil]; hands[k].playing = 0; }
}
static void rumble_tick(int playing)                    // 250 times a second, with the controllers
{
    if (!rumble_on()) return;
    double now = CACurrentMediaTime(); static int log = -1; if (log < 0) log = getenv("DS_PADLOG") != 0;
    for (int k = 0; k < PLAYERS; k++) {
        GCController *gc = slots[k].gc; if (hands[k].gc != gc) { motors_off(k); hands[k].gc = gc; hands[k].retry = 0; }
        if (gc && !hands[k].engine && now > hands[k].retry && NSApp.active) motors_on(k, gc);
        uint32_t n = __atomic_load_n(&pad_state.shocks[k].n, __ATOMIC_ACQUIRE); if (n - hands[k].seen > SHOCKS) hands[k].seen = n - SHOCKS;
        for (; hands[k].seen != n; hands[k].seen++) {
            uint32_t i = hands[k].seen % SHOCKS; hands[k].s[i] = (Shock){pad_state.shocks[k].s[i].power, pad_state.shocks[k].s[i].sharp, pad_state.shocks[k].s[i].time, now};
        }
        int feels = playing && pad_there(slots[k]) && (k ? pad_state.p[k].joined : pad_state.hands) && (NSApp.active || slots[k].test);   // not one that lies there while the mouse plays
        float power = 0, rest = 0, sharp = 0.5f;
        if (feels) {
            if (pad_state.ground > 0) { power = pad_state.ground; sharp = 0.1f; }
            for (int i = 0; i < SHOCKS; i++) {
                Shock *s = &hands[k].s[i]; float t = s->time > 0 ? (float)((now - s->at) / s->time) : 1; if (t >= 1) continue;
                float p = s->power * (1 - t * t); if (p > power) { rest += power; power = p; sharp = s->sharp; } else rest += p;
            }
            power = fminf(1, power + 0.35f * rest); if (power > 0.01f) power = 0.12f + 0.88f * power; else power = 0;   // a motor does not turn at all with less
        } else for (int i = 0; i < SHOCKS; i++) hands[k].s[i].time = 0;
        if (power > 0) hands[k].still = now;
        int changed = fabsf(power - hands[k].sent) > 0.02f || fabsf(sharp - hands[k].sent_sharp) > 0.1f || (power <= 0) != (hands[k].sent <= 0);
        if (!(changed && (now - hands[k].sent_at > 0.012 || power > hands[k].sent + 0.1f)) && !(hands[k].playing && power <= 0 && now - hands[k].still > 0.5)) continue;
        motors_set(k, power, sharp, now);
        if (log && changed) fprintf(stderr, "host: rumble %d: %.2f, %.2f sharp\n", k + 1, power, sharp);
        hands[k].sent = power; hands[k].sent_sharp = sharp; hands[k].sent_at = now;
    }
}
