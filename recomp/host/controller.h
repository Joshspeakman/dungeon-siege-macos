// Game controller (included by main.m after its input functions). Menus and windows are played through the keyboard and
// mouse paths the game already reads; what happens in the world is done on the game's thread: walking (runtime/win32/pad.c),
// fighting, spells, targets and orders (play.c), the camera (view.c).
//
//                in the world                            with a game window open, paused   front end and menus
//   left stick   walk                                     pointer                          pointer
//   right stick  the camera: turn, and zoom or look       pointer                          pointer
//   A            attack, talk, open, pick up              left click                       left click
//   B            melee or ranged weapon                   Escape                           Escape
//   X, Y         first spell, second spell                X: right click                   X: right click
//   LB, RB       previous, next target                    turn the camera
//   LB held      the right stick moves the pointer, A and X click
//   LT, RT       health potion, mana potion               zoom; scroll in windows with lists
//   D-pad        left, right: previous, next character    the same
//                up: the party's stance; held: orders
//                down: collect loot
//   L3           map                                      the same
//   R3           next view; held: the whole party
//   Menu         pause; held: the game's menu             the same                         Escape
//   View         inventory                                inventory
//
// View and Menu act when they are let go, and not at all when they were down together: held 1.5 s, that quits (main.m
// quick_exit_watch). The game's commands are sent as the keys the player has bound to them (Keys/current.gas, else the
// defaults of config/input_bindings.gas); a command bound to nothing, or only with Ctrl, Alt or Shift, does nothing.
//
// The controller is read 250 times a second on the main thread, where the keyboard and mouse come in too, and only
// while one is connected. DS_CONTROLLER=0 (the launch window's Controller row) turns all of it off. Test mode: the
// script commands "stick:x,y", "rstick:x,y" (percent, y up) and "pad:buttons,frames" (PAD_* bits) stand in for one.

static float test_lx, test_ly, test_rx, test_ry; static uint32_t test_pad; static int test_pad_used;   // written by script_tick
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

enum { DO_NOTHING, DO_KEY, DO_CLICK, DO_RCLICK };
static struct { uint8_t what, vk; } pad_down[16];       // what each button is holding down (let go the same way, whatever opened since)
static void pad_press(int b, uint32_t bit, int state)
{
    static const struct { uint32_t b; const char *cmd; int vk; } cmds[] = {
        {PAD_LT, "party_heal_body_with_potions", 'H'}, {PAD_RT, "party_heal_magic_with_potions", 'M'}, {PAD_LEFT, "select_last_player", 0xbc},
        {PAD_RIGHT, "select_next_player", 0xbe}, {PAD_DOWN, "collect_loot", 'Z'},
        {PAD_LS, "toggle_mini_map", 0x09}, {PAD_MENU, "game_pause", 0x20}, {PAD_VIEW, "inventory", 'I'}};
    const uint32_t played = PAD_A | PAD_B | PAD_X | PAD_Y | PAD_LB | PAD_RB | PAD_UP | PAD_RS;   // by play.c in the world
    int vk = 0;
    int clicks = pad_state.pointer && (bit & (PAD_A | PAD_X));
    if (state == 4 || (state == 1 && (bit & played) && !clicks)) { pad_state.press[b]++; return; }
    if (bit == PAD_A) { pad_down[b].what = DO_CLICK; pad_click(0, 1); return; }
    if (bit == PAD_X) { pad_down[b].what = DO_RCLICK; pad_click(1, 1); return; }
    if ((bit & (PAD_LT | PAD_RT)) && state != 1) return;
    if (bit == PAD_B || (bit == PAD_MENU && !state)) vk = 0x1b;
    else if (state) for (size_t k = 0; k < sizeof cmds / sizeof *cmds; k++) if (cmds[k].b == bit) vk = pad_binding(cmds[k].cmd, cmds[k].vk);
    if (vk) { pad_down[b].what = DO_KEY; pad_down[b].vk = (uint8_t)vk; pad_key(vk, 1); }
}
static void pad_release(int b)
{
    if (pad_down[b].what == DO_KEY) pad_key(pad_down[b].vk, 0);
    else if (pad_down[b].what) pad_click(pad_down[b].what == DO_RCLICK, 0);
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
static void pad_middle(void) { uint32_t mw, mh; dsr_mode_size(&mw, &mh); pad_moved = 0; pad_point(-pad_state.at_x * mw / 2, pad_state.at_y * mh / 2); }
static void pad_tick(GCExtendedGamepad *g, double dt)
{
    float lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0; uint32_t raw = 0; static uint32_t prev;
    if (g && NSApp.active) {
        lx = g.leftThumbstick.xAxis.value; ly = g.leftThumbstick.yAxis.value; rx = g.rightThumbstick.xAxis.value; ry = g.rightThumbstick.yAxis.value;
        lt = g.leftTrigger.value; rt = g.rightTrigger.value;
        GCControllerButtonInput *in[] = {g.buttonA, g.buttonB, g.buttonX, g.buttonY, g.leftShoulder, g.rightShoulder, g.dpad.up, g.dpad.down, g.dpad.left, g.dpad.right,
                                         g.buttonMenu, g.buttonOptions, g.leftThumbstickButton, g.rightThumbstickButton};   // in the order of the PAD_* bits
        for (int k = 0; k < 14; k++) if (in[k].pressed) raw |= 1u << k;
    }
    if (test_pad_used) {
        lx = test_lx; ly = test_ly; rx = test_rx; ry = test_ry; raw = test_pad & 0x3fff;
        lt = test_pad & PAD_LT ? 1 : 0; rt = test_pad & PAD_RT ? 1 : 0;
    }
    if (lt > (prev & PAD_LT ? 0.3f : 0.55f)) raw |= PAD_LT;              // a trigger is a button once it is pulled more than halfway
    if (rt > (prev & PAD_RT ? 0.3f : 0.55f)) raw |= PAD_RT;
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    int state = ts.tv_sec + ts.tv_nsec / 1e9 - pad_state.seen < 0.5 ? pad_state.in_game : 0;   // (the world stands still: a menu, a load)

    // buttons
    static int together; static double tapped[16], since[16]; double now = CACurrentMediaTime();
    const uint32_t both = PAD_VIEW | PAD_MENU; if ((raw & both) == both) together = 1;
    float len = sqrtf(lx * lx + ly * ly), rlen = sqrtf(rx * rx + ry * ry);
    if (raw || len > 0.22f || rlen > 0.22f) pad_state.hands = 1;         // (0 again when the mouse moves: main.m)
    // LB in the world: a tap (on letting go) is the previous target, held or with the right stick it is for the pointer
    static int lb;                                                       // 1: went down in the world, 2: is or was for the pointer; until it is let go
    if ((raw & PAD_LB) && !(prev & PAD_LB) && state == 1) { lb = 1; since[4] = now; }
    if (lb == 1 && state == 1 && (raw & PAD_LB) && (rlen > 0.22f || now - since[4] > 0.25)) { lb = 2; pad_middle(); }
    if (lb == 1 && state != 1) lb = 2;
    pad_state.pointer = lb == 2 && state == 1 && (raw & PAD_LB);
    for (int b = 0; b < 16; b++) {
        uint32_t bit = 1u << b; int was = (prev & bit) != 0, is = (raw & bit) != 0;
        if (bit == PAD_LB && lb) { if (!is) { if (lb == 1) pad_press(b, bit, state); lb = 0; } continue; }
        if (is && !was) since[b] = now;
        if (bit & both) {                                               // on letting go, held down for a moment
            int menu = bit == PAD_MENU && state && since[b] && is && !together && now - since[b] > 0.5;   // held: the game's own menu
            if (menu) { pad_down[b].what = DO_KEY; pad_down[b].vk = 0x1b; pad_key(0x1b, 1); tapped[b] = now; since[b] = 0; }
            else if (was && !is && !together && since[b]) { pad_press(b, bit, state); tapped[b] = now; }
            else if (pad_down[b].what && now - tapped[b] > 0.06) pad_release(b);
        } else if (is && !was) pad_press(b, bit, state);
        else if (was && !is) pad_release(b);
    }
    if (!(raw & both)) together = 0;
    prev = raw; pad_state.held = raw;

    // the left stick walks in the world and the right one is the camera; elsewhere both move the pointer
    if (state == 1 && len > 0.22f) { pad_state.x = lx; pad_state.y = ly; } else pad_state.x = pad_state.y = 0;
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
        return;
    }
    pad_state.look = pad_state.zoom = pad_state.turn = 0;
    if (!state || state == 4) return;
    int turn = ((raw & PAD_RB) != 0) - ((raw & PAD_LB) && !lb);
    if (turn) w32_camera_turn(turn * 360.0 * dt);
    static double zoom; float z = (rt > 0.1f ? rt : 0) - (lt > 0.1f ? lt : 0);   // the wheel's steps are for windows with lists
    int lists = state == 2 && pad_state.lists; pad_state.zoom = lists ? 0 : z; if (!lists) z = 0;
    if (!z) zoom = 0;
    for (zoom += z * dt * 12; zoom >= 1 || zoom <= -1;) { int d = zoom > 0 ? 1 : -1; zoom -= d; post(0x20a, ((uint32_t)(int16_t)(120 * d) << 16) | mk(), pos_lp()); }
}
static void pad_watch(void)                             // reads the controller while there is one
{
    int have = test_pad_used || GCController.controllers.count > 0;
    if (have && !pad_timer) {
        __block double last = 0; pad_state.connected = 1;
        pad_timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
        dispatch_source_set_timer(pad_timer, DISPATCH_TIME_NOW, 4 * NSEC_PER_MSEC, NSEC_PER_MSEC);
        dispatch_source_set_event_handler(pad_timer, ^{
            double now = CACurrentMediaTime(), dt = last ? fmin(now - last, 0.05) : 0; last = now;
            pad_tick((GCController.current ?: GCController.controllers.firstObject).extendedGamepad, dt);
        });
        dispatch_resume(pad_timer);
        fprintf(stderr, "host: controller connected (%s)\n", test_pad_used ? "test" : GCController.controllers.firstObject.vendorName.UTF8String ?: "?");
    } else if (!have && pad_timer) {
        dispatch_source_cancel(pad_timer); pad_timer = nil;
        pad_tick(nil, 0); for (int b = 0; b < 16; b++) pad_release(b);   // let go of everything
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
static void pad_test(void)                              // a scripted controller has been touched (script_tick, test mode only)
{
    if (test_pad_used || !controller_on()) return;
    test_pad_used = 1; dispatch_async(dispatch_get_main_queue(), ^{ pad_watch(); });
}
