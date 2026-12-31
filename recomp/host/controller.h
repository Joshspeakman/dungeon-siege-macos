// Game controller (included by main.m after its input functions). Everything but walking goes through the keyboard and
// mouse paths the game already reads; walking is runtime/win32/pad.c.
//
//                in the world                            with a game window open         front end and menus
//   left stick   walk (the selected characters);          pointer                        pointer
//                paused: pointer
//   right stick  pointer                                 pointer                        pointer
//   A            left click                              left click                     left click
//   B            Escape                                  Escape                         Escape
//   X            health potion                           right click                    right click
//   Y            mana potion                             mana potion
//   LB, RB       turn the camera left, right             the same
//   LT, RT       zoom out, in                            the same; scroll in windows with lists
//   D-pad        left, right: previous, next character   the same
//                up: quick weapon select, down: collect loot
//   L3, R3       map, select the whole party             the same
//   Menu         pause                                   pause                          Escape
//   View         inventory                               inventory
//
// View and Menu act when they are let go, and not at all when they were down together: held 1.5 s, that quits (main.m
// quick_exit_watch). The game's commands are sent as the keys the player has bound to them (Keys/current.gas, else the
// defaults of config/input_bindings.gas); a command bound to nothing, or only with Ctrl, Alt or Shift, does nothing.
//
// The controller is read 250 times a second on the main thread, where the keyboard and mouse come in too, and only
// while one is connected. DS_CONTROLLER=0 (the launch window's Controller row) turns all of it off. Test mode: the
// script commands "stick:x,y", "rstick:x,y" (percent, y up) and "pad:buttons,frames" (PAD_* bits) stand in for one.
#include "../runtime/win32/pad.h"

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
        {PAD_X, "party_heal_body_with_potions", 'H'}, {PAD_Y, "party_heal_magic_with_potions", 'M'}, {PAD_LEFT, "select_last_player", 0xbc},
        {PAD_RIGHT, "select_next_player", 0xbe}, {PAD_UP, "rotate_selected_slots", 'Q'}, {PAD_DOWN, "collect_loot", 'Z'},
        {PAD_LS, "toggle_mini_map", 0x09}, {PAD_RS, "select_all_party_members", 'E'}, {PAD_MENU, "game_pause", 0x20}, {PAD_VIEW, "inventory", 'I'}};
    int vk = 0;
    if (bit == PAD_A) {
        if (state == 1) pad_state.clicks++;
        pad_click(0, 1);
        if (state == 1 && (pad_state.x || pad_state.y)) pad_click(0, 0);   /* walking: the game gives the order on letting go, and by then the camera has moved the target away */
        else pad_down[b].what = DO_CLICK;
        return;
    }
    if (bit == PAD_X && (!state || state == 2)) { pad_down[b].what = DO_RCLICK; pad_click(1, 1); return; }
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
static void pad_tick(GCExtendedGamepad *g, double dt)
{
    float lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0; uint32_t raw = 0;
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
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    int state = ts.tv_sec + ts.tv_nsec / 1e9 - pad_state.seen < 0.5 ? pad_state.in_game : 0;   // (the world stands still: a menu, a load)

    // buttons
    static uint32_t prev; static int together; static double tapped[16]; double now = CACurrentMediaTime();
    const uint32_t both = PAD_VIEW | PAD_MENU; if ((raw & both) == both) together = 1;
    for (int b = 0; b < 14; b++) {
        uint32_t bit = 1u << b; int was = (prev & bit) != 0, is = (raw & bit) != 0;
        if (bit & both) {                                               // on letting go, held down for a moment
            if (was && !is && !together) { pad_press(b, bit, state); tapped[b] = now; }
            else if (pad_down[b].what && now - tapped[b] > 0.06) pad_release(b);
        } else if (is && !was) pad_press(b, bit, state);
        else if (was && !is) pad_release(b);
    }
    if (!(raw & both)) together = 0;
    prev = raw;

    // the left stick walks in the world and moves the pointer elsewhere, as the right stick always does
    float len = sqrtf(lx * lx + ly * ly);
    if (state == 1 && len > 0.22f) { pad_state.x = lx; pad_state.y = ly; } else pad_state.x = pad_state.y = 0;
    float sx = rx, sy = ry; if (state != 1 && len > sqrtf(rx * rx + ry * ry)) { sx = lx; sy = ly; }
    float px = pad_curve(sx), py = pad_curve(sy);
    if (px || py) { uint32_t mw, mh; dsr_mode_size(&mw, &mh); double speed = (mh ? mh : 600) * 1.3 * dt; rel_motion(px * speed, -py * speed); }
    if (!state) { pad_state.zoom = 0; return; }

    // the camera: turning as two fingers on a trackpad do (360 points = the rotate key held for a second), zoom as the zoom keys (hooks.c);
    // the wheel's steps are for windows with lists
    int turn = ((raw & PAD_RB) != 0) - ((raw & PAD_LB) != 0);
    if (turn) w32_camera_turn(turn * 360.0 * dt);
    static double zoom; float z = (rt > 0.1f ? rt : 0) - (lt > 0.1f ? lt : 0);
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
