/* A character of one's own for whoever joins in when nobody is free to be played (play.c roster()).
 *
 * The multiplayer game has a small window for this, "Create New Character": the character turning in a box, and arrows for
 * the character, head, skin, hair, shirt and pants. What is behind it (UICharacterSelect) works in a single player game as
 * well: it makes the characters it shows, knows which faces and clothes each of them has, and draws the one that is chosen.
 * So a second one is made for as long as the window is open, and the game's own functions do all of it. The window round it
 * is put together by the host (host/pad_hud.h), from the measures of the game's own
 * (ui/interfaces/multiplayer/staging_area_create_character.gas); the character is drawn here, at the end of the game's
 * picture (ddraw.c, EndScene).
 *
 * The one that is accepted is made as any character of the party is, next to the hero, with the template, textures, head
 * and name that were chosen, and saved with the game like the others. Only the portrait isn't in a save: portraits() takes
 * the picture again, the way the game does for the hero. */
#include "go.h"
#include <ctype.h>

#define SELECT      0x7a0870u                                        /* the game's own UICharacterSelect; the constructor would put ours there */
#define NOBODY      rt_r32(G_MEM, 0x7a1324u)
#define RENDERER()  rt_r32(G_MEM, ENGINE() + 0x44)
#define STRING_FREE 0x402cb6u
#define GOID(go)    rt_r32(G_MEM, (go) + 0x4c)
enum { AIM = 0x44, ORBIT = 0x54, AZIMUTH = 0x58, AWAY = 0x5c, LIST = 0x60, AT = 0x68, SHOWN = 0x70, TURNED = 0x78, PARTS = 0xa0, READY = 0xac };   /* its fields: the camera (looks at, angles, distance), characters, which one, one to show in its place, a 3x3 matrix, parts (0x24 each: kind, name, choices at +0x10, which at +0x20), it is set up */
int heroes_listed(Ctx *c, char (*name)[64], int max);                /* heroes.c */
int pad_walkable(Ctx *c, uint32_t sp, float radius);                 /* pad.c */
int multiplayer(Ctx *c); int saved_read(Ctx *c); int saved_new_allowed(Ctx *c); int saved_name_taken(Ctx *c, const char *name); int is_host(Ctx *c); uint32_t saved_from(Ctx *c, const char *text, uint32_t party, uint32_t where); uint32_t saved_make(Ctx *c, int i, uint32_t party, uint32_t where);   /* returning.c */

static struct { uint32_t it; int row, left, looks, from, own, name_at; char name[MAKE_NAME + 1]; double last; float turn; uint32_t typed; int pick, saved, at, news; uint32_t looked; } mk;
static int drawing;

static const char *template_of(Ctx *c, uint32_t go) { uint32_t t = go ? ext_thiscall(c, FX("?GetTemplateName@Go@@QBEPBDXZ"), go, 0, 0) : 0; return t ? GS(t) : ""; }
static uint32_t go_by(Ctx *c, uint32_t goid) { return goid && goid != NOBODY ? w32_callback(c, 0x51ef39u, 1, &goid) : 0; }
static uint32_t shown(void) { uint32_t b = rt_r32(G_MEM, mk.it + LIST), e = rt_r32(G_MEM, mk.it + LIST + 4), i = rt_r32(G_MEM, mk.it + AT); return b + 4 * i < e ? rt_r32(G_MEM, b + 4 * i) : 0; }

/* ---------------------------------------------------------------- the rows */
static const struct { int kind; uint32_t next, prev; } rows[] = {    /* by MAKE_*: the kind of part, and the game's functions behind the two arrows */
    {-1, 0x4f67d3, 0x4f67ef}, {4, 0x4f7126, 0x4f732c}, {0, 0x4f7086, 0x4f728c}, {1, 0x4f6fe5, 0x4f71eb}, {2, 0x4f6d27, 0x4f6dc8}, {3, 0x4f6e69, 0x4f6f27}};
static int choices(Ctx *c, int row)                                  /* how many the character that is shown has */
{
    if (row == MAKE_WHO) return (int)(rt_r32(G_MEM, mk.it + LIST + 4) - rt_r32(G_MEM, mk.it + LIST)) / 4;
    const char *who = template_of(c, go_by(c, shown()));
    for (uint32_t p = rt_r32(G_MEM, mk.it + PARTS), e = rt_r32(G_MEM, mk.it + PARTS + 4); p != e; p += 0x24) {
        uint32_t s = rt_r32(G_MEM, p + 4); if ((int)rt_r32(G_MEM, p) == rows[row].kind && s && !strcasecmp(GS(s), who)) return (int)(rt_r32(G_MEM, p + 0x14) - rt_r32(G_MEM, p + 0x10)) / 8;
    }
    return 0;
}
static void step(Ctx *c, int row, int by) { if (choices(c, row) > 1) ext_thiscall(c, by > 0 ? rows[row].next : rows[row].prev, mk.it, 0, 0); }
static uint32_t dice(uint32_t n) { return n ? arc4random_uniform(n) : 0; }
static void any_look(Ctx *c)                                         /* of the one that is shown: the choices are numbers (+0x20), and it is dressed once, at the end. The game's arrow does that, and finds trousers that go with the shirt */
{
    if (choices(c, MAKE_PANTS) < 2) { for (int r = MAKE_HEAD; r <= MAKE_PANTS; r++) for (uint32_t k = dice((uint32_t)choices(c, r)); k > 0; k--) step(c, r, 1); return; }
    const char *who = template_of(c, go_by(c, shown()));
    for (uint32_t p = rt_r32(G_MEM, mk.it + PARTS), e = rt_r32(G_MEM, mk.it + PARTS + 4); p != e; p += 0x24) {
        uint32_t s = rt_r32(G_MEM, p + 4), n = (rt_r32(G_MEM, p + 0x14) - rt_r32(G_MEM, p + 0x10)) / 8; if (!s || strcasecmp(GS(s), who) || n < 2 || (int32_t)rt_r32(G_MEM, p + 0x20) < 0) continue;
        rt_w32(G_MEM, p + 0x20, dice(n));
    }
    step(c, MAKE_PANTS, 1);
}
static void first_look(Ctx *c) { uint32_t i = rt_r32(G_MEM, mk.it + AT); if (i < 32 && !(mk.looked >> i & 1)) { mk.looked |= 1u << i; any_look(c); } }   /* each one has a look of its own, from when it is first seen */
static const char *const *names_for(Ctx *c, int *n)
{
    static const char *const man[] = {"Aldric", "Bran", "Corin", "Edric", "Garrick", "Joren", "Kellan", "Merrick", "Osric", "Rowan", "Tobin", "Wystan"},
        *const woman[] = {"Adela", "Brenna", "Cerys", "Elspeth", "Gwyn", "Isolde", "Linnea", "Maren", "Nessa", "Rhian", "Tamsin", "Willa"},
        *const dwarf[] = {"Brokk", "Durgan", "Grimbel", "Haldor", "Korgan", "Rurik", "Stenn", "Thrand"}, *const bones[] = {"Bones", "Dusty", "Knuckle", "Marrow", "Old Tom", "Rattle", "Shank", "Tibbs"},
        *const giant[] = {"Bram", "Dorn", "Gorm", "Hurn", "Mott", "Orrin", "Tarn", "Urgo"}, *const blue[] = {"Azul", "Kessim", "Oril", "Sethra", "Tavi", "Umir", "Yanni", "Zeth"};
    const char *who = template_of(c, go_by(c, shown()));
#define LISTOF(a) (*n = (int)(sizeof a / sizeof *a), a)
    return strstr(who, "dwarf") ? LISTOF(dwarf) : strstr(who, "skel") ? LISTOF(bones) : strstr(who, "giant") ? LISTOF(giant) : strstr(who, "utrae") ? LISTOF(blue) : strstr(who, "girl") ? LISTOF(woman) : LISTOF(man);
}
static void suggest(Ctx *c, int by)
{
    int n; const char *const *l = names_for(c, &n); mk.name_at = by ? (mk.name_at + by + n) % n : (int)dice((uint32_t)n);
    for (int i = 0; i < n && multiplayer(c) && saved_name_taken(c, l[mk.name_at % n]); i++) mk.name_at = (mk.name_at + (by < 0 ? n - 1 : 1)) % n;   /* one that is free */
    snprintf(mk.name, sizeof mk.name, "%s", l[mk.name_at % n]); mk.own = 0;
}
static void show(Ctx *c)                                             /* to the host */
{
    uint32_t on = 1u << MAKE_NAMED | 1u << MAKE_ACCEPT | 1u << MAKE_CANCEL; for (int r = 0; r <= MAKE_PANTS; r++) if (choices(c, r) > 1) on |= 1u << r;
    pad_hud.make.rows = on; pad_hud.make.row = mk.row; pad_hud.make.left = mk.left; snprintf((char *)pad_hud.make.name, sizeof pad_hud.make.name, "%s", mk.name);
    pad_hud.make.pick = mk.pick; pad_hud.make.saved = mk.saved; pad_hud.make.at = mk.at; pad_hud.make.news = mk.news; pad_hud.make.note[0] = 0; pad_hud.seq++;
}
static void note(const char *why) { snprintf((char *)pad_hud.make.note, sizeof pad_hud.make.note, "%s", why); pad_hud.seq++; }
void keys_for_name(Ctx *c); int keys_open(void); void keys_close(void);   /* keys.c */
static void click(Ctx *c)                                            /* the sound of the window's buttons, as the game plays it (0x486e12) */
{
    uint32_t a[4] = {gpstr(c, "s_e_frontend_tiny_button"), 0, 1, 0}, mgr = rt_r32(G_MEM, 0x7a0654u); if (mgr) ext_thiscall(c, 0x62e80bu, mgr, 4, a);
}

void ui_click(Ctx *c) { click(c); }

/* ---------------------------------------------------------------- opening and closing */
int creator_open(void) { return mk.it != 0; }
void creator_close(Ctx *c)
{
    if (!mk.it) return;
    keys_close(); uint32_t it = mk.it, own = rt_r32(G_MEM, SELECT); mk.it = 0; pad_hud.make.open = 0; pad_hud.seq++;
    ext_thiscall(c, 0x4f5d73u, it, 0, 0); ext_thiscall(c, 0x4f56b5u, it, 0, 0); rt_w32(G_MEM, SELECT, own); heap_free(w32_process_heap, it); LOG("creator closed\n");
}
int creator_start(Ctx *c, int player, uint32_t hero)
{
    uint32_t own = rt_r32(G_MEM, SELECT), several = 1; memset(&mk, 0, sizeof mk);
    mk.saved = saved_read(c); mk.news = saved_new_allowed(c); mk.pick = mk.saved ? PICK_LIST : PICK_NO; if (!mk.saved && !mk.news) return 0;
    mk.it = heap_alloc(w32_process_heap, 8, 0xc0); ext_thiscall(c, 0x4f55fcu, mk.it, 1, &several); rt_w32(G_MEM, SELECT, own);
    ext_thiscall(c, 0x4f7c2eu, mk.it, 0, 0);                         /* the characters, from config:multiplayer:characters */
    if (choices(c, MAKE_WHO) < 1) { LOG("creator: no characters\n"); creator_close(c); return 0; }
    ext_thiscall(c, 0x4f56dfu, mk.it, 0, 0);                         /* what they can look like */
    if (!G_MEM[mk.it + READY]) { LOG("creator: isn't ready\n"); creator_close(c); return 0; }
    const char *who = template_of(c, hero); int n = choices(c, MAKE_WHO);
    if (!strcasecmp(template_of(c, go_by(c, shown())), who)) step(c, MAKE_WHO, 1);   /* the first to be shown isn't the hero's double */
    if (!mk.pick) first_look(c);
    suggest(c, 0); mk.last = now_s(); mk.typed = pad_state.typed_n; pad_hud.make.player = player; pad_hud.make.open = 1; show(c);
    LOG("creator open for player %d, %d characters\n", player + 1, n); return 1;
}

/* ---------------------------------------------------------------- once a frame: 1 accepted, -1 cancelled */
static int letter(int ch) { return ch >= 32 && ch < 256 && !strchr("\"<>:/\\|?*.%;", ch); }   /* the game's own window takes no others */
static void type(int ch) { size_t l = strlen(mk.name); if (ch == 8) { if (l) mk.name[l - 1] = 0; } else if (letter(ch) && l < MAKE_NAME && (l || ch != ' ')) { mk.name[l] = (char)ch; mk.name[l + 1] = 0; } }
static char was_name[MAKE_NAME + 1]; static int was_own;             /* before the keyboard on the screen was opened (keys.c) */
const char *creator_typed(int *own) { *own = mk.own; return mk.name; }
void creator_type(Ctx *c, int ch)                                    /* from that keyboard: a letter, 8, 13 done, 27 as it was */
{
    if (ch == 13) mk.row = MAKE_ACCEPT; else if (ch == 27) { memcpy(mk.name, was_name, sizeof mk.name); mk.own = was_own; }
    else { if (!mk.own) { if (ch != 8) mk.name[0] = 0; mk.own = 1; } type(ch); }
    show(c);
}
static void write_name(Ctx *c) { memcpy(was_name, mk.name, sizeof was_name); was_own = mk.own; keys_for_name(c); }
static int pick_frame(Ctx *c, int up, int down, int left, int right, int ok, int no, int fresh, int done)   /* the same for the list of saved characters */
{
    int was = mk.pick, at = mk.at, last = mk.saved - 1;
    if (mk.pick == PICK_LIST) { if (up && mk.at) mk.at--; else if (down && mk.at < last) mk.at++; else if (down) mk.pick = PICK_ACCEPT; }
    else if (up) mk.pick = PICK_LIST;
    else if (left || right) { int by = right ? 1 : 2; mk.pick = PICK_ACCEPT + (mk.pick - PICK_ACCEPT + by) % 3; if (mk.pick == PICK_NEW && !mk.news) mk.pick = PICK_ACCEPT + (mk.pick - PICK_ACCEPT + by) % 3; }
    if (ok && mk.pick == PICK_CANCEL) no = 1;
    if (no) return -1;
    if ((fresh || (ok && mk.pick == PICK_NEW)) && !mk.news) { click(c); note("The chosen World does not allow new characters."); return 0; }
    if (fresh || (ok && mk.pick == PICK_NEW)) { mk.pick = PICK_NO; first_look(c); click(c); show(c); return 0; }
    if (ok || done) { if (pad_saved[mk.at].fits) return 1; click(c); note("This character is below the level required for the chosen World."); return 0; }
    if (mk.pick != was || mk.at != at) { click(c); show(c); }
    return 0;
}
/* The D-pad goes from one part of the window to the next as they lie: the name on the left, the looks on the right with an
 * arrow on either side of each, and the two buttons below. */
static int look_row(int row, int by) { for (row += by; row >= 0 && row <= MAKE_PANTS; row += by) if (pad_hud.make.rows >> row & 1) return row; return -1; }
static void move(int dx, int dy)
{
    int r = mk.row;
    if (r <= MAKE_PANTS) {
        mk.looks = r;
        if (dy) { int to = look_row(r, dy); if (to >= 0) mk.row = to; else if (dy > 0) { mk.row = MAKE_ACCEPT; mk.from = r; } }
        else if (dx > 0) mk.left = 0; else if (!mk.left) mk.left = 1; else mk.row = MAKE_NAMED;
    } else if (r == MAKE_NAMED) { if (dx > 0) { mk.row = mk.looks; mk.left = 1; } else if (dy > 0) { mk.row = MAKE_ACCEPT; mk.from = r; } }
    else if (dy < 0) mk.row = r == MAKE_CANCEL ? mk.looks : mk.from;
    else if (dx) { if (r == MAKE_ACCEPT) mk.row = dx > 0 ? MAKE_CANCEL : MAKE_NAMED; else if (dx < 0) mk.row = MAKE_ACCEPT; else { mk.row = mk.looks; mk.left = 1; } }
    if (mk.row <= MAKE_PANTS && !(pad_hud.make.rows >> mk.row & 1)) { int to = look_row(mk.row, -1); mk.row = to >= 0 ? to : (to = look_row(mk.row, 1)) >= 0 ? to : MAKE_NAMED; }   /* another character has fewer of them */
}
static void change(Ctx *c) { step(c, mk.row, mk.left ? -1 : 1); if (mk.row == MAKE_WHO) { first_look(c); if (!mk.own) suggest(c, 0); } }   /* a name of their own stays */
int creator_frame(Ctx *c, const int *hit)                            /* hit: the buttons (PAD_* bits) that were pressed */
{
    static double again; static int way; double now = now_s(), dt = now - mk.last; mk.last = now; if (dt > 0.1) dt = 0.1;
    uint32_t t[2]; double d = dt; memcpy(t, &d, 8); ext_thiscall(c, 0x4f5da6u, mk.it, 2, t);   /* it breathes, though the world stands still */
    int up = hit[6], down = hit[7], left = hit[8], right = hit[9], ok = hit[0], no = hit[1], done = hit[10], changed = 0, was = mk.row, side = mk.left;
    float x = pad_state.point_x, y = pad_state.point_y; int w = fabsf(x) > fabsf(y) ? (x > 0.55f ? 4 : x < -0.55f ? 3 : 0) : (y > 0.55f ? 1 : y < -0.55f ? 2 : 0);
    if (w != way) { way = w; again = now + 0.4; } else if (w && now > again) again = now + 0.14; else w = 0;   /* the stick: at once, and again while it is held */
    up |= w == 1; down |= w == 2; left |= w == 3; right |= w == 4;
    if (mk.pick) {
        for (; mk.typed != pad_state.typed_n; mk.typed++) { int ch = pad_state.typed[mk.typed % sizeof pad_state.typed]; if (ch == 1) up = 1; else if (ch == 2) down = 1; else if (ch == 3) left = 1; else if (ch == 4) right = 1; else if (ch == 27) no = 1; else if (ch == 13) ok = 1; }
        return pick_frame(c, up, down, left, right, ok, no, hit[3], done);
    }
    for (; mk.typed != pad_state.typed_n; mk.typed++) {              /* the keyboard writes the name, whatever row it is on */
        int ch = pad_state.typed[mk.typed % sizeof pad_state.typed];
        if (ch == 1) up = 1; else if (ch == 2) down = 1; else if (ch == 3) left = 1; else if (ch == 4) right = 1; else if (ch == 27) no = 1; else if (ch == 13) done = 1; else { if (!mk.own && ch != 8) mk.name[0] = 0; mk.own = 1; type(ch); mk.row = MAKE_NAMED; changed = 1; }   /* the first letter takes the place of the one suggested */
    }
    if (keys_open()) { if (no) creator_type(c, 27); if (no | done) keys_close(); up = down = left = right = ok = no = done = 0; }   /* the keyboard on the screen has the name; Escape and Return on the real one close it */
    {
        static double goes_on; static int held;                      /* A held on an arrow goes on */
        if (up || down) move(0, down ? 1 : -1); else if (left || right) move(right ? 1 : -1, 0);
        if (hit[2] && mk.row == MAKE_NAMED) { suggest(c, 1); changed = 1; }   /* X: another name */
        if (ok) { held = mk.row <= MAKE_PANTS; goes_on = now + 0.5; } else if (!(pad_state.p[0].held & PAD_A) || mk.row > MAKE_PANTS) held = 0;
        else if (held && now > goes_on) { goes_on = now + 0.2; change(c); changed = 1; }
        if (hit[3]) { any_look(c); changed = 1; }   /* Y: any look */
        if (ok) { if (mk.row == MAKE_NAMED) { write_name(c); changed = 1; } else if (mk.row == MAKE_ACCEPT) done = 1; else if (mk.row == MAKE_CANCEL) no = 1; else { change(c); changed = 1; } }
    }
    float turn = (pad_state.p[0].held & PAD_RB ? 1.0f : 0) - (pad_state.p[0].held & PAD_LB ? 1.0f : 0); mk.turn += turn * 3 * (float)dt;
    float sn = sinf(mk.turn), cs = cosf(mk.turn), r[9] = {cs, 0, sn, 0, 1, 0, -sn, 0, cs}; for (uint32_t i = 0; i < 9; i++) rt_wf32(G_MEM, mk.it + TURNED + 4 * i, r[i]);
    if (changed || mk.row != was || mk.left != side) { click(c); show(c); }
    if (done && !mk.name[strspn(mk.name, " ")]) { done = 0; mk.row = MAKE_NAMED; suggest(c, 0); show(c); }
    if (done && multiplayer(c) && saved_name_taken(c, mk.name)) { done = 0; mk.row = MAKE_NAMED; show(c); note("There is a saved character of that name already."); }   /* the new one's file would take its place */
    if (no && mk.saved) { no = 0; mk.pick = PICK_LIST; mk.row = 0; show(c); }   /* back to the saved ones */
    return no ? -1 : done;
}

/* ---------------------------------------------------------------- the one that was accepted */
static uint32_t place_beside(Ctx *c, uint32_t hero, uint32_t out)    /* a step away, where one can stand and nobody of the party does */
{
    uint32_t m[16]; int n = party_members(c, m, 16); uint32_t p = go_pos(c, hero); memcpy(GP(out), GP(p), 16);
    for (int ring = 0; ring < 3; ring++) for (int i = 0; i < 8; i++) {
        float a = (float)i * 0.785398f, d = 1.3f + 0.7f * (float)ring; memcpy(GP(out), GP(p), 16);
        rt_wf32(G_MEM, out, rt_rf32(G_MEM, p) + d * cosf(a)); rt_wf32(G_MEM, out + 8, rt_rf32(G_MEM, p + 8) + d * sinf(a)); if (!pad_walkable(c, out, 0.4f)) continue;
        int empty = 1; for (int k = 0; k < n && k < 16; k++) empty &= m[k] == hero || len2(sub(world(c, go_pos(c, m[k])), world(c, out))) > 0.9f;
        if (empty) return out;
    }
    memcpy(GP(out), GP(p), 16); return out;
}
const char *creator_name(void) { return mk.pick ? (const char *)pad_saved[mk.at].name : mk.name; }   /* of the one that is made */
uint32_t creator_make(Ctx *c, uint32_t hero)                         /* the new member of the party, COMING (a guest's: the host makes it), or 0 */
{
    uint32_t esp = c->esp, s = scratch(c, 64), who = go_by(c, shown()), party = ext_thiscall(c, FX("?GetParent@Go@@QBEPAV1@XZ"), hero, 0, 0), pc = go_comp(party, "?GetParty@Go@@QAEPAVGoParty@@XZ"), db = rt_r32(G_MEM, 0x7a05c8u), go = 0;
    if (mk.pick) { go = saved_make(c, mk.at, party, place_beside(c, hero, s)); c->esp = esp; return go; }
    memset(GP(s), 0, 64); if (!who || !pc || !db) { c->esp = esp; return 0; }
    if (!is_host(c)) {                                               /* a guest's Mac can't make one: the host does, from a text like that of a saved character */
        static const uint32_t part[3] = {0x4f69e3, 0x4f68aa, 0x4f6c1e}; char of[3][200], text[2400];
        for (uint32_t i = 0; i < 3; i++) { uint32_t str = s + 16 + 8 * i; ext_thiscall(c, part[i], mk.it, 1, &str); uint32_t t = rt_r32(G_MEM, str); snprintf(of[i], sizeof of[i], "%s", t ? GS(t) : ""); ext_thiscall(c, STRING_FREE, str, 0, 0); }
        int o = snprintf(text, sizeof text, "[member]\n{\n\ttemplate_name = %s;\n\tscreen_name = \"%s\";\n\tcustom_head = %s;\n\tgold = %d;\n\tselected_active_location = il_active_melee_weapon;\n\t[inventory]\n\t{\n",
                         template_of(c, who), mk.name, *of[2] ? of[2] : "default", strncmp(template_of(c, who), "dsx_mp_", 7) ? 30 : 80);   /* (as in their templates; dsx_mp_: Legends of Aranna's) */
        static const char *const kit[3][3] = {{"es_feet", "il_main", "bo_bo_le_light"}, {"es_spellbook", "il_main", "book_glb_magic_01"}, {"es_weapon_hand", "il_active_melee_weapon", "dg_g_d_1h_fun"}};   /* what everybody begins with, in both games */
        for (int i = 0; i < 3; i++) o += snprintf(text + o, sizeof text - (size_t)o, "\t\t[%d]\n\t\t{\n\t\t\tequip_slot = %s;\n\t\t\tinv_location = %s;\n\t\t\ttemplate_name = %s;\n\t\t}\n", i, kit[i][0], kit[i][1], kit[i][2]);
        o += snprintf(text + o, sizeof text - (size_t)o, "\t}\n\t[skills]\n\t{\n");
        static const char *const skill[8] = {"strength", "dexterity", "intelligence", "melee", "ranged", "nature_magic", "combat_magic", "uber"};
        for (int i = 0; i < 8; i++) o += snprintf(text + o, sizeof text - (size_t)o, "\t\t%s_level = %d;\n\t\t%s_xp = 0;\n", skill[i], i < 3 ? 10 : 0, skill[i]);
        o += snprintf(text + o, sizeof text - (size_t)o, "\t}\n\t[skins]\n\t{\n");
        for (int i = 0; i < 2; i++) if (*of[i]) o += snprintf(text + o, sizeof text - (size_t)o, "\t\t%d = %s;\n", i, of[i]);
        snprintf(text + o, sizeof text - (size_t)o, "\t}\n}\n"); go = saved_from(c, text, party, place_beside(c, hero, s)); c->esp = esp; return go;
    }
    uint32_t nm = heap_alloc(w32_process_heap, 8, 64); snprintf((char *)GP(nm), 64, "%s", template_of(c, who));
    uint32_t a[3] = {rt_r32(G_MEM, party + 0x4c), nm, 0}, req = w32_callback(c, FX("?MakeGoCloneReq@@YAAAUGoCloneReq@@PBUGoid_@@PBD@Z"), 2, a), sp = place_beside(c, hero, s), yes = 1;
    ext_thiscall(c, FX("?SetStartingPos@GoCloneReq@@QAEXABUSiegePos@@@Z"), req, 1, &sp); ext_thiscall(c, FX("?SetSnapToTerrain@GoCloneReq@@QAEX_N@Z"), req, 1, &yes);
    uint32_t id = ext_thiscall(c, FX("?SCloneGo@GoDb@@QAEPBUGoid_@@ABUGoCloneReq@@@Z"), db, 1, &req); go = go_by(c, id);
    if (go) {
        static const uint32_t part[3] = {0x4f69e3, 0x4f68aa, 0x4f6c1e};   /* the clothes (skin 0), the face and hair (skin 1), the head, as the screen gives them to the one it shows (0x4f6692) */
        for (uint32_t i = 0; i < 3; i++) {
            uint32_t str = s + 16 + 8 * i; ext_thiscall(c, part[i], mk.it, 1, &str); uint32_t t = rt_r32(G_MEM, str), b[2] = {i, t};
            if (t && *GS(t)) { if (i < 2) ext_thiscall(c, FX("?SSetDynamicTexture@GoAspect@@QAEXW4ePlayerSkin@@PBD@Z"), rt_r32(G_MEM, go + 4), 2, b); else ext_thiscall(c, 0x56e838u, rt_r32(G_MEM, go + 0x2c), 1, &str); }
            LOG("creator: part %u is %s\n", i, t ? GS(t) : "-"); ext_thiscall(c, STRING_FREE, str, 0, 0);
        }
        uint32_t name = gpstr(c, mk.name); ext_thiscall(c, FX("?SSetScreenName@GoCommon@@AAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@@Z"), rt_r32(G_MEM, go + 0x10), 1, &name);
        ext_thiscall(c, FX("?RSAddMemberNow@GoParty@@QAEXPAVGo@@@Z"), pc, 1, &go);
    }
    heap_free(w32_process_heap, nm); c->esp = esp; LOG("creator: %s the %s is %08x\n", mk.name, template_of(c, who), go); return go;
}

/* ---------------------------------------------------------------- drawing */
static void d3d(Ctx *c, int method, int n, const uint32_t *a)        /* a method of the game's Direct3D device */
{
    uint32_t dev = rt_r32(G_MEM, RENDERER() + 0x600), b[8] = {dev}; for (int i = 0; i < n; i++) b[i + 1] = a[i];
    w32_callback(c, rt_r32(G_MEM, rt_r32(G_MEM, dev) + 4 * (uint32_t)method), n + 1, b);
}
enum { D3D_CLEAR = 10, D3D_SET_VIEWPORT = 13, D3D_GET_VIEWPORT = 15 };
float creator_height(Ctx *c, uint32_t go)                            /* how high its head is, in metres; 0: not known */
{
    uint32_t esp = c->esp, s = scratch(c, 48), a[3] = {s + 32, s, s + 12}, aspect = go ? rt_r32(G_MEM, rt_r32(G_MEM, go + 4) + 0x34) : 0, body = aspect ? ext_thiscall(c, 0x47abebu, rt_r32(G_MEM, 0x7a05dcu), 1, &aspect) : 0; float y = 0;
    strcpy((char *)GP(s + 32), "bip01_head"); if (body && (ext_thiscall(c, FX("?GetBoneOrientation@Aspect@nema@@QBE_NPBDAAUvector_3@@AAUQuat@@@Z"), body, 3, a) & 0xff)) y = rt_rf32(G_MEM, s + 4);
    c->esp = esp; return y > 0.3f && y < 6 ? y : 0;
}
void creator_scene(Ctx *c)                                           /* ddraw.c, before the end of a scene: the character, in the window's box */
{
    if (!mk.it || mk.pick || drawing || !ENGINE() || !RENDERER()) return;
    drawing = 1; uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, top = c->top, esp = c->esp, s = scratch(c, 64), ren = RENDERER(), cam = rt_r32(G_MEM, ENGINE() + 0x3c), ws = rt_r32(G_MEM, 0x7a05c0u) + 0x20, state = rt_r32(G_MEM, ws);
    int w = (int)rt_r32(G_MEM, ren + 0x66c), h = (int)rt_r32(G_MEM, ren + 0x670), x = w / 2 - MAKE_W / 2 + MAKE_BOX_X, y = h / 2 - MAKE_H / 2 + MAKE_BOX_Y;
    static uint8_t cam_was[0x200]; float tall = creator_height(c, go_by(c, shown())); tall = fmaxf(tall ? tall + 0.35f : 0, 2.0f);   /* a dwarf stays smaller than the others; a giant fits as well */
    memcpy(cam_was, GP(cam), sizeof cam_was); rt_wf32(G_MEM, mk.it + AIM, 0); rt_wf32(G_MEM, mk.it + AIM + 4, tall * 0.48f); rt_wf32(G_MEM, mk.it + AIM + 8, 0); rt_wf32(G_MEM, mk.it + AZIMUTH, 0.1f);
    uint32_t dark[7] = {ren, (uint32_t)x, (uint32_t)y, (uint32_t)(x + MAKE_BOX_W), (uint32_t)(y + MAKE_BOX_H), 0xe8000000u, 0};
    d3d(c, D3D_GET_VIEWPORT, 1, (uint32_t[]){s + 24});
    w32_callback(c, 0x661316u, 7, dark);                           /* the game's own shade (it fades its pictures with it) */
    rt_wf32(G_MEM, cam + 0x11c, (float)MAKE_BOX_W / (float)w); rt_wf32(G_MEM, cam + 0x120, (float)MAKE_BOX_H / (float)h); rt_wf32(G_MEM, cam + 0x124, 2 * atanf(tall * 0.57f * MAKE_BOX_W / MAKE_BOX_H / rt_rf32(G_MEM, mk.it + AWAY)));
    ext_thiscall(c, 0x66192au, cam, 0, 0);
    uint32_t view[6] = {(uint32_t)x, (uint32_t)y, MAKE_BOX_W, MAKE_BOX_H, 0, 0x3f800000u}, clear[6] = {0, 0, 2, 0, 0x3f800000u, 0}; memcpy(GP(s), view, 24);
    d3d(c, D3D_SET_VIEWPORT, 1, &s); d3d(c, D3D_CLEAR, 6, clear);
    rt_w32(G_MEM, ws, 0x23); ext_thiscall(c, 0x4f5e87u, mk.it, 0, 0); rt_w32(G_MEM, ws, state);   /* as in the multiplayer game's waiting room, which has the small window */
    memcpy(GP(cam), cam_was, sizeof cam_was);                       /* the game's camera is where it was */
    ext_thiscall(c, 0x66192au, cam, 0, 0); d3d(c, D3D_SET_VIEWPORT, 1, (uint32_t[]){s + 24});
    c->esp = esp; c->eax = eax; c->ecx = ecx; c->edx = edx; c->top = top; drawing = 0;
}

/* ---------------------------------------------------------------- portraits */
static int portrait(Ctx *c, uint32_t go)                             /* its face, the way the game takes those of other people's heroes (0x5189be): a double of it that stands still is drawn by itself and read back, and the texture is the actor's from now on; 0: not yet */
{
    uint32_t app = rt_r32(G_MEM, 0x79cf74u) + 0xc0, ren = RENDERER(), was[4], full[2] = {0x3f800000u, 0x3f800000u}; memcpy(was, GP(app), 16); int w = (int)rt_r32(G_MEM, ren + 0x66c), h = (int)rt_r32(G_MEM, ren + 0x670);
    /* The face is in the middle of the screen. The game works out where that is from the size of its window, by what fits 800x600 (380/800, 277/600), and puts right 1024x768 and 640x480: so it is told a size at which that is 20 and 23 points from the middle. */
    rt_w32(G_MEM, app, 0); rt_w32(G_MEM, app + 4, 0); rt_w32(G_MEM, app + 8, (uint32_t)lround((w / 2 - 20 + 0.5) * 800 / 380)); rt_w32(G_MEM, app + 12, (uint32_t)lround((h / 2 - 23 + 0.5) * 600 / 277));
    drawing = 1; ext_thiscall(c, 0x653229u, ren, 2, full); int ok = ext_thiscall(c, 0x5189beu, 0, 1, &go) & 0xff; drawing = 0; memcpy(GP(app), was, 16); return ok;
}
static uint32_t window(Ctx *c, const char *name, const char *panel)
{
    uint32_t ui = rt_r32(G_MEM, 0x7a065cu), a[2] = {rt_r32(G_MEM, gpstr(c, name)), rt_r32(G_MEM, gpstr(c, panel))}; return ui ? ext_thiscall(c, FX("?FindUIWindow@UIShell@@QAEPAVUIWindow@@PBD0@Z"), ui, 2, a) : 0;
}
static void show_face(Ctx *c, uint32_t w, uint32_t tex)              /* a window gets another picture: each has a reference to its own */
{
    uint32_t old = rt_r32(G_MEM, w + 0x100); ext_thiscall(c, 0x65230eu, RENDERER(), 1, &tex); rt_w32(G_MEM, w + 0x100, tex); if (old) ext_thiscall(c, 0x6518ebu, RENDERER(), 1, &old);
}
/* In multiplayer the corner also has the heroes of the players at other machines: a panel of its own, from the second place on, because
 * a party there was always one character. With several at this Mac it begins below them. */
static void others_below(Ctx *c, int n)
{
    if (n < 1 || !multiplayer(c)) return;
    char at[40]; snprintf(at, sizeof at, "window_portait_panel_%d", n < 7 ? n + 1 : 8);   /* (so spelled in both) */
    uint32_t theirs = window(c, "window_portait_panel_2", "team_portraits"), place = window(c, at, "character_awp");
    int by = theirs && place ? (int)rt_r32(G_MEM, place + 0x64) - (int)rt_r32(G_MEM, theirs + 0x64) : 0; if (!by) return;
    uint32_t d[3] = {gpstr(c, "team_portraits"), 0, (uint32_t)by}; ext_thiscall(c, FX("?ShiftInterface@UIShell@@QAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@HH@Z"), rt_r32(G_MEM, 0x7a065cu), 3, d); LOG("the others' portraits move by %d\n", by);
}
static int party_of(Ctx *c, uint32_t pl, uint32_t at[8])              /* where a player's party keeps its heroes (each place has a Go): all who play at that machine */
{
    uint32_t pa = pl ? ext_thiscall(c, 0x5628bdu, pl, 0, 0) : 0; int n = 0; if (!pa) return 0;
    for (uint32_t p = rt_r32(G_MEM, pa + 0x88); p < rt_r32(G_MEM, pa + 0x8c) && n < 8; p += 4) if (rt_r32(G_MEM, p)) at[n++] = p;
    return n;
}
static int others_heroes(Ctx *c, uint32_t *m, int most)              /* everybody's who plays at another machine */
{
    uint32_t sv = rt_r32(G_MEM, 0x7a05ecu), at[8]; int n = 0; if (!sv) return 0;
    for (uint32_t p = rt_r32(G_MEM, sv + 4); p < rt_r32(G_MEM, sv + 8); p += 4) {
        uint32_t pl = rt_r32(G_MEM, p); if (!pl || pl == rt_r32(G_MEM, sv + 0x14)) continue;
        int k = party_of(c, pl, at); for (int i = 0; i < k && n < most; i++) m[n++] = rt_r32(G_MEM, at[i]);
    }
    return n;
}
/* The game gives every other player one place of that panel (0x517ebb counts them, 0x5182e8 fills it again when their number has
 * changed), for the first hero of the party. Here everybody has one, as long as there are places (seven); those after the first
 * from the moment there is a picture of them (creator_portraits). */
static int with_face(Ctx *c, uint32_t pl, uint32_t at[8])
{
    int n = party_of(c, pl, at), k = n > 0; for (int i = 1; i < n; i++) { uint32_t actor = rt_r32(G_MEM, rt_r32(G_MEM, at[i])); if (actor && rt_r32(G_MEM, actor + 0x20)) at[k++] = at[i]; }
    return k;
}
void creator_corner(Ctx *c, uint32_t addr)
{
    static uint32_t none; static int next, again; uint32_t at[8], eax = c->eax, ecx = c->ecx, edx = c->edx, esp = c->esp;
    if (addr == 0x517f54u) { int n = with_face(c, rt_r32(G_MEM, c->esi), at); if (n > 1) c->ebx += (uint32_t)n - 1; if (c->ebx > 6) c->ebx = 6; }   /* (one is added next) */
    else if (addr == 0x518444u) {                                    /* eax: the place of the first; [ebp-0x10]: the player's in the list; +0x1c: how many places are filled */
        int n = with_face(c, rt_r32(G_MEM, rt_r32(G_MEM, c->ebp - 0x10)), at); if (!none) none = heap_alloc(w32_process_heap, 8, 4);
        if (rt_r32(G_MEM, rt_r32(G_MEM, c->ebp - 0xc) + 0x1c) >= 7) { eax = none; next = 0; } else { if (next > 0 && next < n) eax = at[next]; again = next + 1 < n; }
    } else if (again) { again = 0; next++; c->ebx -= 4; } else next = 0;
    c->eax = eax; c->ecx = ecx; c->edx = edx; c->esp = esp;
}
/* What a place looks and sounds like (fog, music, rain, wind: its mood) comes from a trigger its heroes step into. The host runs
 * those and tells each machine about its own heroes. Somebody who joins a running game is set down in a place at once, and when
 * the word of it comes while they are still loading it is lost: no music, and black where the fog should be, until they come to
 * the next such place. So for a guest's hero who has no mood after two seconds the zones are looked through here.
 * A trigger: +0x4c its Go; +0x60 to +0x64 conditions, 8 bytes each, +4 the object (virtual +0x18: it is a zone, +0x44: this Go
 * at this place is inside); +0x6c to +0x70 actions, 0x68 bytes each, +0x60 the object, +0x30 its texts. */
static uint32_t mood_here(Ctx *c, uint32_t go)                       /* the text with the name of the mood; 0: none */
{
    const uint32_t nil = rt_r32(G_MEM, 0x7a5090u), head = rt_r32(G_MEM, rt_r32(G_MEM, 0x7a063cu) + 0x60); uint32_t at = ext_thiscall(c, 0x537075u, rt_r32(G_MEM, go + 0x40), 0, 0); if (!at || !head) return 0;
    for (uint32_t t = rt_r32(G_MEM, head); t != head;) {
        uint32_t trigger = rt_r32(G_MEM, t + 0x14), its = rt_r32(G_MEM, trigger + 0x4c), text = 0;
        for (uint32_t a = rt_r32(G_MEM, trigger + 0x6c); a < rt_r32(G_MEM, trigger + 0x70) && !text; a += 0x68) {
            uint32_t act = rt_r32(G_MEM, a + 0x60); if (act && rt_r32(G_MEM, act) == 0x7258a8u && rt_r32(G_MEM, a + 0x30) < rt_r32(G_MEM, a + 0x34)) text = rt_r32(G_MEM, a + 0x30);   /* mood_change */
        }
        if (text && its && (rt_r32(G_MEM, its + 0x68) & rt_r32(G_MEM, go + 0x68))) for (uint32_t k = rt_r32(G_MEM, trigger + 0x60); k < rt_r32(G_MEM, trigger + 0x64); k += 8) {
            uint32_t zone = rt_r32(G_MEM, k + 4), arg[2] = {go, at}; if (!zone || !(ext_thiscall(c, rt_r32(G_MEM, rt_r32(G_MEM, zone) + 0x18), zone, 0, 0) & 0xff)) continue;
            if (ext_thiscall(c, rt_r32(G_MEM, rt_r32(G_MEM, zone) + 0x44), zone, 2, arg) & 0xff) return text;
        }
        uint32_t r = rt_r32(G_MEM, t + 8), up;                       /* on to the next one of a std::map */
        if (r != nil) { for (t = r; rt_r32(G_MEM, t) != nil; t = rt_r32(G_MEM, t)) {} }
        else { for (up = rt_r32(G_MEM, t + 4); t == rt_r32(G_MEM, up + 8); up = rt_r32(G_MEM, up + 4)) t = up; if (rt_r32(G_MEM, t + 8) != up) t = up; }
    }
    return 0;
}
static void moods(Ctx *c, const uint32_t *m, int n)                  /* four times a second */
{
    static struct { uint32_t goid; int times; } seen[16]; uint32_t all = rt_r32(G_MEM, 0x7a05d8u);
    if (!all || !rt_r32(G_MEM, 0x7a063cu) || !multiplayer(c) || is_host(c)) return;
    for (int i = 0; i < n && i < 16; i++) {
        uint32_t id = GOID(m[i]), a[2] = {id, 0}; if (seen[i].goid != id) { seen[i].goid = id; seen[i].times = 0; }
        if (seen[i].times > 40 || ext_thiscall(c, 0x591db9u, all, 1, &id) != 0x7a3978u) continue;   /* (that one: none) */
        if (++seen[i].times <= 8 || !(a[1] = mood_here(c, m[i]))) continue;
        ext_thiscall(c, 0x591c37u, all, 2, a); LOG("%08x joined without the mood of the place: %s\n", m[i], rt_r32(G_MEM, a[1]) ? (char *)GP(rt_r32(G_MEM, a[1])) : "");
    }
}
void creator_portraits(Ctx *c)                                       /* camera.c, once a frame, with or without a controller: the members that were made here: with the face they have, after a save was loaded as well */
{
    static struct { uint32_t goid, tex; } done[32]; static char name[32][64]; static int listed = -1; static double looked;
    double now = now_s(); if (now - looked < 0.25 && now >= looked) return;
    looked = now; uint32_t wsp = rt_r32(G_MEM, 0x7a05c0u), ws = wsp ? rt_r32(G_MEM, wsp + 0x20) : 0, m[32];
    if (!wsp || ws == 27 || mk.it || !(w32_callback(c, FX("?IsInGame@@YA_NW4eWorldState@@@Z"), 1, &ws) & 0xff)) return;   /* 27: a cutscene */
    if (rt_rf32(G_MEM, rt_r32(G_MEM, rt_r32(G_MEM, 0x7a0644u) + 0x1e0) + 0x6f4) > 0.001f) return;   /* the picture fades in or out (TimeMgr's fader, 0x5f9aca): the face would be as dark */
    uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, top = c->top; int n = party_members(c, m, 16); if (n > 16) n = 16;
    others_below(c, n); memset(m + n, 0, sizeof *m * (size_t)(32 - n)); if (multiplayer(c)) others_heroes(c, m + 16, 16);
    moods(c, m, n);
    if (listed <= 0) listed = heroes_listed(c, name, 32);
    uint32_t server = rt_r32(G_MEM, 0x7a05ecu), hero = server ? ext_thiscall(c, FX("?GetScreenHero@Server@@QAEPAVGo@@XZ"), server, 0, 0) : 0;   /* the game sees to that one. Those of the others' heroes it aims right only at 800x600 */
    for (int i = 0; i < 32; i++) {
        if (!m[i]) continue;
        uint32_t actor = go_comp(m[i], "?GetActor@Go@@QAEPAVGoActor@@XZ"); if (!actor || m[i] == hero) continue;
        if (done[i].goid == GOID(m[i]) && done[i].tex && rt_r32(G_MEM, actor + 0x20) == done[i].tex) continue;
        int ours = 0; const char *t = template_of(c, m[i]); for (int k = 0; k < listed; k++) ours |= !strcasecmp(name[k], t);
        if (!ours) continue;
        if (!portrait(c, m[i])) continue;
        done[i].goid = GOID(m[i]); done[i].tex = rt_r32(G_MEM, actor + 0x20);
        uint32_t b[3] = {m[i], 1, 1}, icon = w32_callback(c, 0x5dee79u, 3, b), old = icon ? rt_r32(G_MEM, icon + 0x100) : 0;   /* the icon of it in the corner and the inventory was made with the picture there was (0x5df296) */
        for (int k = 2; i >= 16 && old && k <= 8; k++) {             /* the others' panel: each place there has the picture once more */
            char at[32]; snprintf(at, sizeof at, "awp_itemslot_portrait_%d", k); uint32_t w = window(c, at, "team_portraits"); if (w && rt_r32(G_MEM, w + 0x100) == old) show_face(c, w, done[i].tex);
        }
        if (icon && old != done[i].tex) show_face(c, icon, done[i].tex);
        uint32_t ui = rt_r32(G_MEM, 0x7a060cu); if (ui) rt_w32(G_MEM, ui + 0x58, ~0u);   /* and the corner is filled again when the party's size isn't the one it knows (0x49d091) */
        LOG("portrait of %08x: %08x, icon %08x had %08x\n", m[i], done[i].tex, icon, old); break;   /* one at a time */
    }
    c->eax = eax; c->ecx = ecx; c->edx = edx; c->top = top;
}
