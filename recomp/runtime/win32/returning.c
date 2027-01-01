/* Characters that come back: in a multiplayer game whoever joins in on the same Mac picks one of the saved characters, as
 * the first player does in the waiting room.
 *
 * The multiplayer game keeps every character in a file of its own (Save/<name>.dsparty), and saves all of a player's party
 * that way (TattooGame::AutoSaveParty), so the characters of everybody at this Mac are written without any help. Reading
 * them is the game's own work as well: the list with names, classes, skills and portraits is the waiting room's
 * (0x477130); a character becomes one of the world the way a loaded party does (0x4b180d): the text of it is given to all
 * machines under a number ("::import:player:number:member"; 0 is the first player's own), and is the template the new
 * character is cloned from. */
#include "go.h"

#define GAME        0x79cf80u                                        /* the TattooGame */
#define STRING_FREE 0x402cb6u
#define PLAYER()    ({ uint32_t _s = rt_r32(G_MEM, 0x7a05ecu); _s ? rt_r32(G_MEM, _s + 0x14) : 0; })
volatile PadSaved pad_saved[SAVED];
static struct { int n; uint16_t file[SAVED][128]; } list;
static char taken[64][40]; static int takens;                        /* the names of all characters there are files of */
static uint32_t used;                                                /* the numbers that were given out in this world */

static void narrow(char *out, size_t cap, uint32_t w) { size_t i = 0; for (; w && i + 1 < cap && rt_r16(G_MEM, w + 2 * (uint32_t)i); i++) { uint32_t ch = rt_r16(G_MEM, w + 2 * (uint32_t)i); out[i] = (char)(ch < 256 ? ch : '?'); } out[i] = 0; }
int multiplayer(Ctx *c) { return w32_callback(c, 0x575afau, 0, 0) & 0xff; }
static int level_will_do(Ctx *c, float level) { uint32_t a = fbits(level); return ext_thiscall(c, 0x48fb20u, 0, 1, &a) & 0xff; }   /* the waiting room's own check: the world may ask for a level */
int saved_new_allowed(Ctx *c) { return !multiplayer(c) || level_will_do(c, 0); }
int saved_name_taken(Ctx *c, const char *name)                       /* a file of that name, or somebody in the party: one would overwrite the other */
{
    for (int i = 0; i < takens; i++) if (!strcasecmp(taken[i], name)) return 1;
    uint32_t m[16]; int n = party_members(c, m, 16);
    for (int i = 0; i < n && i < 16; i++) { char nm[40]; uint32_t cm = rt_r32(G_MEM, m[i] + 0x10); narrow(nm, sizeof nm, cm ? rt_r32(G_MEM, rt_r32(G_MEM, cm + 0x14)) : 0); if (!strcasecmp(nm, name)) return 1; }
    return 0;
}
int saved_read(Ctx *c)                                               /* the list, without those who are here; how many */
{
    uint32_t esp = c->esp, v = scratch(c, 16), a[2] = {v, 1}, server = rt_r32(G_MEM, 0x7a05ecu); list.n = takens = 0; memset(GP(v), 0, 16);
    if (!multiplayer(c) || !server || !rt_r32(G_MEM, GAME)) { c->esp = esp; return 0; }
    ext_thiscall(c, 0x477130u, rt_r32(G_MEM, GAME), 2, a);
    static const char *const skills[SKILLS] = {"Melee", "Ranged", "Nature Magic", "Combat Magic"};
    for (uint32_t p = rt_r32(G_MEM, v), e = rt_r32(G_MEM, v + 4); p < e; p += 4) {
        uint32_t it = rt_r32(G_MEM, p), pic = rt_r32(G_MEM, it + 0x34); char name[40]; narrow(name, sizeof name, rt_r32(G_MEM, it)); if (!*name) continue;
        int here = saved_name_taken(c, name); if (takens < 64) snprintf(taken[takens++], sizeof taken[0], "%s", name);
        if (here || list.n == SAVED || rt_r8(G_MEM, server + 0x27)) continue;   /* (+0x27: the host allows new characters only) */
        volatile PadSaved *s = &pad_saved[list.n]; memset((void *)s, 0, sizeof *s); snprintf((char *)s->name, sizeof s->name, "%s", name); narrow((char *)s->kind, sizeof s->kind, rt_r32(G_MEM, it + 8));
        for (int k = 0; k <= SKILLS; k++) {                          /* (by name, as the list keeps them; the last one is the overall level) */
            uint32_t key = gpstr(c, k < SKILLS ? skills[k] : "uber"), at = ext_thiscall(c, 0x4b2529u, it + 0x10, 1, &key); float lv = at ? rt_rf32(G_MEM, at + 8) : 0;
            if (k < SKILLS) s->skill[k] = (int)lv; else s->fits = level_will_do(c, lv);
        }
        uint32_t f = rt_r32(G_MEM, it + 0x20); int i = 0; for (; f && i < 127 && rt_r16(G_MEM, f + 2 * (uint32_t)i); i++) list.file[list.n][i] = rt_r16(G_MEM, f + 2 * (uint32_t)i); list.file[list.n][i] = 0; if (!i) continue;
        int w = pic ? (int)rt_r32(G_MEM, pic) : 0, h = pic ? (int)rt_r32(G_MEM, pic + 4) : 0; uint32_t px = pic ? rt_r32(G_MEM, pic + 0xc) : 0;
        if (px && w > 0 && h > 0 && w <= FACE && h <= FACE) { s->w = w; s->h = h; memcpy((void *)s->px, GP(px), 4u * (size_t)(w * h)); }
        LOG("saved character %s, %s, %d %d %d %d, portrait %dx%d%s\n", s->name, s->kind, s->skill[0], s->skill[1], s->skill[2], s->skill[3], w, h, s->fits ? "" : ", below the world's level"); list.n++;
    }
    ext_thiscall(c, 0x482f88u, v, 0, 0); ext_thiscall(c, 0x41f66fu, v, 0, 0);   /* the records, and the array */
    c->esp = esp; return list.n;
}
/* the text of a character (a gpstring) goes to all machines, and is a template there; out: its name, a gpstring */
static int give(Ctx *c, uint32_t text, uint32_t player, uint32_t number, uint32_t out)
{
    uint32_t esp = c->esp, own = scratch(c, 16), all[3] = {player + 0x6c, 0, rt_r32(G_MEM, 0x721418u)}, b[2] = {text, number}; memset(GP(own), 0, 16);
    ext_thiscall(c, 0x4129b3u, own, 3, all);                          /* the player's own character: what whoever comes later is sent */
    ext_thiscall(c, FX("?RSImportCharacter@Player@@QAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@H@Z"), player, 2, b);
    all[0] = own; ext_thiscall(c, 0x4129b3u, player + 0x6c, 3, all); ext_thiscall(c, STRING_FREE, own, 0, 0);
    uint32_t d[3] = {out, rt_r32(G_MEM, player + 0xc), number}; w32_callback(c, 0x53e863u, 3, d); c->esp = esp; return rt_r32(G_MEM, out) != 0;
}
/* the character of the list, given to all machines */
static int import(Ctx *c, int i, uint32_t player, uint32_t number, uint32_t out)
{
    uint32_t esp = c->esp, r = scratch(c, 0x100), type = 4, name = scratch(c, 256), text = scratch(c, 16), ok = 0; memset(GP(r), 0, 0x100); memset(GP(text), 0, 16); memcpy(GP(name), list.file[i], 256);
    ext_thiscall(c, 0x4b08eeu, r, 1, &type);                         /* the reader of saved games */
    if (ext_thiscall(c, 0x4b09aeu, r, 1, &name) & 0xff) {
        uint32_t h = scratch(c, 16), a[2] = {h, 0}; memset(GP(h), 0, 16); ext_thiscall(c, 0x4b2211u, r, 2, a);   /* its first member */
        if (rt_r32(G_MEM, h)) {
            uint32_t w = scratch(c, 32); ext_thiscall(c, 0x41d253u, w, 1, &text);
            if (ext_thiscall(c, 0x442fe0u, rt_r32(G_MEM, h), 1, &w) & 0xff) {
                ok = (uint32_t)give(c, text, player, number, out);
            }
        }
    }
    ext_thiscall(c, STRING_FREE, text, 0, 0); ext_thiscall(c, 0x4b0975u, r, 0, 0); c->esp = esp; return (int)ok;
}
int is_host(Ctx *c) { return w32_callback(c, 0x451838u, 0, 0) & 0xff; }   /* this machine keeps the world: alone, or as the host */
static uint32_t next_number(Ctx *c)                                  /* under which a character goes to the others; a guest who comes back may have the player number of before */
{
    if (!used && !is_host(c)) used = (uint32_t)(time(0) % 100000) * 16;
    return ++used;
}
/* one of the characters that were given, into the party. A guest's Mac can only ask the host to make it: COMING then, and it is in
 * the party a moment later */
static uint32_t enter(Ctx *c, uint32_t t, uint32_t party, uint32_t where)
{
    uint32_t esp = c->esp, req = scratch(c, 64), yes = 1, go = 0, db = rt_r32(G_MEM, 0x7a05c8u); ext_thiscall(c, 0x48e558u, req, 0, 0); rt_w32(G_MEM, req, rt_r32(G_MEM, party + 0x4c));
    ext_thiscall(c, FX("?SetStartingPos@GoCloneReq@@QAEXABUSiegePos@@@Z"), req, 1, &where); ext_thiscall(c, FX("?SetSnapToTerrain@GoCloneReq@@QAEX_N@Z"), req, 1, &yes);
    uint32_t a[2] = {req, rt_r32(G_MEM, t)};
    if (!is_host(c)) { ext_thiscall(c, FX("?RSCloneGo@GoDb@@QAEPAUCookie__@FuBi@@ABUGoCloneReq@@PBD@Z"), db, 2, a); LOG("asked the host for %s\n", GS(a[1])); c->esp = esp; return COMING; }
    uint32_t id = ext_thiscall(c, FX("?SCloneGo@GoDb@@QAEPBUGoid_@@ABUGoCloneReq@@PBD@Z"), db, 2, a); go = w32_callback(c, 0x51ef39u, 1, &id);
    uint32_t pc = go_comp(party, "?GetParty@Go@@QAEPAVGoParty@@XZ"), m[16]; int in = 0, n = party_members(c, m, 16); for (int k = 0; k < n && k < 16; k++) in |= m[k] == go;
    if (go && pc && !in) ext_thiscall(c, FX("?RSAddMemberNow@GoParty@@QAEXPAVGo@@@Z"), pc, 1, &go);
    LOG("%s is %08x%s\n", GS(a[1]), go, in ? ", in the party already" : ""); c->esp = esp; return go;
}
uint32_t saved_make(Ctx *c, int i, uint32_t party, uint32_t where)   /* the new member of the party, COMING, or 0 */
{
    uint32_t esp = c->esp, player = PLAYER(), t = scratch(c, 16), go = 0; memset(GP(t), 0, 16);
    if (player && i >= 0 && i < list.n && import(c, i, player, next_number(c), t)) go = enter(c, t, party, where);
    ext_thiscall(c, STRING_FREE, t, 0, 0); c->esp = esp; return go;
}
uint32_t saved_from(Ctx *c, const char *text, uint32_t party, uint32_t where)   /* the same, from the text of one that was never saved */
{
    uint32_t esp = c->esp, player = PLAYER(), t = scratch(c, 16), str = gpstr(c, text), go = 0; memset(GP(t), 0, 16);
    if (player && give(c, str, player, next_number(c), t)) go = enter(c, t, party, where);
    ext_thiscall(c, STRING_FREE, t, 0, 0); c->esp = esp; return go;
}
void saved_left(void) { used = 0; list.n = 0; }                      /* the world was left */

/* ---------------------------------------------------------------- gold
 * A party has one purse: whoever's gold changes, the others' is made the same (0x56e3c1), and who comes back to life gets what
 * the living have (0x56e42e). In the multiplayer game a party was always one character. With several each would take all of the
 * gold home in a file of their own, so there everybody has a purse of their own; and the dead one's is dropped although the others
 * still have some (0x56e11a). Both are functions of GoInventory's table. */
#define INV_MESSAGE    0x57092au
#define INV_MESSAGE_AT 0x724444u
#define INV_UPDATE     0x570a44u
#define INV_UPDATE_AT  0x72444cu
#define GOLD 0x78u
static int human_party(Ctx *c, uint32_t go) { return go && (ext_thiscall(c, FX("?IsAnyHumanPartyMember@Go@@QBE_NXZ"), go, 0, 0) & 0xff); }
static void purse_update(Ctx *c)                                      /* Update(float): +0x99, this gold has changed */
{
    uint32_t inv = c->ecx, a = ARG(0); if (rt_r8(G_MEM, inv + 0x99) && multiplayer(c)) rt_w8(G_MEM, inv + 0x99, 0);
    ext_thiscall(c, INV_UPDATE, inv, 1, &a); c->esp += 8;
}
static void purse_message(Ctx *c)                                     /* HandleMessage(WorldMessage): it was killed, it was brought back */
{
    uint32_t inv = c->ecx, a = ARG(0), what = rt_r32(G_MEM, a), go = rt_r32(G_MEM, inv + 4), m[16], had[16]; int n = 0;
    if ((what == 0x38 || what == 0x7b) && multiplayer(c) && human_party(c, go)) {
        if (what == 0x7b) { c->esp += 8; return; }                    /* (it does nothing else) */
        uint32_t party = rt_r32(G_MEM, go + 0x6c);
        for (uint32_t p = party ? rt_r32(G_MEM, party + 0x88) : 0, e = party ? rt_r32(G_MEM, party + 0x8c) : 0; p < e && n < 16; p += 4) {
            uint32_t g = rt_r32(G_MEM, p), i = g && g != go ? rt_r32(G_MEM, g + 0x2c) : 0; if (i) { m[n] = i; had[n++] = rt_r32(G_MEM, i + GOLD); rt_w32(G_MEM, i + GOLD, 0); }
        }
    }
    ext_thiscall(c, INV_MESSAGE, inv, 1, &a); for (int i = 0; i < n; i++) rt_w32(G_MEM, m[i] + GOLD, had[i]);
    c->esp += 8;
}
void purses(void)                                                     /* every frame, done once */
{
    if (rt_r32(G_MEM, INV_UPDATE_AT) != INV_UPDATE || rt_r32(G_MEM, INV_MESSAGE_AT) != INV_MESSAGE) return;
    rt_w32(G_MEM, INV_UPDATE_AT, w32_thunk_register("returning!GoInventory::Update", purse_update)); rt_w32(G_MEM, INV_MESSAGE_AT, w32_thunk_register("returning!GoInventory::HandleMessage", purse_message));
}
