/* Legends of Aranna on the base engine: the engine functions the expansion's scripts call, implemented for the GOG
 * 1.11.1 engine (whose executable the build verifies by checksum, so its internal addresses below are fixed).
 * Registered by loa_register() when the expansion's data is active (DS_EXPANSION); see ext.c for how they reach FuBi.
 * Names are the C++ decorated names the scripts' compiler binds to; the signatures follow the calls in the
 * expansion's scripts. */
#include "ext.h"
#include "tank.h"
#include <dirent.h>
#include <math.h>

/* ---- base engine internals (GOG 1.11.1) ---- */
#define GO_SET_MODIFIERS_DIRTY  0x5af628u    /* void Go::SetModifiersDirty(bool) */
#define COMP_GO(comp)           rt_r32(G_MEM, (comp) + 4)      /* GoComponent::m_Go */
#define GO_GOID(go)             rt_r32(G_MEM, (go) + 0x4c)

static void modifiers_dirty(Ctx *c, uint32_t go) { uint32_t a = 1; if (go) ext_thiscall(c, GO_SET_MODIFIERS_DIRTY, go, 1, &a); }

/* ---- helpers ---- */
/* base-engine exports by decorated name, resolved once per call site */
#define FX(name) ({ static uint32_t _a; if (!_a) _a = ext_export(name); _a; })
static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
#define GPSTR_CTOR 0x42aea8u                             /* gpstring::gpstring() */
#define FUEL_HANDLE          0x44375cu   /* FuelHandle::FuelHandle(const char* address) */
#define FUEL_COPY            0x43b7c4u   /* FuelHandle copy constructor */
#define FUEL_FREE            0x43b62bu   /* ~FuelHandle */
#define FUEL_CHILDREN        0x43b69cu   /* ListChildBlocks(vector<FuelHandle>&, depth) */
#define FUEL_CHILDREN_FREE   0x43c169u
#define FUEL_CHILD           0x45d3a7u   /* GetChildBlock(FuelHandle& out, const char*) */
#define FUEL_GET_INT         0x445ae1u   /* Get(const char* key, int&, bool) */
static int fuel_string(Ctx *c, uint32_t h, const char *key, char *out, size_t cap);
static const char *go_template(Ctx *c, uint32_t go);
static uint32_t gstr(const char *s);
uint32_t gpstr(Ctx *c, const char *text);
static float bitsf(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
/* scratch memory on the guest stack for out-parameters (released by scratch_end) */
static uint32_t scratch(Ctx *c, uint32_t n) { c->esp -= (n + 15) & ~15u; return c->esp; }
static void scratch_end(Ctx *c, uint32_t esp) { c->esp = esp; }
static uint32_t goid_go(Ctx *c, uint32_t goid) { return goid ? ext_thiscall(c, FX("?GetGo@Goid_@@ABEPAVGo@@XZ"), goid, 0, 0) : 0; }
/* the nodes of an MSVC std::map in order (map: allocator, then the head node pointer; nodes {left, parent, right, key,
 * value}; leaves point at a shared nil node, the first node's left) */
static int map_nodes(uint32_t map, uint32_t *node, int max)
{
    uint32_t head = rt_r32(G_MEM, map + 4), n = head ? rt_r32(G_MEM, head) : 0, m = 0;   /* head->left: the first node */
    if (!head || n == head) return 0;
    uint32_t nil = rt_r32(G_MEM, n);                                               /* the first node's left is nil */
    while (n != head && m < (uint32_t)max) {
        node[m++] = n;
        uint32_t r = rt_r32(G_MEM, n + 8);
        if (r != nil) { n = r; for (int g = 0; g < 64 && rt_r32(G_MEM, n) != nil; g++) n = rt_r32(G_MEM, n); }
        else {
            uint32_t p = rt_r32(G_MEM, n + 4); int g = 0;
            while (n == rt_r32(G_MEM, p + 8) && g++ < 64) { n = p; p = rt_r32(G_MEM, p + 4); }
            if (rt_r32(G_MEM, n + 8) != p) n = p;
        }
    }
    return (int)m;
}
#define go_comp(c, go, getter) ({ uint32_t _go = (go); _go ? ext_thiscall(c, FX(getter), _go, 0, 0) : 0; })   /* a component (getter: literal) */
#define GO_ASPECT(go)    go_comp(c, go, "?GetAspect@Go@@QAEPAVGoAspect@@XZ")
#define GO_MIND(go)      go_comp(c, go, "?GetMind@Go@@QAEPAVGoMind@@XZ")
#define GO_BODY(go)      go_comp(c, go, "?GetBody@Go@@QAEPAVGoBody@@XZ")
#define GO_ACTOR(go)     go_comp(c, go, "?GetActor@Go@@QAEPAVGoActor@@XZ")
#define GO_MAGIC(go)     go_comp(c, go, "?GetMagic@Go@@QAEPAVGoMagic@@XZ")
#define GO_COMMON(go)    go_comp(c, go, "?GetCommon@Go@@QAEPAVGoCommon@@XZ")
#define GO_PLACEMENT(go) go_comp(c, go, "?GetPlacement@Go@@QAEPAVGoPlacement@@XZ")

/* per-object state the base engine has no field for, keyed by object address or Goid */
typedef struct { uint32_t key, kind; uint32_t v; } Side;
static Side side[16384]; static pthread_mutex_t side_lock = PTHREAD_MUTEX_INITIALIZER;
enum { S_ALLOW_MOVE = 1, S_LODFI, S_PCONTENT_INV, S_DAMAGE_TAKER, S_SPELLBOOK, S_IS_SET_ITEM, S_SET_COUNT, S_REAL_MINUTES, S_COPY_INV,
       S_TRANSFORM, S_OWN_ASPECT, S_OWN_SCALE, S_CREATURE_ASPECT, S_BLEND_SPEED, S_SET_GROUP, S_SET_FILE, S_SHRINK_BASE, S_SHRINK_CHECK };
static uint32_t side_get(uint32_t key, uint32_t kind, uint32_t dflt)
{
    pthread_mutex_lock(&side_lock); uint32_t h = (key * 2654435761u ^ kind * 40503u) & 16383, r = dflt;
    for (int i = 0; i < 16384; i++) { Side *e = &side[(h + (uint32_t)i) & 16383]; if (!e->kind) break; if (e->key == key && e->kind == kind) { r = e->v; break; } }
    pthread_mutex_unlock(&side_lock); return r;
}
static void side_set(uint32_t key, uint32_t kind, uint32_t v)
{
    pthread_mutex_lock(&side_lock); uint32_t h = (key * 2654435761u ^ kind * 40503u) & 16383;
    for (int i = 0; i < 16384; i++) { Side *e = &side[(h + (uint32_t)i) & 16383]; if (!e->kind || (e->key == key && e->kind == kind)) { e->key = key; e->kind = kind; e->v = v; break; } }
    pthread_mutex_unlock(&side_lock);
}

/* ---- Math ---- */
static void Math_LShift(Ctx *c) { RETC((uint32_t)((int32_t)ARG(0) << (ARG(1) & 31))); }
static void Math_RShift(Ctx *c) { RETC((uint32_t)((int32_t)ARG(0) >> (ARG(1) & 31))); }

/* ---- GoAspect: life recovery (the base engine keeps natural/current pairs: unit +0x74/+0x78, period +0x7c/+0x80) ---- */
static void GoAspect_SetNaturalLifeRecoveryUnit(Ctx *c)
{
    rt_wf32(G_MEM, THIS + 0x74, ARGF(0)); modifiers_dirty(c, COMP_GO(THIS)); RET(0, 1);
}
static void GoAspect_SetLifeRecoveryUnit(Ctx *c) { rt_wf32(G_MEM, THIS + 0x78, ARGF(0)); RET(0, 1); }

/* ---- Victory: the expansion's quest calls name the player whose quest log is meant (multiplayer); the base engine keeps
 * one log, which is the player's in single player ---- */
#define GPS "ABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@"
static uint32_t fn_is_completed, fn_is_active, fn_order, fn_activate, fn_deactivate, fn_post_data, fn_post_scid_data, fn_data1;
static void Victory_IsQuestCompleted(Ctx *c) { uint32_t a = ARG(0); RET(ext_thiscall(c, fn_is_completed, THIS, 1, &a) & 0xff, 2); }
static void Victory_IsQuestActive(Ctx *c) { uint32_t a = ARG(0); RET(ext_thiscall(c, fn_is_active, THIS, 1, &a) & 0xff, 2); }
static void Victory_GetQuestOrder(Ctx *c) { uint32_t a = ARG(0); RET(ext_thiscall(c, fn_order, THIS, 1, &a), 2); }
static void Victory_RSActivateQuest(Ctx *c) { uint32_t a[2] = {ARG(0), ARG(1)}; ext_thiscall(c, fn_activate, THIS, 2, a); RET(0, 3); }
static void Victory_RSDeactivateQuest(Ctx *c) { uint32_t a = ARG(0); ext_thiscall(c, fn_deactivate, THIS, 1, &a); RET(0, 2); }

/* ---- world messages: the "activator" travels in the message's data word (WorldMessage::GetData1) ---- */
static void PostWorldMessage_activator(Ctx *c)        /* (event, Goid from, Scid to, Goid activator, float delay) */
{
    uint32_t a[5] = {ARG(0), ARG(1), ARG(2), ARG(3), ARG(4)}; w32_callback(c, fn_post_scid_data, 5, a); RETC(0);
}
static void SPostWorldMessage_goid_data(Ctx *c)       /* (event, Goid from, Goid to, DWORD data, float delay) */
{
    uint32_t a[5] = {ARG(0), ARG(1), ARG(2), ARG(3), ARG(4)}; w32_callback(c, fn_post_data, 5, a); RETC(0);
}
static void SPostWorldMessage_goid(Ctx *c)            /* (event, Goid from, Goid to, float delay) */
{
    uint32_t a[5] = {ARG(0), ARG(1), ARG(2), 0, ARG(3)}; w32_callback(c, fn_post_data, 5, a); RETC(0);
}
static void WorldMessage_GetActivator(Ctx *c) { RET(ext_thiscall(c, fn_data1, THIS, 0, 0), 0); }

/* ---- GoMind ---- */
static void GoMind_SetAllowNewMovementJobs(Ctx *c) { side_set(THIS, S_ALLOW_MOVE, ARG(0) & 0xff); RET(0, 1); }
static void GoMind_GetAllowNewMovementJobs(Ctx *c) { RET(side_get(THIS, S_ALLOW_MOVE, 1), 0); }
static void GoMind_GetBestSupportEnemy(Ctx *c)       /* the first enemy one of the given party members is fighting */
{
    uint32_t coll = ARG(0), best = FX("?GetBestFocusEnemy@GoMind@@QBEPAVGo@@XZ"), r = 0;
    int n = coll ? (int)ext_thiscall(c, FX("?Size@GopColl@@ABEHXZ"), coll, 0, 0) : 0;
    for (int i = 0; i < n && !r; i++) {
        uint32_t k = (uint32_t)i, m = ext_thiscall(c, FX("?Get@GopColl@@ABEPAVGo@@H@Z"), coll, 1, &k), mind = GO_MIND(m);
        if (mind) r = ext_thiscall(c, best, mind, 0, 0);
    }
    if (!r) r = ext_thiscall(c, best, THIS, 0, 0);
    RET(r, 1);
}
static void GoMind_RSApproach(Ctx *c)                /* (Go target, float distance, eQPlace, eActionOrigin, bool) */
{
    uint32_t target = ARG(0), pl = GO_PLACEMENT(target);
    if (pl) {
        uint32_t pos = ext_thiscall(c, FX("?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ"), pl, 0, 0);
        uint32_t a[3] = {pos, ARG(2), ARG(3)}; ext_thiscall(c, FX("?RSMove@GoMind@@QAEXABUSiegePos@@W4eQPlace@@W4eActionOrigin@@@Z"), THIS, 3, a);
    }
    RET(0, 5);
}
/* GoMind::RSCopyMind(const GoMind&): a doppelganger puts its own mind into the copy of the hero it becomes. The settings
 * a mind exposes are carried over: its orders (combat, movement, focus, disposition), whether it may attack and be
 * attacked, and its team; ranges and jobs stay those of the body's template. */
static void GoMind_RSCopyMind(Ctx *c)
{
    uint32_t from = ARG(0), v;
#define COPY(get, set) do { v = ext_thiscall(c, FX(get), from, 0, 0); ext_thiscall(c, FX(set), THIS, 1, &v); } while (0)
    COPY("?GetCombatOrders@GoMind@@QBE?AW4eCombatOrders@@XZ", "?RSSetCombatOrders@GoMind@@QAEXW4eCombatOrders@@@Z");
    COPY("?GetMovementOrders@GoMind@@QBE?AW4eMovementOrders@@XZ", "?RSSetMovementOrders@GoMind@@QAEXW4eMovementOrders@@@Z");
    COPY("?GetFocusOrders@GoMind@@QBE?AW4eFocusOrders@@XZ", "?RSSetFocusOrders@GoMind@@QAEXW4eFocusOrders@@@Z");
    COPY("?GetDispositionOrders@GoMind@@QBE?AW4eActorDisposition@@XZ", "?RSSetDispositionOrders@GoMind@@QAEXW4eActorDisposition@@@Z");
    v = ext_thiscall(c, FX("?GetMayAttack@GoMind@@QBE_NXZ"), from, 0, 0) & 0xff; ext_thiscall(c, FX("?SetMayAttack@GoMind@@QAEX_N@Z"), THIS, 1, &v);
    v = ext_thiscall(c, FX("?GetMayBeAttacked@GoMind@@QBE_NXZ"), from, 0, 0) & 0xff; ext_thiscall(c, FX("?SetMayBeAttacked@GoMind@@QAEX_N@Z"), THIS, 1, &v);
    COPY("?GetAllignedTeam@GoMind@@QBEHXZ", "?SetAllignedTeam@GoMind@@QAEXH@Z");
#undef COPY
    RET(0, 1);
}

/* ---- AIQuery ---- */
static void AIQuery_GetEnemiesOfGoInSphere(Ctx *c)   /* (SiegePos const& centre, float radius, Go const* of, GopColl& out) */
{
    uint32_t out = ARG(3), mind = GO_MIND(ARG(2));
    uint32_t a[3] = {ARG(0), ARG(1), out}; ext_thiscall(c, FX("?GetOccupantsInSphere@AIQuery@@QAE_NABUSiegePos@@MAAUGopColl@@@Z"), THIS, 3, a);
    int n = (int)ext_thiscall(c, FX("?Size@GopColl@@ABEHXZ"), out, 0, 0); uint32_t found[512]; int m = 0;
    for (int i = 0; i < n && m < 512; i++) {
        uint32_t k = (uint32_t)i, o = ext_thiscall(c, FX("?Get@GopColl@@ABEPAVGo@@H@Z"), out, 1, &k);
        if (mind && (ext_thiscall(c, FX("?IsEnemy@GoMind@@QBE_NPBVGo@@@Z"), mind, 1, &o) & 0xff)) found[m++] = o;
    }
    ext_thiscall(c, FX("?Clear@GopColl@@AAEXXZ"), out, 0, 0);
    for (int i = 0; i < m; i++) ext_thiscall(c, FX("?Add@GopColl@@AAEXPAVGo@@@Z"), out, 1, &found[i]);
    RET(m > 0, 4);
}

/* ---- GoActor ---- */
static void GoActor_SAddGenericState_int(Ctx *c)     /* (name, description, int duration, Goid caster) */
{
    uint32_t a[6] = {ARG(0), ARG(1), fbits((float)(int32_t)ARG(2)), ARG(3), ARG(3), fbits(1.0f)};
    ext_thiscall(c, FX("?SAddGenericState@GoActor@@QAEXPBD0MPBUGoid_@@1M@Z"), THIS, 6, a); RET(0, 4);
}
/* generic states: a map at +0x48 (end node at +0x4c) of {description, caster, spell, level, duration} at node+0x14 */
static void GoActor_GetGenericStateCasterGoid(Ctx *c)
{
    uint32_t esp = c->esp, t = scratch(c, 16); rt_w32(G_MEM, t, ARG(0));
    uint32_t a[2] = {t + 4, t}; uint32_t it = ext_thiscall(c, 0x5b90d5u, THIS + 0x48, 2, a);
    uint32_t node = rt_r32(G_MEM, it), r = node == rt_r32(G_MEM, THIS + 0x4c) ? rt_r32(G_MEM, 0x7a1324u) : rt_r32(G_MEM, node + 0x1c);
    scratch_end(c, esp); RET(r, 1);
}
/* skills: a vector of 0x48-byte entries at GoActor +0x18/+0x1c: name (string, its text pointer first), experience
 * +0x2c, bonus from modifiers +0x34 (recomputed with the modifiers), natural level +0x38 */
#define SKILL_XP      0x2c
#define SKILL_BONUS   0x34
#define SKILL_NATURAL 0x38
static uint32_t skill_entry(uint32_t actor, const char *name)
{
    for (uint32_t e = rt_r32(G_MEM, actor + 0x18), end = rt_r32(G_MEM, actor + 0x1c); e && e < end; e += 0x48) {
        uint32_t p = rt_r32(G_MEM, e); if (p && !strcasecmp(GS(p), name)) return e;
    }
    return 0;
}
static void GoActor_RSCopySkills(Ctx *c)             /* (GoActor const& from, float multiplier): every skill's natural level */
{
    uint32_t from = ARG(0); float k = ARGF(1);
    for (uint32_t e = rt_r32(G_MEM, from + 0x18), end = rt_r32(G_MEM, from + 0x1c); e && e < end; e += 0x48) {
        uint32_t p = rt_r32(G_MEM, e); if (!p) continue;
        uint32_t d = skill_entry(THIS, GS(p)); if (d) { rt_wf32(G_MEM, d + SKILL_NATURAL, rt_rf32(G_MEM, e + SKILL_NATURAL) * k); rt_wf32(G_MEM, d + SKILL_XP, rt_rf32(G_MEM, e + SKILL_XP) * k); }
    }
    modifiers_dirty(c, COMP_GO(THIS));
    RET(0, 2);
}

/* ---- Go ---- */
static void Go_SetLodfi(Ctx *c) { side_set(THIS, S_LODFI, ARG(0) & 0xff); RET(0, 1); }
static void Go_CheckModifierRecalc(Ctx *c) { modifiers_dirty(c, THIS); RET(1, 0); }
static void Go_IsImbuedItem(Ctx *c) { RET(0, 0); }
static void Go_GetIsPContentInventory(Ctx *c) { RET(side_get(THIS, S_PCONTENT_INV, 0), 0); }
static void Go_SetIsPContentInventory(Ctx *c) { side_set(THIS, S_PCONTENT_INV, ARG(0) & 0xff); RET(0, 1); }
static void Go_RSSetDoppelgangerStats(Ctx *c)        /* (Go from, float multiplier): life, mana and damage scaled */
{
    uint32_t src = GO_ASPECT(ARG(0)), dst = GO_ASPECT(THIS); float k = ARGF(1);
    if (src && dst) {
        uint32_t life = fbits((float)ext_thiscall_f(c, FX("?GetMaxLife@GoAspect@@QBEMXZ"), src, 0, 0) * k);
        uint32_t mana = fbits((float)ext_thiscall_f(c, FX("?GetMaxMana@GoAspect@@QBEMXZ"), src, 0, 0) * k);
        ext_thiscall(c, FX("?SSetNaturalMaxLife@GoAspect@@QAEXM@Z"), dst, 1, &life); ext_thiscall(c, FX("?SSetMaxLife@GoAspect@@QAEXM@Z"), dst, 1, &life);
        ext_thiscall(c, FX("?SSetCurrentLife@GoAspect@@QAEXM@Z"), dst, 1, &life);
        ext_thiscall(c, FX("?SSetNaturalMaxMana@GoAspect@@QAEXM@Z"), dst, 1, &mana); ext_thiscall(c, FX("?SSetMaxMana@GoAspect@@QAEXM@Z"), dst, 1, &mana);
        ext_thiscall(c, FX("?SSetCurrentMana@GoAspect@@QAEXM@Z"), dst, 1, &mana);
    }
    uint32_t sa = go_comp(c, ARG(0), "?GetAttack@Go@@QAEPAVGoAttack@@XZ"), da = go_comp(c, THIS, "?GetAttack@Go@@QAEPAVGoAttack@@XZ");
    if (sa && da) {
        uint32_t mn = fbits((float)ext_thiscall_f(c, FX("?GetDamageMin@GoAttack@@QBEMXZ"), sa, 0, 0) * k);
        uint32_t mx = fbits((float)ext_thiscall_f(c, FX("?GetDamageMax@GoAttack@@QBEMXZ"), sa, 0, 0) * k);
        ext_thiscall(c, FX("?SetDamageMinNatural@GoAttack@@QAEXM@Z"), da, 1, &mn); ext_thiscall(c, FX("?SetDamageMaxNatural@GoAttack@@QAEXM@Z"), da, 1, &mx);
    }
    modifiers_dirty(c, THIS);
    RET(0, 2);
}
static void GoCloneReq_SetCopyInventory(Ctx *c) { side_set(THIS, S_COPY_INV, ARG(0) & 0xff); RET(0, 1); }

/* ---- Rules ---- */
static void rules_damage(Ctx *c, int max)            /* (Goid attacker, Goid weapon or spell) with the attacker's bonuses */
{
    uint32_t esp = c->esp, t = scratch(c, 16); rt_wf32(G_MEM, t, 0); rt_wf32(G_MEM, t + 4, 0);
    uint32_t a[4] = {ARG(0), ARG(1), t, t + 4}; ext_thiscall(c, FX("?GetDamageRange@Rules@@QAE_NPBUGoid_@@0AAM1@Z"), THIS, 4, a);
    float v = rt_rf32(G_MEM, t + (max ? 4 : 0)); scratch_end(c, esp); RETF(v, 2);
}
static void Rules_GetDamageMin(Ctx *c) { rules_damage(c, 0); }
static void Rules_GetDamageMax(Ctx *c) { rules_damage(c, 1); }
static void Rules_IsMemberofGroup(Ctx *c)            /* (Goid, const gpbstring& group): the object's membership */
{
    uint32_t common = GO_COMMON(goid_go(c, ARG(0))), r = 0;
    if (common) {
        uint32_t m = ext_thiscall(c, FX("?GetMembership@GoCommon@@QBEABVMembership@@XZ"), common, 0, 0), s = ARG(1);
        r = ext_thiscall(c, FX("?Contains@Membership@@QBE_N" GPS "@Z"), m, 1, &s) & 0xff;
    }
    RET(r, 2);
}

/* ---- GoPlacement ---- */
static void GoPlacement_AdjustPosition(Ctx *c)       /* (dx, dy, dz, bool) within the current node */
{
    uint32_t esp = c->esp, t = scratch(c, 32), pos = ext_thiscall(c, FX("?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ"), THIS, 0, 0);
    memcpy(GP(t), GP(pos), 16);
    for (int i = 0; i < 3; i++) rt_wf32(G_MEM, t + 4 * (uint32_t)i, rt_rf32(G_MEM, t + 4 * (uint32_t)i) + ARGF(i));
    uint32_t a[2] = {t, ARG(3) & 0xff}; ext_thiscall(c, FX("?SSetPosition@GoPlacement@@QAEXABUSiegePos@@_N@Z"), THIS, 2, a);
    scratch_end(c, esp); RET(0, 4);
}
static void GoPlacement_OrientToPosition(Ctx *c)     /* turn (about the vertical) to face a position in the same node */
{
    uint32_t pos = ext_thiscall(c, FX("?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ"), THIS, 0, 0), to = ARG(0);
    if (rt_r32(G_MEM, pos + 12) == rt_r32(G_MEM, to + 12)) {
        float dx = rt_rf32(G_MEM, to) - rt_rf32(G_MEM, pos), dz = rt_rf32(G_MEM, to + 8) - rt_rf32(G_MEM, pos + 8);
        if (dx * dx + dz * dz > 1e-6f) {
            float yaw = atan2f(dx, dz) * 0.5f; uint32_t esp = c->esp, q = scratch(c, 16);
            rt_wf32(G_MEM, q, 0); rt_wf32(G_MEM, q + 4, sinf(yaw)); rt_wf32(G_MEM, q + 8, 0); rt_wf32(G_MEM, q + 12, cosf(yaw));
            ext_thiscall(c, FX("?SSetOrientation@GoPlacement@@QAEXABUQuat@@@Z"), THIS, 1, &q); scratch_end(c, esp);
        }
    }
    RET(0, 1);
}

/* ---- GoBody, GoPhysics ---- */
static void GoBody_SetMaxMoveVelocity(Ctx *c) { rt_wf32(G_MEM, THIS + 0x2c, ARGF(0)); RET(0, 1); }
static void GoBody_GetTerrainMovementPermissions(Ctx *c) { RET(rt_r32(G_MEM, THIS + 0x30), 0); }   /* terrain_movement_permissions */
static void GoPhysics_GetSimDuration(Ctx *c) { RETF(ext_thiscall_f(c, 0x5ffeccu, THIS, 0, 0), 0); }   /* the template's sim_duration */
/* WorldFx::GetPosition(script id, SiegePos& out): where an effect script is. The expansion's orb spells ask where their
 * orbiting effect is, to shoot from it. The running scripts are a map (id -> script) in the effect manager; a script
 * knows the Go that owns it (+0xc: the spell), and the caster holds the spell's generic state. The position returned is
 * the caster's, at chest height (the orb circles the caster). */
static int map_nodes(uint32_t map, uint32_t *node, int max);
static int generic_states(uint32_t actor, uint32_t *node, int max);
int party_members(Ctx *c, uint32_t *out, int max);
static void WorldFx_GetPosition(Ctx *c)
{
    uint32_t fx = rt_r32(G_MEM, THIS + 4), mgr = fx ? rt_r32(G_MEM, fx + 0x8c) : 0, id = ARG(0), out = ARG(1), owner = 0;
    static uint32_t node[4096]; int n = mgr ? map_nodes(mgr + 0x10, node, 4096) : 0;
    for (int i = 0; i < n && !owner; i++) if (rt_r32(G_MEM, node[i] + 0xc) == id) { uint32_t sc = rt_r32(G_MEM, node[i] + 0x10); owner = sc ? rt_r32(G_MEM, sc + 0xc) : 0; }
    uint32_t m[16], st[64]; int np = owner ? party_members(c, m, 16) : 0;
    for (int i = 0; i < np; i++) {
        uint32_t actor = GO_ACTOR(m[i]); int k = actor ? generic_states(actor, st, 64) : 0;
        for (int j = 0; j < k; j++) if (rt_r32(G_MEM, st[j] + 0x20) == owner) {
            uint32_t pl = go_comp(c, m[i], "?GetPlacement@Go@@QAEPAVGoPlacement@@XZ"); if (!pl) break;
            uint32_t pos = ext_thiscall(c, FX("?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ"), pl, 0, 0);
            memcpy(GP(out), GP(pos), 16); rt_wf32(G_MEM, out + 4, rt_rf32(G_MEM, out + 4) + 1.2f);   /* SiegePos {x, y, z, node}: chest height */
            RET(1, 2);
        }
    }
    RET(0, 2);
}

/* ---- GoAspect ---- */
static void GoAspect_SetRenderScaleMultiplier(Ctx *c) { rt_wf32(G_MEM, THIS + 0x1c, ARGF(0)); RET(0, 1); }   /* scale_multiplier */
static void GoAspect_HasAspectHandle(Ctx *c) { RET(rt_r32(G_MEM, THIS + 0x34) != 0, 0); }
static void GoAspect_GetNumSubTextures(Ctx *c)        /* the model's texture count (aspect +0x38 -> model -> +0x3c) */
{
    uint32_t inst = rt_r32(G_MEM, THIS + 0x38), shared = inst ? rt_r32(G_MEM, inst) : 0;
    RET(shared ? rt_r32(G_MEM, shared + 0x3c) : 1, 0);
}
static void GoAspect_SetDamageTaker(Ctx *c) { side_set(THIS, S_DAMAGE_TAKER, ARG(0)); RET(0, 1); }
static void GoAspect_ClearDamageTaker(Ctx *c) { side_set(THIS, S_DAMAGE_TAKER, 0); RET(0, 0); }
static void GoAspect_SSetIsSetItem(Ctx *c) { side_set(THIS, S_IS_SET_ITEM, ARG(0) & 0xff); RET(0, 1); }
static void GoAspect_SSetItemNumbers(Ctx *c) { side_set(THIS, S_SET_COUNT, ARG(0)); RET(0, 1); }
/* a set item's set and modifier block, from its set_item script (strings interned; the side table keeps the index) */
static const char *interned[1024]; static int n_interned;
static uint32_t intern(const char *s)
{
    for (int i = 0; i < n_interned; i++) if (!strcmp(interned[i], s)) return (uint32_t)i + 1;
    if (n_interned >= 1024) return 0;
    interned[n_interned++] = strdup(s); return (uint32_t)n_interned;
}
static const char *interned_str(uint32_t i) { return i && i <= (uint32_t)n_interned ? interned[i - 1] : ""; }
static void GoAspect_SSetItemSetGroup(Ctx *c)           /* (gpstring& set name, gpstring& compare name) */
{
    uint32_t t = rt_r32(G_MEM, ARG(1)); side_set(THIS, S_SET_GROUP, intern(t ? GS(t) : "")); RET(0, 2);
}
static void GoAspect_SSetItemSetModName(Ctx *c)          /* (gpstring& modifier file) */
{
    uint32_t t = rt_r32(G_MEM, ARG(0)); side_set(THIS, S_SET_FILE, intern(t ? GS(t) : "")); RET(0, 1);
}
static void GoAspect_SInitISModifierData(Ctx *c) { RET(0, 0); }

/* ---- nema (the renderer's model instances): alpha and ambience live in the instance's diffuse colour ---- */
static void Aspect_InitializeLighting(Ctx *c) { rt_w32(G_MEM, THIS + 0xa8, (ARG(1) << 24) | (ARG(0) & 0xffffff)); RET(0, 2); }
static void Aspect_GetAmbience(Ctx *c) { RET(rt_r32(G_MEM, THIS + 0xa8) & 0xffffff, 0); }
static void Aspect_GetAlpha(Ctx *c) { RET(rt_r32(G_MEM, THIS + 0xa8) >> 24, 0); }
/* nema::Blender::ChangeSpeedModifier(float): the expansion's haste and slow spells lengthen or shorten a creature's
 * animations (the value multiplies their duration), and with them its attacks and casting, which happen on animation
 * events. Applied in Blender::Update (0x69c1be), whose time step is divided by it. */
static void Blender_ChangeSpeedModifier(Ctx *c) { float m = ARGF(0); if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: blender %08x speed modifier %.2f\n", THIS, m); side_set(THIS, S_BLEND_SPEED, (m > 0.999f && m < 1.001f) || m <= 0 ? 0 : fbits(m)); RET(0, 1); }

/* ---- GoMagic: potions keep their remaining (+0x68) and full (+0x6c) amounts in their potion enchantment ---- */
static uint32_t potion_enchantment(uint32_t magic)
{
    uint32_t st = rt_r32(G_MEM, magic + 0x2c); if (!st) return 0;
    for (uint32_t it = rt_r32(G_MEM, st + 4), end = rt_r32(G_MEM, st + 8); it && it != end; it += 4) {
        uint32_t e = rt_r32(G_MEM, it); if (e && G_MEM[e + 0x94]) return e;
    }
    return 0;
}
static void GoMagic_GetPotionAmount(Ctx *c) { uint32_t e = potion_enchantment(THIS); RETF(e ? rt_rf32(G_MEM, e + ((ARG(0) & 0xff) ? 0x6c : 0x68)) : 0.0f, 1); }
static void GoMagic_SSetPotionAmountReally(Ctx *c)
{
    uint32_t e = potion_enchantment(THIS); if (e) { rt_wf32(G_MEM, e + 0x68, ARGF(0)); rt_wf32(G_MEM, e + 0x6c, ARGF(0)); }
    RET(0, 1);
}
static int potion_kind(Ctx *c, const char *what)
{
    if (!(ext_thiscall(c, FX("?IsPotion@GoMagic@@QBE_NXZ"), THIS, 0, 0) & 0xff)) return 0;
    uint32_t name = ext_thiscall(c, FX("?GetTemplateName@Go@@QBEPBDXZ"), COMP_GO(THIS), 0, 0);
    return name && strcasestr((const char *)GP(name), what) != 0;
}
static void GoMagic_IsHealthPotion(Ctx *c) { RET(potion_kind(c, "health"), 0); }
static void GoMagic_IsManaPotion(Ctx *c) { RET(potion_kind(c, "mana"), 0); }

/* ---- GoInventory ---- */
static void GoInventory_GetActiveSpellBook(Ctx *c)    /* one set by SetActiveSpellBook, else the equipped spellbook */
{
    uint32_t r = side_get(THIS, S_SPELLBOOK, 0), slot = 7;   /* es_spellbook */
    if (!r) r = ext_thiscall(c, FX("?GetEquipped@GoInventory@@QBEPAVGo@@W4eEquipSlot@@@Z"), THIS, 1, &slot);
    RET(r, 0);
}
static void GoInventory_SetActiveSpellBook(Ctx *c) { side_set(THIS, S_SPELLBOOK, ARG(0)); RET(0, 1); }
/* template fields the base engine does not use itself, read by name from the object's template */
static int go_template_bool(Ctx *c, uint32_t go, const char *comp, const char *field, int dflt)
{
    if (!go) return dflt;
    uint32_t esp = c->esp, t = scratch(c, 96); snprintf((char *)GP(t), 32, "%s", comp); snprintf((char *)GP(t + 32), 64, "%s", field);
    uint32_t a[3] = {t, t + 32, (uint32_t)dflt}; int r = ext_thiscall(c, FX("?GetComponentBool@Go@@QAE_NPBD0_N@Z"), go, 3, a) & 0xff;
    scratch_end(c, esp); return r;
}
static void GoInventory_IsNonAggressivePack(Ctx *c)    /* pack mules don't fight; the expansion's pack animals do */
{
    int pack = ext_thiscall(c, FX("?IsPackOnly@GoInventory@@QBE_NXZ"), THIS, 0, 0) & 0xff;
    RET(pack && go_template_bool(c, COMP_GO(THIS), "inventory", "is_nonaggressive_pack", 1), 0);
}
static void set_items_update(Ctx *c, uint32_t wielder);
static void GoInventory_SSetDirtySetItem(Ctx *c)       /* (Go* item, machine): a set item was equipped, removed, picked up or dropped */
{
    /* the scripts call this while the item is still changing hands: the bonuses are recounted on the next frame */
    extern uint32_t set_pending[8]; uint32_t w = COMP_GO(THIS); int i = 0;
    while (i < 8 && set_pending[i] && set_pending[i] != w) i++;
    if (i < 8) set_pending[i] = w;
    RET(0, 2);
}
static void GoInventory_TestGet1(Ctx *c) { uint32_t a = ARG(0); RET(ext_thiscall(c, FX("?TestGet@GoInventory@@QBE_NPBUGoid_@@@Z"), THIS, 1, &a) & 0xff, 1); }
static void GoInventory_TestGet2(Ctx *c) { uint32_t a[2] = {ARG(0), ARG(1)}; RET(ext_thiscall(c, FX("?TestGet@GoInventory@@QBE_NPBUGoid_@@_N@Z"), THIS, 2, a) & 0xff, 2); }
static void GoInventory_GetGridbox(Ctx *c) { RET(ext_thiscall(c, FX("?GetGridbox@GoInventory@@QBEPAVUIGridbox@@XZ"), THIS, 0, 0), 0); }

/* ---- singletons and the rest ---- */
static uint32_t singleton(uint32_t *g) { if (!*g) *g = heap_alloc(w32_process_heap, 8, 64); return *g; }
static uint32_t g_transform, g_overhead, g_empty_string;
static void TransformationManager_Singleton(Ctx *c) { RETC(singleton(&g_transform)); }
static void OverheadMap_Singleton(Ctx *c) { RETC(singleton(&g_overhead)); }
/* ---- transformation: the expansion's Transform spells (and its doppelgangers) turn a character into a creature for a
 * while. The base engine can already show a Go with another model than its template's: GoAspect holds the shown
 * ("current") nema aspect at +0x34 (its pointer cached at +0x38) and keeps the template's own at +0x3c while another is
 * shown (body armour is worn this way). The creature's model becomes the current aspect and the body takes the
 * creature's animations (the chore dictionary and bone translator of the creature template's [body]); the character's
 * own aspect, animations and scale come back when it ends. The spell's enchantments give the creature's strength. */
#define CONTENTDB            rt_r32(G_MEM, 0x7a05c4u)
#define ASPECT_STORAGE       rt_r32(G_MEM, 0x7a0664u)   /* nema aspect handles: load, release */
#define ASPECT_OBJECTS       rt_r32(G_MEM, 0x7a05dcu)   /* handle -> nema::Aspect* */
#define NAMING_KEY           rt_r32(G_MEM, 0x7a0464u)   /* model name -> file */
#define TEMPLATE_FIND        0x5252edu   /* ContentDb: GoDataTemplate* by name, loaded (templates load on first use; kept) */
#define TEMPLATE_COMPONENT   0x5f8ea9u   /* GoDataTemplate::FindComponentByName(const char*) -> GoDataComponent* */
#define NAMING_RESOLVE       0x6388aeu   /* bool (const char* name, gpstring& file) */
#define ASPECT_LOAD          0x68d0e0u   /* handle& (handle& out, const char* file, const char* name) */
#define ASPECT_RELEASE       0x68cff5u   /* (handle, bool) */
#define ASPECT_PTR           0x47abebu   /* nema::Aspect* (handle) */
#define ASPECT_TAKE_OVER     0x68ff99u   /* new->(old aspect, visible): placement and state of the one it replaces */
#define ASPECT_TEXTURE       0x532008u   /* GoAspect: (slot, const char* texture or 0 for the model's own) */
#define BODY_LOAD_CHORES     0x5ba227u   /* GoBody: (re)load its animations from its [body] data onto the current aspect */
#define UISHELL (rt_r32(G_MEM, 0x7a065cu))
static void ui_expansion_fixups(Ctx *c);
static const char *gpstr_text(uint32_t g) { uint32_t p = g ? rt_r32(G_MEM, g) : 0; return p ? GS(p) : ""; }
static GasBlock *layer_gas(const char *file, const char *block);
static uint32_t sstr(Ctx *c, const char *s) { uint32_t n = (uint32_t)strlen(s) + 1, g = scratch(c, n); memcpy(GP(g), s, n); return g; }
static uint32_t template_data(Ctx *c, const char *tmpl, const char *component)
{
    uint32_t esp = c->esp, t = sstr(c, tmpl), r = CONTENTDB ? ext_thiscall(c, TEMPLATE_FIND, CONTENTDB, 1, &t) : 0;
    if (r) { uint32_t n = sstr(c, component); r = ext_thiscall(c, TEMPLATE_COMPONENT, r, 1, &n); }
    scratch_end(c, esp); return r;
}
static int template_string(Ctx *c, const char *path, char *out, size_t cap)   /* "template:component:field" */
{
    uint32_t esp = c->esp, p = sstr(c, path);
    uint32_t g = ext_thiscall(c, FX("?GetTemplateString@ContentDb@@QAEABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@PBD@Z"), CONTENTDB, 1, &p);
    uint32_t t = g ? rt_r32(G_MEM, g) : 0; snprintf(out, cap, "%s", t ? GS(t) : ""); scratch_end(c, esp); return *out != 0;
}
static float template_float(Ctx *c, const char *path, float dflt)
{
    uint32_t esp = c->esp, a[2] = {sstr(c, path), fbits(dflt)};
    float v = (float)ext_thiscall_f(c, FX("?GetTemplateFloat@ContentDb@@QAEMPBDM@Z"), CONTENTDB, 2, a); scratch_end(c, esp); return v;
}
static void aspect_show(Ctx *c, uint32_t go, uint32_t aspect, uint32_t h)     /* make h the shown aspect */
{
    uint32_t np = ext_thiscall(c, ASPECT_PTR, ASPECT_OBJECTS, 1, &h), old = rt_r32(G_MEM, aspect + 0x38);
    uint32_t vis = ext_thiscall(c, FX("?IsInAnyScreenWorldFrustum@Go@@QBE_NXZ"), go, 0, 0) & 0xff;
    if (np && old) { uint32_t a[2] = {old, vis}; ext_thiscall(c, ASPECT_TAKE_OVER, np, 2, a); }
    rt_w32(G_MEM, aspect + 0x34, h); rt_w32(G_MEM, aspect + 0x38, np);
    if (np) rt_w32(G_MEM, np + 0x10, GO_GOID(go));
}
static void body_chores(Ctx *c, uint32_t body, uint32_t data)               /* animations from a [body] (0: its own) */
{
    uint32_t own = rt_r32(G_MEM, body + 8), no = 0;
    if (data) rt_w32(G_MEM, body + 8, data);
    ext_thiscall(c, BODY_LOAD_CHORES, body, 1, &no);
    rt_w32(G_MEM, body + 8, own);
}
static int transform_go(Ctx *c, uint32_t go, const char *tmpl)
{
    uint32_t aspect = GO_ASPECT(go), body = GO_BODY(go);
    if (!tmpl || !*tmpl || !aspect || !body || side_get(go, S_TRANSFORM, 0)) return 0;
    char path[256], model[128], file[512] = ""; snprintf(path, sizeof path, "%s:aspect:model", tmpl);
    uint32_t data = template_data(c, tmpl, "body");
    int got = template_string(c, path, model, sizeof model);
    if (!data || !got) { fprintf(stderr, "loa: cannot transform into '%s' (body %08x, model '%s')\n", tmpl, data, model); return 0; }
    uint32_t esp = c->esp, g = scratch(c, 16), out = g + 8;
    ext_thiscall(c, GPSTR_CTOR, g, 0, 0);
    uint32_t a[3] = {sstr(c, model), g};
    if (ext_thiscall(c, NAMING_RESOLVE, NAMING_KEY, 2, a) & 0xff) { uint32_t t = rt_r32(G_MEM, g); snprintf(file, sizeof file, "%s", t ? GS(t) : ""); }
    uint32_t h = 0;
    if (*file) { uint32_t b[3] = {out, sstr(c, file), sstr(c, model)}; h = rt_r32(G_MEM, ext_thiscall(c, ASPECT_LOAD, ASPECT_STORAGE, 3, b)); }
    ext_thiscall(c, 0x48899au, g, 0, 0);                                     /* ~gpstring */
    scratch_end(c, esp);
    if (!h) { fprintf(stderr, "loa: no model %s for '%s'\n", model, tmpl); return 0; }
    side_set(go, S_OWN_ASPECT, rt_r32(G_MEM, aspect + 0x34));                 /* kept (with its reference) until the end */
    side_set(go, S_OWN_SCALE, rt_r32(G_MEM, aspect + 0x18));
    aspect_show(c, go, aspect, h);
    uint32_t np = rt_r32(G_MEM, aspect + 0x38), shared = np ? rt_r32(G_MEM, np) : 0, nt = shared ? rt_r32(G_MEM, shared + 0x3c) : 1;
    for (uint32_t i = 0; i < nt && i < 16; i++) { uint32_t a2[2] = {i, 0}; ext_thiscall(c, ASPECT_TEXTURE, aspect, 2, a2); }   /* its own skins */
    body_chores(c, body, data);
    snprintf(path, sizeof path, "%s:aspect:scale_base", tmpl);
    rt_wf32(G_MEM, aspect + 0x18, template_float(c, path, 1.0f));
    side_set(go, S_TRANSFORM, gstr(tmpl)); side_set(go, S_CREATURE_ASPECT, h);
    if (UISHELL) ui_expansion_fixups(c);
    if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: %08x transformed into %s (model %s)\n", go, tmpl, model);
    return 1;
}
static int untransform_go(Ctx *c, uint32_t go)
{
    uint32_t aspect = GO_ASPECT(go), body = GO_BODY(go), t = side_get(go, S_TRANSFORM, 0), own = side_get(go, S_OWN_ASPECT, 0);
    if (!t || !aspect || !body) return 0;
    uint32_t h = rt_r32(G_MEM, aspect + 0x34);
    if (h == side_get(go, S_CREATURE_ASPECT, 0)) {
        aspect_show(c, go, aspect, own);
        uint32_t r[2] = {h, 1}; ext_thiscall(c, ASPECT_RELEASE, ASPECT_STORAGE, 2, r);
    } else {                     /* the engine changed the model meanwhile (armour put on): it released the creature's */
        uint32_t r[2] = {own, 1}; ext_thiscall(c, ASPECT_RELEASE, ASPECT_STORAGE, 2, r);
        fprintf(stderr, "loa: %08x changed its model while transformed\n", go);
    }
    body_chores(c, body, 0);
    rt_w32(G_MEM, aspect + 0x18, side_get(go, S_OWN_SCALE, rt_r32(G_MEM, aspect + 0x18)));
    side_set(go, S_TRANSFORM, 0); side_set(go, S_OWN_ASPECT, 0); side_set(go, S_CREATURE_ASPECT, 0);
    if (UISHELL) ui_expansion_fixups(c);
    if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: %08x back from %s\n", go, GS(t));
    return 1;
}
/* transformed: by a spell this session (the side table is per object, so it is checked against the actor's state) */
static int generic_states(uint32_t actor, uint32_t *node, int max);
static int is_transformed(Ctx *c, uint32_t go)
{
    if (!go || !side_get(go, S_TRANSFORM, 0)) return 0;
    if (getenv("DS_LOA_TRANSFORMTEST")) return 1;
    uint32_t actor = GO_ACTOR(go), node[64]; if (!actor) return 0;
    int n = generic_states(actor, node, 64);              /* "Transformed" (spells) or "transformed" (doppelgangers) */
    for (int i = 0; i < n; i++) { uint32_t k = rt_r32(G_MEM, node[i] + 0xc); if (k && !strcasecmp(GS(k), "transformed")) return 1; }
    return 0;
}
/* a game saved while transformed stores the character in their own form (see GoAspect::Xfer), but the spell's
 * "Transformed" state and its timer carry on: the creature form is put back, from the spell's own
 * [spell_transformation] templateName */
static void restore_transformation(Ctx *c, uint32_t go)
{
    if (side_get(go, S_TRANSFORM, 0) || !(ext_thiscall(c, FX("?IsScreenPartyMember@Go@@QBE_NXZ"), go, 0, 0) & 0xff)) return;
    uint32_t actor = GO_ACTOR(go), node[64]; if (!actor) return;
    int n = generic_states(actor, node, 64);
    for (int i = 0; i < n; i++) {
        uint32_t k = rt_r32(G_MEM, node[i] + 0xc); if (!k || strcasecmp(GS(k), "transformed")) continue;
        uint32_t sp = goid_go(c, rt_r32(G_MEM, node[i] + 0x20)); if (!sp || sp == go) return;
        uint32_t esp = c->esp, comp = sstr(c, "spell_transformation");
        if (ext_thiscall(c, FX("?HasComponent@Go@@QBE_NPBD@Z"), sp, 1, &comp) & 0xff) {
            uint32_t a[2] = {comp, sstr(c, "templateName")};
            const char *t = gpstr_text(ext_thiscall(c, FX("?GetComponentString@Go@@QAEABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@PBD0@Z"), sp, 2, a));
            char tmpl[96]; snprintf(tmpl, sizeof tmpl, "%s", t); scratch_end(c, esp);
            if (*tmpl && transform_go(c, go, tmpl) && getenv("DS_EXTLOG")) fprintf(stderr, "loa: %08x back in the form of %s after loading\n", go, tmpl);
            return;
        }
        scratch_end(c, esp); return;
    }
}
static void TransformationManager_STransformMe(Ctx *c)          /* (Go*, gpstring& creature template, gpstring& spell) */
{
    uint32_t t = rt_r32(G_MEM, ARG(1)); transform_go(c, ARG(0), t ? GS(t) : ""); RET(0, 3);
}
static void TransformationManager_SUnTransformMe(Ctx *c) { untransform_go(c, ARG(0)); RET(0, 1); }
static void TransformationManager_GetNewTemplateName(Ctx *c)   /* the creature a Go is transformed into, or "" */
{
    uint32_t t = side_get(ARG(0), S_TRANSFORM, 0);
    RET(t ? gpstr(c, GS(t)) : singleton(&g_empty_string), 1);
}
static void Player_GetParty(Ctx *c)
{
    uint32_t server = w32_callback(c, FX("?FUBI_GetClassSingleton@Server@@CAPAV1@XZ"), 0, 0);
    RET(server ? ext_thiscall(c, FX("?GetScreenParty@Server@@QAEPAVGo@@XZ"), server, 0, 0) : 0, 0);
}
/* TimeOfDay +0: real seconds per game minute (Update adds real time at +4); the modifier scales the template's rate */
static void TimeOfDay_SetRealMinutesModifier(Ctx *c)
{
    uint32_t base = side_get(THIS, S_REAL_MINUTES, 0);
    if (!base) { base = rt_r32(G_MEM, THIS); side_set(THIS, S_REAL_MINUTES, base); }
    float m = ARGF(0); if (m > 0.01f) rt_wf32(G_MEM, THIS, bitsf(base) * m);
    RET(0, 1);
}
/* UIGame::SetGameInputBinderActive(bool): the party wrangler turns the game's keys off while the screen fades into a
 * cutscene, so that Esc cannot interrupt it ("black screen of doom"). Nothing in the expansion turns them on again:
 * they come back when the cutscene starts (world state ws_sp_nis) or after 10 seconds at the most. The game's input
 * binder (UIGame+8) handles keys in 0x43b01e. */
static uint32_t game_binder, ui_game; static double binder_off_since;
static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }
static void UIGame_SetGameInputBinderActive(Ctx *c) { binder_off_since = (ARG(0) & 0xff) ? 0 : now_s(); RET(0, 1); }
static void WorldMap_GetUsingPlayerJournal(Ctx *c) { RET(0, 0); }
/* a FuBi enum constant by name: the specs FuBi registers form a list (head 0x79cf38, next +0x28) of
 * {name, ..., ToString +0xc, ..., begin +0x1c, end +0x20} */
static int fubi_enum(Ctx *c, const char *type, const char *name, uint32_t *out)
{
    for (uint32_t sp = rt_r32(G_MEM, 0x79cf38u); sp; sp = rt_r32(G_MEM, sp + 0x28)) {
        uint32_t n = rt_r32(G_MEM, sp); if (!n || strcmp(GS(n), type)) continue;
        uint32_t to_string = rt_r32(G_MEM, sp + 0xc), b = rt_r32(G_MEM, sp + 0x1c), e = rt_r32(G_MEM, sp + 0x20);
        for (uint32_t v = b; v < e; v++) {
            uint32_t r = w32_callback(c, to_string, 1, &v);
            if (r && !strcasecmp(GS(r), name)) { *out = v; return 1; }
        }
    }
    return 0;
}

/* UIPartyManager::RedistributePotions(bool, Goid except): health and mana potions shared evenly among the conscious
 * party members (pack mules hand theirs out; the given member is left out) */
static int redistribute_potions(Ctx *c, uint32_t except);
static void UIPartyManager_RedistributePotions(Ctx *c) { RET(redistribute_potions(c, ARG(1)), 2); }
static int redistribute_potions(Ctx *c, uint32_t except)
{
    static uint32_t il_main, ao_reflex, ls_ok; static int init;
    if (!init) { init = fubi_enum(c, "eInventoryLocation", "il_main", &il_main) && fubi_enum(c, "eActionOrigin", "ao_reflex", &ao_reflex) &&
                        fubi_enum(c, "eLifeState", "ls_alive_conscious", &ls_ok) ? 1 : -1; }
    uint32_t server = w32_callback(c, FX("?FUBI_GetClassSingleton@Server@@CAPAV1@XZ"), 0, 0);
    uint32_t party = server ? ext_thiscall(c, FX("?GetScreenParty@Server@@QAEPAVGo@@XZ"), server, 0, 0) : 0;
    if (init < 0 || !party) return 0;
    uint32_t kids = ext_thiscall(c, FX("?GetChildren@Go@@QBEABUGopColl@@XZ"), party, 0, 0), size = FX("?Size@GopColl@@ABEHXZ"), get = FX("?Get@GopColl@@ABEPAVGo@@H@Z");
    int n = (int)ext_thiscall(c, size, kids, 0, 0); if (n > 16) n = 16;
    uint32_t member[16], inv[16]; int receiver[16], m = 0;
    for (int i = 0; i < n; i++) {
        uint32_t k = (uint32_t)i, g = ext_thiscall(c, get, kids, 1, &k), iv = go_comp(c, g, "?GetInventory@Go@@QAEPAVGoInventory@@XZ"), as = GO_ASPECT(g);
        if (!g || !iv) continue;
        int ok = as && ext_thiscall(c, FX("?GetLifeState@GoAspect@@QBE?AW4eLifeState@@XZ"), as, 0, 0) == ls_ok;
        ok = ok && !(ext_thiscall(c, FX("?IsPackOnly@GoInventory@@QBE_NXZ"), iv, 0, 0) & 0xff) && GO_GOID(g) != except;
        member[m] = g; inv[m] = iv; receiver[m] = ok; m++;
    }
    int nrecv = 0; for (int i = 0; i < m; i++) nrecv += receiver[i];
    if (!nrecv) return 0;
    uint32_t coll = ext_thiscall(c, FX("?GetTempGopColl2@AIQuery@@QAEAAUGopColl@@XZ"), w32_callback(c, FX("?FUBI_GetClassSingleton@AIQuery@@CAPAV1@XZ"), 0, 0), 0, 0);
    for (int kind = 0; kind < 2; kind++) {                 /* health, then mana */
        uint32_t pot[256], own[256]; int np = 0, have[16] = {0};
        for (int i = 0; i < m; i++) {
            ext_thiscall(c, FX("?Clear@GopColl@@AAEXXZ"), coll, 0, 0);
            uint32_t a[2] = {il_main, coll}; ext_thiscall(c, FX("?ListItems@GoInventory@@QBE_NW4eInventoryLocation@@AAUGopColl@@@Z"), inv[i], 2, a);
            int ni = (int)ext_thiscall(c, size, coll, 0, 0);
            for (int j = 0; j < ni && np < 256; j++) {
                uint32_t k = (uint32_t)j, it = ext_thiscall(c, get, coll, 1, &k);
                if (!it || !(ext_thiscall(c, FX("?IsPotion@Go@@QBE_NXZ"), it, 0, 0) & 0xff)) continue;
                uint32_t nm = ext_thiscall(c, FX("?GetTemplateName@Go@@QBEPBDXZ"), it, 0, 0);
                if (!nm || !strcasestr(GS(nm), kind ? "mana" : "health")) continue;
                pot[np] = it; own[np] = (uint32_t)i; np++; have[i]++;
            }
        }
        int share = np / nrecv, extra = np % nrecv, want[16];
        for (int i = 0; i < m; i++) { want[i] = receiver[i] ? share + (extra > 0) : 0; if (receiver[i] && extra > 0) extra--; }
        for (int p = 0; p < np; p++) {                    /* move surplus potions to whoever is short */
            int from = (int)own[p]; if (have[from] <= want[from]) continue;
            for (int to = 0; to < m; to++) {
                if (have[to] >= want[to]) continue;
                uint32_t ca[3] = {pot[p], il_main, 0};
                if (!(ext_thiscall(c, FX("?CanAdd@GoInventory@@QBE_NPBVGo@@W4eInventoryLocation@@_N@Z"), inv[to], 3, ca) & 0xff)) continue;
                uint32_t ta[5] = {pot[p], member[to], il_main, ao_reflex, 0};
                ext_thiscall(c, FX("?RSTransfer@GoInventory@@QAEPAUCookie__@FuBi@@PAVGo@@0W4eInventoryLocation@@W4eActionOrigin@@_N@Z"), inv[from], 5, ta);
                have[from]--; have[to]++; break;
            }
        }
    }
    return 1;
}
/* GoCommon::SToggleTriggeredEffects(event name, on): a status effect (petrify and the like) pauses the effects a
 * creature's template triggers start on that event (a ghost's eye glow on WE_ENEMY_SPOTTED). Off: its running effect
 * scripts stop. On: the template's triggers for the event are read ([common][template_triggers], their
 * call_sfx_script actions) and those scripts run on it again. */
static void GoCommon_SToggleTriggeredEffects(Ctx *c)
{
    uint32_t go = COMP_GO(THIS), on = ARG(1) & 0xff, t = rt_r32(G_MEM, ARG(0)); const char *ev = t ? GS(t) : "";
    uint32_t fx = w32_callback(c, FX("?FUBI_GetClassSingleton@WorldFx@@KAPAV1@XZ"), 0, 0); if (!fx || !go) RET(0, 2);
    if (!on) {
        uint32_t fxm = rt_r32(G_MEM, fx + 4), mgr = fxm ? rt_r32(G_MEM, fxm + 0x8c) : 0, ids[64]; int ni = 0;
        static uint32_t node[4096]; int n = mgr ? map_nodes(mgr + 0x10, node, 4096) : 0;
        for (int i = 0; i < n && ni < 64; i++) { uint32_t sc = rt_r32(G_MEM, node[i] + 0x10); if (sc && rt_r32(G_MEM, sc + 0xc) == GO_GOID(go)) ids[ni++] = rt_r32(G_MEM, node[i] + 0xc); }
        for (int i = 0; i < ni; i++) ext_thiscall(c, FX("?StopScript@WorldFx@@QAEXPBUSFxSID_@@@Z"), fx, 1, &ids[i]);
        if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: %d triggered effects of %08x paused\n", ni, go);
        RET(0, 2);
    }
    uint32_t data = rt_r32(G_MEM, THIS + 8);                                   /* the template's [common] */
    if (!data) RET(0, 2);
    uint32_t esp = c->esp, h = scratch(c, 16), vec = scratch(c, 16); memset(GP(vec), 0, 16);
    uint32_t ga[2] = {h, sstr(c, "template_triggers")}; ext_thiscall(c, 0x53314bu, data, 2, ga);
    if (rt_r32(G_MEM, h) || rt_r32(G_MEM, h + 4)) {
        uint32_t la[2] = {vec, 1}; ext_thiscall(c, FUEL_CHILDREN, h, 2, la);
        static uint32_t we_unknown; if (!we_unknown) fubi_enum(c, "eWorldEvent", "we_unknown", &we_unknown);
        for (uint32_t e = rt_r32(G_MEM, vec + 4), end = rt_r32(G_MEM, vec + 8); e && e < end; e += 8) {
            char cond[160], act[160];
            if (!fuel_string(c, e, "condition*", cond, sizeof cond)) fuel_string(c, e, "condition", cond, sizeof cond);
            if (!fuel_string(c, e, "action*", act, sizeof act)) fuel_string(c, e, "action", act, sizeof act);
            if (!strcasestr(cond, ev) || !strcasestr(act, "call_sfx_script")) continue;
            char name[64] = ""; const char *q = strchr(act, '"'); if (q) { const char *z = strchr(q + 1, '"'); if (z) snprintf(name, sizeof name, "%.*s", (int)(z - q - 1), q + 1); }
            if (!*name) continue;
            uint32_t lesp = c->esp, ra[6] = {sstr(c, name), GO_GOID(go), GO_GOID(go), sstr(c, ""), GO_GOID(go), we_unknown};
            ext_thiscall(c, FX("?SRunScript@WorldFx@@QAEPBUSFxSID_@@PBDPBUGoid_@@101W4eWorldEvent@@@Z"), fx, 6, ra);
            scratch_end(c, lesp);
            if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: triggered effect %s of %08x resumed\n", name, go);
        }
        ext_thiscall(c, FUEL_CHILDREN_FREE, vec, 0, 0);
    }
    ext_thiscall(c, FUEL_FREE, h, 0, 0); scratch_end(c, esp);
    RET(0, 2);
}
static void GoDb_SRemoveEnchantments(Ctx *c)      /* (Goid target, Goid source, bool now): the engine's own removal by source */
{
    if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: removing enchantments of %08x from %08x (now %u)\n", ARG(1), ARG(0), ARG(2) & 0xff);
    uint32_t a[3] = {ARG(0), ARG(1), ARG(2) & 0xff}; ext_thiscall(c, 0x544d0du, THIS, 3, a);
    RET(0, 3);
}
static void Rules_RSSetNaturalSkillLevel(Ctx *c)    /* (Goid, const char* skill, float level) */
{
    uint32_t go = goid_go(c, ARG(0)), actor = GO_ACTOR(go), e = actor ? skill_entry(actor, GS(ARG(1))) : 0;
    if (e) { rt_wf32(G_MEM, e + SKILL_NATURAL, ARGF(2)); modifiers_dirty(c, go); }
    RET(0, 3);
}

/* ---- jat_approach: the expansion's new AI job ("move near an object"), job type 33 after the base engine's 33 ----
 * The job types' names come from ToString/FromString (overridden for 33), FuBi learns the constants from the enum's
 * registration (count raised to 34 when it is constructed), and every mind loads its job scripts from its template in
 * a loop to 33 (a hook at the loop's end adds jat_approach). Job flags: those of jat_follow. */
#define JAT_APPROACH 33u
#define JAT_FOLLOW   19u
int loa_active;
static uint32_t gstr(const char *s) { uint32_t g = heap_alloc(w32_process_heap, 8, (uint32_t)strlen(s) + 1); strcpy((char *)GP(g), s); return g; }
static uint32_t s_jat_approach, s_jat_none, s_qt_underattack;
#define QT_UNDERATTACK 49u            /* the expansion's query trait: someone is fighting the object */

/* ---- interface: the expansion's screens have parts the base engine does not manage (pack-animal inventories, the
 * transformed-hero portrait overlay); after the engine shows an interface or a group they are put back as the
 * expansion's engine would have them: hidden unless their feature is in use ---- */
#define UI_FIND_WINDOW 0x6e06d3u      /* UIWindow* UIShell::FindUIWindow(const char* name, const char* interface) */
static int ui_wrapping;
static void ui_show_window_in(Ctx *c, const char *name, const char *in, int show)   /* in: the interface, or 0 for the first that has such a window */
{
    uint32_t esp = c->esp, n = scratch(c, 128); snprintf((char *)GP(n), 64, "%s", name); snprintf((char *)GP(n + 64), 64, "%s", in ? in : "");
    uint32_t a[2] = {n, in ? n + 64 : 0}, w = ext_thiscall(c, UI_FIND_WINDOW, UISHELL, 2, a);
    if (w && !G_MEM[w + 0x108] != !show) { uint32_t v = !!show; ext_thiscall(c, rt_r32(G_MEM, rt_r32(G_MEM, w) + 0x48), w, 1, &v); }   /* SetVisible */
    scratch_end(c, esp);
}
#define ui_show_window(c, name, show) ui_show_window_in(c, name, 0, show)
#define ui_hide_window(c, name) ui_show_window(c, name, 0)
static void ui_hide_group(Ctx *c, const char *group)
{
    uint32_t esp = c->esp, n = scratch(c, 64); snprintf((char *)GP(n), 64, "%s", group);
    uint32_t a[4] = {n, 0, 0, 0}; ext_thiscall(c, 0x6dee75u, UISHELL, 4, a);
    scratch_end(c, esp);
}
static int is_transformed(Ctx *c, uint32_t go);
int party_members(Ctx *c, uint32_t *out, int max);
static void restore_transformation(Ctx *c, uint32_t go);
static struct { int rings, vo; int vo_volume; int loaded; } opt = {1, 1, 85, 0};   /* the expansion's own options (volume 0-127, as the engine's) */
static void opt_load(void);
static void apply_rings(Ctx *c);
static void sell_button_text(Ctx *c);
static void ui_expansion_fixups(Ctx *c)
{
    char n[64]; uint32_t m[16]; int np = party_members(c, m, 16);
    if (!opt.loaded) opt_load();
    if (!opt.rings) apply_rings(c);
    sell_button_text(c);
    for (int i = 1; i <= 8; i++) {   /* the "transformed" mark on the portraits of transformed party members */
        snprintf(n, sizeof n, "awp_transformed_portrait_%d", i); ui_show_window(c, n, i <= np && is_transformed(c, m[i - 1]));
        ui_show_window_in(c, n, "team_portraits", 0);   /* the other players' heroes in a multiplayer game have the same mark */
        /* ShowGroup reveals this expansion-only orange warning, but the base party manager never updates it: kept
         * hidden until offscreen-attack tracking exists (health warning, unconscious and death overlays are separate) */
        snprintf(n, sizeof n, "awp_portrait_offscreen_attack_%d", i); ui_hide_window(c, n);
        snprintf(n, sizeof n, "multi_inventory_dsx_pack_animal_%d", i); ui_hide_group(c, n);
    }
    ui_hide_group(c, "dsx_pack_animal_inventory");
}
/* run the original function (the override steps aside while it runs), then the fix-ups; nargs: its stack arguments */
static int ui_wrap(Ctx *c, uint32_t fn, int nargs)
{
    if (ui_wrapping || !UISHELL) return 0;
    ui_wrapping = 1;
    uint32_t a[4]; for (int i = 0; i < nargs; i++) a[i] = ARG(i);
    ext_thiscall(c, fn, c->ecx, nargs, a);
    ui_expansion_fixups(c);
    ui_wrapping = 0;
    c->esp += 4 + 4 * (uint32_t)nargs; return 1;
}

static void world_map_open(Ctx *c);
static void world_map_close(Ctx *c);
static int end_party_spells(Ctx *c, int transforms);
static void publish_keys(Ctx *c, uint32_t uigame);
/* ---- the expansion's options: a second page of audio options (voice-overs) and "Enable Selection Rings" on the
 * game options' second page. Kept in loa_options.txt next to the expansion's settings. ---- */
static const char *opt_path(void)
{
    static char host[2048];
    if (!*host && w32_host_path("C:\\Users\\player\\Documents\\Dungeon Siege LOA\\loa_options.txt", host, sizeof host, 1)) *host = 0;
    return host;
}
static void opt_load(void)
{
    opt.loaded = 1; FILE *f = *opt_path() ? fopen(opt_path(), "r") : 0; char line[128];
    if (!f) {               /* not set here yet: as in the profile's prefs.gas (where the original keeps them; e.g. a copied profile) */
        char host[2048], v[16];
        if (!w32_host_path("C:\\Users\\player\\Documents\\Dungeon Siege LOA\\prefs.gas", host, sizeof host, 0) && (f = fopen(host, "r"))) {
            while (fgets(line, sizeof line, f)) {
                if (sscanf(line, " use_voiceovers = %15[a-z]", v) == 1) opt.vo = !strcmp(v, "true");
                sscanf(line, " sound_voiceover_volume = %d", &opt.vo_volume);
            }
            fclose(f);
        }
        return;
    }
    while (fgets(line, sizeof line, f)) { sscanf(line, "selection_rings = %d", &opt.rings); sscanf(line, "use_voiceovers = %d", &opt.vo); sscanf(line, "sound_voiceover_volume = %d", &opt.vo_volume); }
    fclose(f);
    if (opt.vo_volume < 0 || opt.vo_volume > 127) opt.vo_volume = 85;
}
static void opt_save(void)
{
    FILE *f = *opt_path() ? fopen(opt_path(), "w") : 0; if (!f) return;
    fprintf(f, "selection_rings = %d\nuse_voiceovers = %d\nsound_voiceover_volume = %d\n", opt.rings, opt.vo, opt.vo_volume); fclose(f);
}
static void apply_rings(Ctx *c)                          /* the party's selection rings */
{
    uint32_t m[16]; int n = party_members(c, m, 16);
    for (int i = 0; i < n; i++) { uint32_t a = GO_ASPECT(m[i]), v = !!opt.rings; if (a) ext_thiscall(c, FX("?SetDrawSelectionIndicator@GoAspect@@QAEX_N@Z"), a, 1, &v); }
}
static void ui_group(Ctx *c, const char *group, int show)
{
    uint32_t esp = c->esp, a[4] = {sstr(c, group), !!show, 0, 0}; ext_thiscall(c, 0x6dee75u, UISHELL, 4, a); scratch_end(c, esp);
}
static void ui_text(Ctx *c, const char *window, const char *iface, const char *text)
{
    uint32_t esp = c->esp, f[2] = {sstr(c, window), sstr(c, iface)}, w = ext_thiscall(c, UI_FIND_WINDOW, UISHELL, 2, f);
    if (w) { uint32_t ta[2] = {gpstr(c, text), 0}; ext_thiscall(c, FX("?SetText@UIText@@AAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@_N@Z"), w, 2, ta); }
    scratch_end(c, esp);
}
static void options_audio_page(Ctx *c, int page)
{
    ui_group(c, "options_audio_1", page == 1); ui_group(c, "options_audio_more", page == 1);
    ui_group(c, "options_audio_2", page == 2); ui_group(c, "options_audio_back", page == 2);
    if (page == 2) {
        ui_text(c, "button_vosounds_text", "options_audio", opt.vo ? "On" : "Off");
        uint32_t esp = c->esp, f[2] = {sstr(c, "slider_voiceovervolume"), sstr(c, "options_audio")}, w = ext_thiscall(c, UI_FIND_WINDOW, UISHELL, 2, f);
        uint32_t v = (uint32_t)((opt.vo_volume * 100 + 63) / 127); if (w) ext_thiscall(c, 0x6f92a7u, w, 1, &v);   /* UISlider::SetValue (0-100) */
        scratch_end(c, esp);
    }
}
static int options_message(Ctx *c, const char *m, uint32_t window)
{
    if (!opt.loaded) opt_load();
    if (!strcmp(m, "show_options_audio") || !strcmp(m, "options_audio_back") || !strcmp(m, "default_options_audio")) options_audio_page(c, 1);
    else if (!strcmp(m, "options_audio_more")) options_audio_page(c, 2);
    else if (!strcmp(m, "toggle_vosounds")) { opt.vo = !opt.vo; ui_text(c, "button_vosounds_text", "options_audio", opt.vo ? "On" : "Off"); }
    else if (!strcmp(m, "slider_change_volume_voiceover")) { if (window) opt.vo_volume = ((int)rt_r32(G_MEM, window + 0x1e8) * 127 + 50) / 100; }
    else if (!strcmp(m, "show_options_game") || !strcmp(m, "options_game_back")) ui_group(c, "options_game_selection_rings", 0);
    else if (!strcmp(m, "options_game_more")) { ui_group(c, "options_game_selection_rings", 1); ui_text(c, "button_selection_rings_text", "options_game", opt.rings ? "On" : "Off"); }
    else if (!strcmp(m, "toggle_selection_rings")) { opt.rings = !opt.rings; ui_text(c, "button_selection_rings_text", "options_game", opt.rings ? "On" : "Off"); }
    else if (!strcmp(m, "set_options")) { opt_save(); apply_rings(c); }
    else if (!strcmp(m, "cancel_options")) opt_load();
    else return 0;
    return 1;
}
/* ---- the intro: the expansion shows Mad Doc Software's logo after Gas Powered Games' (its intro_maddoc interface, and
 * the maddoc fades and beat of its intro_settings). The base game's intro steps through named fades and beats (the
 * current one's name at +0x10, a beat's remaining time at +0xc); the logo's steps are added between the Gas Powered
 * Games fade-out and the monologue beat. ---- */
static GasBlock *intro_settings(void)
{
    static GasBlock *g; static int tried;
    if (!tried) { tried = 1; g = layer_gas("ui/config/intro_settings/intro_settings.gas", "intro_settings"); }
    return g;
}
static void intro_step(Ctx *c, uint32_t intro, const char *name)   /* the intro's current step; a beat starts its timer */
{
    uint32_t esp = c->esp, a[2] = {sstr(c, name), (uint32_t)strlen(name)};
    ext_thiscall(c, 0x402be9u, intro + 0x10, 2, a); scratch_end(c, esp);                 /* gpstring::assign(const char*, len) */
    const char *beat = gas_get(gas_child(intro_settings(), "beats"), name, 0);
    if (beat) rt_wf32(G_MEM, intro + 0xc, (float)atof(beat));
}
static void intro_fade(Ctx *c, const char *fade)              /* fade the logo panels (their group) as configured */
{
    const char *v = gas_get(gas_child(intro_settings(), "fades"), fade, 0); double dur = 2, from = 0, to = 1;
    if (v) sscanf(v, "%lf , %lf , %lf", &dur, &from, &to);
    uint32_t esp = c->esp, f[2] = {sstr(c, "md_panel_1"), sstr(c, "intro_maddoc")}, w = ext_thiscall(c, UI_FIND_WINDOW, UISHELL, 2, f);
    scratch_end(c, esp);
    if (!w) return;
    uint32_t a[8]; memcpy(&a[0], &dur, 8); memcpy(&a[2], &from, 8); memcpy(&a[4], &to, 8); a[6] = w; a[7] = 0;
    ext_thiscall(c, 0x701e8au, rt_r32(G_MEM, 0x7a08e8u), 8, a);
}
static int intro_message(Ctx *c, uint32_t intro, const char *m)
{
    uint32_t t = rt_r32(G_MEM, intro + 0x10); const char *cur = t ? GS(t) : "";
    if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: intro message %s (step %s)\n", m, cur);
    static uint32_t ui_hide, ui_activate;
    if (!ui_hide) { ui_hide = FX("?HideInterface@UIShell@@QAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@@Z");
                    ui_activate = FX("?ActivateInterface@UIShell@@QAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@_N@Z"); }
    if (!strcmp(m, "end_gaspowered_fade") && !strcmp(cur, "gaspowered_fade_out") && intro_settings()) {
        uint32_t g = gpstr(c, "intro_gaspowered"); ext_thiscall(c, ui_hide, UISHELL, 1, &g);
        uint32_t a[2] = {gpstr(c, "ui:interfaces:intro:intro_maddoc"), 1}; ext_thiscall(c, ui_activate, UISHELL, 2, a);
        intro_fade(c, "maddoc_fade_in"); intro_step(c, intro, "maddoc_fade_in");
        return 1;
    }
    if (!strcmp(m, "end_maddoc_fade")) {
        if (!strcmp(cur, "maddoc_fade_in")) intro_step(c, intro, "maddoc_beat");
        else if (!strcmp(cur, "maddoc_fade_out")) {
            uint32_t g = gpstr(c, "intro_maddoc"); ext_thiscall(c, ui_hide, UISHELL, 1, &g);
            intro_step(c, intro, "monolog_beat");                 /* where the base game goes after its own logos */
        }
        return 1;
    }
    return 0;
}
/* ---- shops: the expansion's Sell All button sells everything in the shopper's inventory that is not equipped; its
 * list keeps one kind of item. Prices and the transfer are the store's own, as when an item is dragged in. The store
 * screen's manager holds the store's and the shopper's Goids at +0 and +4. ---- */
static const char *const sell_options[] = {"Sell All", "Sell All but Potions", "Sell All but Spells", "Sell All but Unique Spells", "Sell All but Magic Items"};
static int sell_option;
#define STORE_MANAGER   rt_r32(G_MEM, 0x7a0948u)
#define STORE_PRICE     0x5dd6b8u    /* GoStore: the price the store pays (Goid item, bool) */
#define STORE_ADD       0x5db7d0u    /* GoStore::RSAddToStore(Goid item, Goid seller, int price) */
static int item_list_at(Ctx *c, uint32_t inv, uint32_t *out, int max, const char *where);
static int item_list(Ctx *c, uint32_t inv, uint32_t *out, int max) { return item_list_at(c, inv, out, max, "il_main"); }   /* the grid */
static int item_list_at(Ctx *c, uint32_t inv, uint32_t *out, int max, const char *where)
{
    static uint32_t loc[2]; static const char *name[2] = {"il_main", "il_all"}; int w = strcmp(where, "il_main") != 0;
    if (!loc[w] && !fubi_enum(c, "eInventoryLocation", name[w], &loc[w])) return 0;
    uint32_t il_main = loc[w];
    uint32_t coll = ext_thiscall(c, FX("?GetTempGopColl2@AIQuery@@QAEAAUGopColl@@XZ"), w32_callback(c, FX("?FUBI_GetClassSingleton@AIQuery@@CAPAV1@XZ"), 0, 0), 0, 0);
    ext_thiscall(c, FX("?Clear@GopColl@@AAEXXZ"), coll, 0, 0);
    uint32_t a[2] = {il_main, coll}; ext_thiscall(c, FX("?ListItems@GoInventory@@QBE_NW4eInventoryLocation@@AAUGopColl@@@Z"), inv, 2, a);
    int n = (int)ext_thiscall(c, FX("?Size@GopColl@@ABEHXZ"), coll, 0, 0), m = 0;
    for (int i = 0; i < n && m < max; i++) { uint32_t k = (uint32_t)i, g = ext_thiscall(c, FX("?Get@GopColl@@ABEPAVGo@@H@Z"), coll, 1, &k); if (g) out[m++] = g; }
    return m;
}
static const char *go_template(Ctx *c, uint32_t go) { uint32_t t = ext_thiscall(c, FX("?GetTemplateName@Go@@QBEPBDXZ"), go, 0, 0); return t ? GS(t) : ""; }
static int is_(Ctx *c, uint32_t go, uint32_t fn) { return (int)(ext_thiscall(c, fn, go, 0, 0) & 0xff); }
static void auto_sell(Ctx *c)
{
    uint32_t mgr = STORE_MANAGER; if (!mgr) return;
    uint32_t store = goid_go(c, rt_r32(G_MEM, mgr)), shopper = goid_go(c, rt_r32(G_MEM, mgr + 4));
    uint32_t gostore = store ? rt_r32(G_MEM, store + 0x48) : 0, inv = shopper ? go_comp(c, shopper, "?GetInventory@Go@@QAEPAVGoInventory@@XZ") : 0;
    if (!gostore || !inv) return;
    static uint32_t items[512], known[512]; int n = item_list(c, inv, items, 512), nk = 0, sold = 0;
    if (sell_option == 3)                                  /* the spells already in the shopper's spellbooks */
        for (int i = 0; i < n; i++) if (is_(c, items[i], FX("?IsSpellBook@Go@@QBE_NXZ"))) {
            uint32_t bi = go_comp(c, items[i], "?GetInventory@Go@@QAEPAVGoInventory@@XZ"), sp[64]; int ns = bi ? item_list(c, bi, sp, 64) : 0;
            for (int j = 0; j < ns && nk < 512; j++) known[nk++] = sp[j];
        }
    n = item_list(c, inv, items, 512);                     /* (the list was reused for the spellbooks) */
    for (int i = 0; i < n; i++) {
        uint32_t it = items[i], one = 1;
        if (is_(c, it, FX("?IsEquipped@Go@@QBE_NXZ")) || is_(c, it, FX("?IsGold@Go@@QBE_NXZ")) || is_(c, it, FX("?IsSpellBook@Go@@QBE_NXZ"))) continue;
        if (is_(c, it, FX("?HasInventory@Go@@QBE_NXZ"))) continue;                                  /* backpacks keep their contents */
        if (rt_r32(G_MEM, it + 0x24)) continue;                                                     /* as the store's own sale */
        uint32_t esp = c->esp, a[3] = {sstr(c, "gui"), sstr(c, "can_sell"), one};
        int can = (int)(ext_thiscall(c, FX("?GetComponentBool@Go@@QAE_NPBD0_N@Z"), it, 3, a) & 0xff); scratch_end(c, esp);
        if (!can) continue;
        int spell = is_(c, it, FX("?IsSpell@Go@@QBE_NXZ"));
        if (sell_option == 1 && is_(c, it, FX("?IsPotion@Go@@QBE_NXZ"))) continue;
        if (sell_option == 2 && spell) continue;
        if (sell_option == 3 && spell) {                   /* keep one of each spell not yet in a spellbook */
            int have = 0; const char *t = go_template(c, it);
            for (int j = 0; j < nk && !have; j++) have = !strcasecmp(go_template(c, known[j]), t);
            if (!have) { if (nk < 512) known[nk++] = it; continue; }
        }
        if (sell_option == 4) { uint32_t mg = go_comp(c, it, "?GetMagic@Go@@QAEPAVGoMagic@@XZ"); if (mg && is_(c, mg, FX("?HasNonInnateEnchantments@GoMagic@@QAE_NXZ"))) continue; }
        uint32_t p[2] = {GO_GOID(it), 0}, price = ext_thiscall(c, STORE_PRICE, gostore, 2, p);
        G_MEM[gostore + 0x64] = 1;
        uint32_t s3[3] = {GO_GOID(it), GO_GOID(shopper), price}; ext_thiscall(c, STORE_ADD, gostore, 3, s3);
        sold++;
    }
    if (!sold) return;
    uint32_t esp = c->esp, v[2] = {sstr(c, "sell"), 0}; ext_thiscall(c, FX("?PlayVoiceSound@Go@@QAEKPBD_N@Z"), store, 2, v); scratch_end(c, esp);
    G_MEM[rt_r32(G_MEM, gostore + 0x14) + 0x1a6] = 0;     /* then the store screen's refresh, as after a sale */
    if (ext_thiscall(c, 0x5dd3f7u, gostore, 0, 0) & 0xff) { uint32_t g = rt_r32(G_MEM, gostore + 0x14); ext_thiscall(c, 0x5003f8u, rt_r32(G_MEM, 0x7a0944u), 1, &g); }
    if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: sold %d items (%s)\n", sold, sell_options[sell_option]);
}
static void sell_button_text(Ctx *c) { ui_text(c, "text_auto_sell", "store", sell_options[sell_option]); }
static uint32_t sell_listbox(Ctx *c)
{
    uint32_t esp = c->esp, f[2] = {sstr(c, "listbox_auto_sell_options"), sstr(c, "store")}, w = ext_thiscall(c, UI_FIND_WINDOW, UISHELL, 2, f);
    scratch_end(c, esp); return w;
}
static void sell_list(Ctx *c, int show)
{
    uint32_t lb = sell_listbox(c); if (!lb) return;
    if (show) {
        ext_thiscall(c, FX("?RemoveAllElements@UIListbox@@QAEXXZ"), lb, 0, 0);
        for (int i = 0; i < 5; i++) { uint32_t a[2] = {gpstr(c, sell_options[i]), (uint32_t)i}; ext_thiscall(c, FX("?AddElement@UIListbox@@AAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@H@Z"), lb, 2, a); }
    } else {
        int tag = (int)ext_thiscall(c, FX("?GetSelectedTag@UIListbox@@QAEHXZ"), lb, 0, 0);
        if (tag >= 0 && tag < 5) sell_option = tag;
        ui_text(c, "text_auto_sell", "store", sell_options[sell_option]);
    }
    uint32_t v = !!show; ext_thiscall(c, rt_r32(G_MEM, rt_r32(G_MEM, lb) + 0x48), lb, 1, &v);
}
/* ---- set items: wearing several pieces of a set gives bonuses. Each set item names its set (set_compare_name) and
 * its modifier block in components/set_items/set_items.gas ([<modifier_file>] { [modifier*] { set_item_requirement;
 * [enchantments] {...} } }); a block applies once that many pieces of the set are equipped, and its formulas use
 * #itemsequipped. The blocks become enchantment storages through the content database, as a magic component's own
 * [enchantments] do, and are applied to the wielder with the wielder as their source, so all of them can be taken off
 * again (GoDb removal by source) and re-applied whenever a set item changes hands. #itemsequipped is supplied to the
 * engine's formula evaluator (0x60e5fa) while they are applied. ---- */
static int set_count_now = -1;
uint32_t set_pending[8];                   /* wielders whose set bonuses are recounted on the next frame */
static void set_items_pending(Ctx *c)
{
    static int busy; if (busy || !set_pending[0]) return;
    busy = 1; uint32_t w[8]; memcpy(w, set_pending, sizeof w); memset(set_pending, 0, sizeof set_pending);
    for (int i = 0; i < 8 && w[i]; i++) set_items_update(c, w[i]);
    busy = 0;
}
#define CDB_ENCHANTMENTS     0x5254e4u   /* ContentDb: enchantment template for a fuel block (holder& out, FuelHandle, int) */
#define ENCH_HOLDER_FREE     0x5275c2u
#define ENCH_STORAGE_NEW     0x5a2c30u   /* EnchantmentStorage::EnchantmentStorage(template) (0x14 bytes) */
#define ENCH_APPLY           0x5a31a5u   /* EnchantmentStorage: apply (Goid target, Goid caster, Goid source, bool) */
#define GODB_REMOVE_ENCH     0x544d0du   /* GoDb: remove by source (Goid target, Goid source, bool now) */
static struct SetMod { char file[64]; int n; int req[8]; uint32_t storage[8]; } set_mods[256];
static int n_set_mods;
static struct SetMod *set_modifiers(Ctx *c, const char *file)
{
    for (int i = 0; i < n_set_mods; i++) if (!strcasecmp(set_mods[i].file, file)) return &set_mods[i];
    if (n_set_mods >= 256) return 0;
    struct SetMod *m = &set_mods[n_set_mods++]; memset(m, 0, sizeof *m); snprintf(m->file, sizeof m->file, "%s", file);
    char addr[160]; snprintf(addr, sizeof addr, "world:contentdb:components:set_items:%s", file);
    uint32_t esp = c->esp, h = scratch(c, 16), vec = scratch(c, 16), cdb = w32_callback(c, FX("?FUBI_GetClassSingleton@ContentDb@@CAPAV1@XZ"), 0, 0);
    memset(GP(vec), 0, 16);
    uint32_t a = sstr(c, addr); ext_thiscall(c, FUEL_HANDLE, h, 1, &a);
    uint32_t la[2] = {vec, 1}; ext_thiscall(c, FUEL_CHILDREN, h, 2, la);
    uint32_t key_req = sstr(c, "set_item_requirement"), key_ench = sstr(c, "enchantments");
    for (uint32_t e = rt_r32(G_MEM, vec + 4), end = rt_r32(G_MEM, vec + 8); e && e < end && m->n < 8; e += 8) {
        uint32_t lesp = c->esp, rq = scratch(c, 4), ench = scratch(c, 16), copy = scratch(c, 16), holder = scratch(c, 16);
        rt_w32(G_MEM, rq, 0); uint32_t g[3] = {key_req, rq, 1}; ext_thiscall(c, FUEL_GET_INT, e, 3, g);
        uint32_t ch[2] = {ench, key_ench}; ext_thiscall(c, FUEL_CHILD, e, 2, ch);
        ext_thiscall(c, FUEL_COPY, copy, 1, &ench);                       /* passed by value: the callee owns the copy */
        rt_w32(G_MEM, holder, 0);
        uint32_t ca[4] = {holder, rt_r32(G_MEM, copy), rt_r32(G_MEM, copy + 4), 0}; ext_thiscall(c, CDB_ENCHANTMENTS, cdb, 4, ca);
        uint32_t tmpl = rt_r32(G_MEM, holder), st = 0;
        if (tmpl) { uint32_t sz = 0x14; st = w32_callback(c, 0x403b80u, 1, &sz); if (st) ext_thiscall(c, ENCH_STORAGE_NEW, st, 1, &tmpl); }
        ext_thiscall(c, ENCH_HOLDER_FREE, holder, 0, 0);
        ext_thiscall(c, FUEL_FREE, ench, 0, 0);
        if (st) { m->req[m->n] = (int)rt_r32(G_MEM, rq); m->storage[m->n] = st; m->n++; }
        scratch_end(c, lesp);
    }
    ext_thiscall(c, FUEL_CHILDREN_FREE, vec, 0, 0); ext_thiscall(c, FUEL_FREE, h, 0, 0);
    scratch_end(c, esp);
    if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: set modifiers %s: %d blocks\n", file, m->n);
    return m;
}
/* ---- the expansion's own alterations (eAlteration values past the base engine's table): spell cost and spell damage
 * (percent), ranged range (metres), special defense, render scale, combat magic to nature magic. The engine loads and
 * keeps them (its apply switch ignores unknown values); their effects are added where they act: the mana cost of a
 * spell, the damage range of a spell, a weapon's attack range. A character's amount is the sum over the enchantments of
 * its equipped items (the engine's per-object sum) plus its set bonuses (evaluated here). ---- */
static const char *const loa_alter_names[] = {"ALTER_SPECIAL_DEFENSE", "ALTER_SPELL_COST", "ALTER_SPELL_DAMAGE", "ALTER_RANGED_RANGE",
                                              "ALTER_RENDER_SCALE", "ALTER_COMBAT_MAGIC_TO_NATURE_MAGIC"};
enum { LA_SPECIAL_DEFENSE, LA_SPELL_COST, LA_SPELL_DAMAGE, LA_RANGED_RANGE, LA_RENDER_SCALE, LA_COMBAT_TO_NATURE, LA_COUNT };
static uint32_t loa_alter_base(void) { static uint32_t b; if (!b) b = rt_r32(G_MEM, 0x7a3bd0u + 8); return b; }   /* the table's end */
static uint32_t loa_alter_str[LA_COUNT];
static int skills_reversed;
/* enchantments applied to an object (by spells): GoDb keeps a map (+0x64) from the target (Go*) to its enchantment
 * storage, a vector (+4/+8) of enchantments: alteration at +0, applied value at +0x68 (multiplied values combine) */
static float applied_alteration(uint32_t go, uint32_t alteration, int multiply)
{
    uint32_t godb = rt_r32(G_MEM, 0x7a05c8u); static uint32_t node[8192]; float v = multiply ? 1 : 0; int found = 0;
    int n = godb ? map_nodes(godb + 0x64, node, 8192) : 0;
    for (int i = 0; i < n; i++) {
        if (rt_r32(G_MEM, node[i] + 0xc) != go) continue;
        uint32_t st = rt_r32(G_MEM, node[i] + 0x10); if (!st) break;
        for (uint32_t e = rt_r32(G_MEM, st + 4), end = rt_r32(G_MEM, st + 8); e && e < end; e += 4) {
            uint32_t en = rt_r32(G_MEM, e); if (!en || rt_r32(G_MEM, en) != alteration) continue;
            float x = rt_rf32(G_MEM, en + 0x68); found = 1; if (multiply) v *= x; else v += x;
        }
        break;
    }
    return found ? v : 0;
}
typedef struct { int which; float v; char group[48]; char skrit[200]; } LoaBonus;   /* skrit: special defense's */      /* one enchantment of the expansion's kinds */
static float eval_formula(Ctx *c, const char *f, uint32_t goid)          /* the engine's evaluator (variables of goid) */
{
    uint32_t esp = c->esp, out = scratch(c, 4); rt_wf32(G_MEM, out, 0);
    uint32_t a[6] = {sstr(c, f), 0, out, goid, goid, goid}; w32_callback(c, 0x60e5fau, 6, a);
    float v = rt_rf32(G_MEM, out); scratch_end(c, esp); return v;
}
static int loa_alter_index(const char *name) { for (int k = 0; k < LA_COUNT; k++) if (!strcasecmp(name, loa_alter_names[k])) return k; return -1; }
/* set bonuses of these kinds, per wielder (filled by the set recount) */
static struct { uint32_t go; int n; LoaBonus b[16]; } set_bonus[32];
static void set_alteration_sums(Ctx *c, uint32_t wielder, char group[][64], char file[][64], int n)
{
    int slot = -1; for (int i = 0; i < 32; i++) if (set_bonus[i].go == wielder || (slot < 0 && !set_bonus[i].go)) { if (set_bonus[i].go == wielder) { slot = i; break; } slot = i; }
    if (slot < 0) slot = 0;
    set_bonus[slot].go = wielder; set_bonus[slot].n = 0; uint32_t wg = GO_GOID(wielder);
    for (int i = 0; i < n; i++) {
        int count = 0; for (int j = 0; j < n; j++) count += !strcasecmp(group[i], group[j]);
        GasBlock *b = layer_gas("world/contentdb/components/set_items/set_items.gas", file[i]);
        for (int m = 0; b && m < b->nchild; m++) {
            GasBlock *mod = b->child[m], *en = gas_child(mod, "enchantments");
            if (count < atoi(gas_get(mod, "set_item_requirement", "0")) || !en) continue;
            for (int e = 0; e < en->nchild && set_bonus[slot].n < 16; e++) {
                int k = loa_alter_index(gas_get(en->child[e], "alteration", "")); if (k < 0) continue;
                const char *val = gas_get(en->child[e], "value", "0"); char f[512]; size_t o = 0;
                for (const char *q = val; *q && o < 480; ) { if (!strncasecmp(q, "#itemsequipped", 14)) { o += (size_t)snprintf(f + o, 16, "%d", count); q += 14; } else f[o++] = *q++; }
                f[o] = 0;
                LoaBonus *lb = &set_bonus[slot].b[set_bonus[slot].n++];
                lb->which = k; lb->v = eval_formula(c, f, wg); snprintf(lb->group, sizeof lb->group, "%s", gas_get(en->child[e], "imbued_spell_group", ""));
                snprintf(lb->skrit, sizeof lb->skrit, "%s", gas_get(en->child[e], "special_defense_skrit", ""));
                char *qq = lb->group; if (*qq == '"') { memmove(qq, qq + 1, strlen(qq)); char *z = strchr(qq, '"'); if (z) *z = 0; }
            }
        }
        gas_free(b);
    }
}
/* an item's enchantments of these kinds: its template's [magic][enchantments] (through the engine's fuel) and its
 * random prefix and suffix (pcontent.gas [modifiers]) */
typedef struct { int which; char value[160]; char group[48]; char skrit[200]; } LoaEnchDef;
static int fuel_string(Ctx *c, uint32_t h, const char *key, char *out, size_t cap)
{
    uint32_t esp = c->esp, g = scratch(c, 16); ext_thiscall(c, GPSTR_CTOR, g, 0, 0);
    uint32_t a[3] = {sstr(c, key), g, 1}; int ok = (int)(ext_thiscall(c, 0x444228u, h, 3, a) & 0xff);
    snprintf(out, cap, "%s", ok ? gpstr_text(g) : ""); ext_thiscall(c, 0x48899au, g, 0, 0); scratch_end(c, esp);
    char *q = out; if (*q == '"') { memmove(q, q + 1, strlen(q)); char *z = strchr(q, '"'); if (z) *z = 0; }
    return ok && *out;
}
static GasBlock *pcontent_modifiers(void)
{
    static GasBlock *g; static int tried; if (!tried) { tried = 1; g = layer_gas("world/contentdb/pcontent.gas", "modifiers"); }
    return g;
}
static int item_enchantments(Ctx *c, uint32_t item, LoaEnchDef *out, int max)
{
    static struct { uint32_t item; char key[160]; int n; LoaEnchDef d[8]; } cache[128]; static int next;
    uint32_t mg = go_comp(c, item, "?GetMagic@Go@@QAEPAVGoMagic@@XZ"); if (!mg) return 0;
    char key[160]; snprintf(key, sizeof key, "%s|%s|%s", go_template(c, item),
        gpstr_text(ext_thiscall(c, FX("?GetPrefixModifierName@GoMagic@@QBEABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@XZ"), mg, 0, 0)),
        gpstr_text(ext_thiscall(c, FX("?GetSuffixModifierName@GoMagic@@QBEABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@XZ"), mg, 0, 0)));
    for (int i = 0; i < 128; i++) if (cache[i].item == item && !strcmp(cache[i].key, key)) { int n = cache[i].n < max ? cache[i].n : max; memcpy(out, cache[i].d, sizeof *out * (size_t)n); return n; }
    int n = 0;
    uint32_t data = rt_r32(G_MEM, mg + 8);                                  /* the template's [magic] */
    if (data) {
        uint32_t esp = c->esp, h = scratch(c, 16), vec = scratch(c, 16); memset(GP(vec), 0, 16);
        uint32_t ga[2] = {h, sstr(c, "enchantments")}; ext_thiscall(c, 0x53314bu, data, 2, ga);
        if (rt_r32(G_MEM, h) || rt_r32(G_MEM, h + 4)) {
            uint32_t la[2] = {vec, 1}; ext_thiscall(c, FUEL_CHILDREN, h, 2, la);
            for (uint32_t e = rt_r32(G_MEM, vec + 4), end = rt_r32(G_MEM, vec + 8); e && e < end && n < max && n < 8; e += 8) {
                char alt[64]; if (!fuel_string(c, e, "alteration", alt, sizeof alt)) continue;
                int k = loa_alter_index(alt); if (k < 0) continue;
                out[n].which = k; fuel_string(c, e, "value", out[n].value, sizeof out[n].value);
                fuel_string(c, e, "imbued_spell_group", out[n].group, sizeof out[n].group);
                if (k == LA_SPECIAL_DEFENSE) fuel_string(c, e, "special_defense_skrit", out[n].skrit, sizeof out[n].skrit); else out[n].skrit[0] = 0;
                n++;
            }
            ext_thiscall(c, FUEL_CHILDREN_FREE, vec, 0, 0);
        }
        ext_thiscall(c, FUEL_FREE, h, 0, 0); scratch_end(c, esp);
    }
    GasBlock *pc = pcontent_modifiers(); char names[160]; snprintf(names, sizeof names, "%s", key);
    char *bar = strchr(names, '|'); char *pre = bar ? bar + 1 : 0, *suf = pre ? strchr(pre, '|') : 0; if (suf) *suf++ = 0;
    const char *mods[2] = {pre, suf};
    for (int m = 0; m < 2 && pc; m++) {
        GasBlock *b = mods[m] && *mods[m] ? gas_child(pc, mods[m]) : 0;
        for (int e = 0; b && e < b->nchild && n < max && n < 8; e++) {
            int k = loa_alter_index(gas_get(b->child[e], "alteration", "")); if (k < 0) continue;
            out[n].which = k; snprintf(out[n].value, sizeof out[n].value, "%s", gas_get(b->child[e], "value", "0"));
            snprintf(out[n].group, sizeof out[n].group, "%s", gas_get(b->child[e], "imbued_spell_group", ""));
            snprintf(out[n].skrit, sizeof out[n].skrit, "%s", gas_get(b->child[e], "special_defense_skrit", "")); n++;
        }
    }
    int slot = next; next = (next + 1) % 128;
    cache[slot].item = item; snprintf(cache[slot].key, sizeof cache[slot].key, "%s", key); cache[slot].n = n; memcpy(cache[slot].d, out, sizeof *out * (size_t)n);
    return n;
}
static int character_bonuses(Ctx *c, uint32_t go, LoaBonus *out, int max)   /* sets + equipped items (cached 0.5 s) */
{
    static struct { uint32_t go; double at; int n; LoaBonus b[32]; } cache[32]; static int next;
    double now = (double)clock() / CLOCKS_PER_SEC;
    for (int i = 0; i < 32; i++) if (cache[i].go == go && now - cache[i].at < 0.5) { int n = cache[i].n < max ? cache[i].n : max; memcpy(out, cache[i].b, sizeof *out * (size_t)n); return n; }
    int n = 0;
    for (int i = 0; i < 32; i++) if (set_bonus[i].go == go) for (int k = 0; k < set_bonus[i].n && n < 32; k++) out[n++] = set_bonus[i].b[k];
    uint32_t inv = go_comp(c, go, "?GetInventory@Go@@QAEPAVGoInventory@@XZ");
    if (inv) {
        static uint32_t all[256]; int na = item_list_at(c, inv, all, 256, "il_all");
        for (int q = 0; q < na && n < 32; q++) {
            uint32_t it = all[q];
            if (!(ext_thiscall(c, FX("?IsEquipped@GoInventory@@QBE_NPBVGo@@@Z"), inv, 1, &it) & 0xff)) continue;
            LoaEnchDef d[8]; int nd = item_enchantments(c, it, d, 8);
            for (int k = 0; k < nd && n < 32; k++) {
                out[n].which = d[k].which; out[n].v = eval_formula(c, d[k].value, GO_GOID(go));
                snprintf(out[n].group, sizeof out[n].group, "%s", d[k].group); snprintf(out[n].skrit, sizeof out[n].skrit, "%s", d[k].skrit); n++;
            }
        }
    }
    int slot = -1; for (int i = 0; i < 32; i++) if (cache[i].go == go) slot = i;
    if (slot < 0) { slot = next; next = (next + 1) % 32; }
    cache[slot].go = go; cache[slot].at = now; cache[slot].n = n < 32 ? n : 32; memcpy(cache[slot].b, out, sizeof *out * (size_t)cache[slot].n);
    return n;
}
/* special defense (world/global/skrits/special_defense.skrit, done here): when the wearer is hurt by an enemy, a chance
 * of value% to run an effect at the attacker, from a helper object (dsx_special_defense_object) whose attack carries
 * the damage; the skrit's properties come in its query string. */
static const char *skrit_param(const char *skrit, const char *name, char *out, size_t cap, const char *dflt)
{
    snprintf(out, cap, "%s", dflt); const char *q = strchr(skrit, '?'); size_t nl = strlen(name);
    while (q) {
        q++; if (!strncasecmp(q, name, nl) && q[nl] == '=') {
            const char *v = q + nl + 1, *e = strchr(v, '&'); size_t l = e ? (size_t)(e - v) : strlen(v);
            if (l && *v == '"') { v++; l -= 1; if (l && v[l - 1] == '"') l--; }
            snprintf(out, cap, "%.*s", (int)l, v); return out;
        }
        q = strchr(q, '&');
    }
    return out;
}
static void special_defense(Ctx *c, uint32_t victim, uint32_t attacker)
{
    LoaBonus b[32]; int n = character_bonuses(c, victim, b, 32);
    static struct { uint32_t go; char skrit[200]; uint32_t helper; double last; } h[64]; static int next;
    uint32_t wt = w32_callback(c, FX("?FUBI_GetClassSingleton@WorldTime@@CAPAV1@XZ"), 0, 0);
    double now = wt ? ext_thiscall_f(c, FX("?GetTime@WorldTime@@QBENXZ"), wt, 0, 0) : 0;
    for (int i = 0; i < n; i++) {
        if (b[i].which != LA_SPECIAL_DEFENSE || !*b[i].skrit || b[i].v <= 0) continue;
        int slot = -1; for (int k = 0; k < 64; k++) if (h[k].go == victim && !strcmp(h[k].skrit, b[i].skrit)) { slot = k; break; }
        char p[64];
        double reset = atof(skrit_param(b[i].skrit, "reset_time", p, sizeof p, "2.5"));
        if (slot >= 0 && h[slot].last + reset > now) continue;
        if ((float)(rand() % 10000) / 100.0f >= b[i].v) continue;
        if (slot < 0 || !goid_go(c, h[slot].helper)) {               /* the helper carries the damage */
            if (slot < 0) { slot = next; next = (next + 1) % 64; h[slot].go = victim; snprintf(h[slot].skrit, sizeof h[slot].skrit, "%s", b[i].skrit); }
            uint32_t esp = c->esp, a[2] = {GO_GOID(victim), sstr(c, "dsx_special_defense_object")};
            uint32_t req = w32_callback(c, FX("?MakeGoCloneReq@@YAAAUGoCloneReq@@PBUGoid_@@PBD@Z"), 2, a);
            ext_thiscall(c, FX("?SetOmni@GoCloneReq@@QAEX_N@Z"), req, 1, (uint32_t[]){1});
            uint32_t godb = w32_callback(c, FX("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"), 0, 0);
            h[slot].helper = ext_thiscall(c, FX("?SCloneGo@GoDb@@QAEPBUGoid_@@ABUGoCloneReq@@@Z"), godb, 1, &req);
            scratch_end(c, esp);
            uint32_t hg = goid_go(c, h[slot].helper), atk = hg ? go_comp(c, hg, "?GetAttack@Go@@QAEPAVGoAttack@@XZ") : 0;
            if (atk) {
                uint32_t mn = fbits((float)atof(skrit_param(b[i].skrit, "damage_min", p, sizeof p, "2"))); ext_thiscall(c, FX("?SetDamageMinNatural@GoAttack@@QAEXM@Z"), atk, 1, &mn);
                uint32_t mx = fbits((float)atof(skrit_param(b[i].skrit, "damage_max", p, sizeof p, "10"))); ext_thiscall(c, FX("?SetDamageMaxNatural@GoAttack@@QAEXM@Z"), atk, 1, &mx);
            }
            float radius = (float)atof(skrit_param(b[i].skrit, "area_damage_radius", p, sizeof p, "0"));
            static uint32_t we_activate; if (!we_activate) fubi_enum(c, "eWorldEvent", "we_req_activate", &we_activate);
            if (radius > 0 && h[slot].helper) { uint32_t m[4] = {we_activate, GO_GOID(victim), h[slot].helper, (uint32_t)(radius * 1000 + 0.5f)}; w32_callback(c, FX("?SendWorldMessage@@YAXW4eWorldEvent@@PBUGoid_@@1K@Z"), 4, m); }
        }
        if (!h[slot].helper) continue;
        h[slot].last = now;
        char script[64], params[96] = "", lt[16]; skrit_param(b[i].skrit, "effect_script", script, sizeof script, "fireshot");
        if (!strcasecmp(skrit_param(b[i].skrit, "is_lightning", lt, sizeof lt, "false"), "true"))
            snprintf(params, sizeof params, "[damage(%g,%g,0)][dur(%g)]", atof(skrit_param(b[i].skrit, "damage_min", p, sizeof p, "2")), atof(skrit_param(b[i].skrit, "damage_max", lt, sizeof lt, "10")), 0.2);
        static uint32_t we_unknown_init, we_unknown; if (!we_unknown_init) { we_unknown_init = 1; fubi_enum(c, "eWorldEvent", "we_unknown", &we_unknown); }
        uint32_t fx = w32_callback(c, FX("?FUBI_GetClassSingleton@WorldFx@@KAPAV1@XZ"), 0, 0), esp = c->esp;
        uint32_t ra[6] = {sstr(c, script), GO_GOID(attacker), GO_GOID(victim), sstr(c, params), h[slot].helper, we_unknown};
        if (fx) ext_thiscall(c, FX("?SRunScript@WorldFx@@QAEPBUSFxSID_@@PBDPBUGoid_@@101W4eWorldEvent@@@Z"), fx, 6, ra);
        scratch_end(c, esp);
        if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: special defense of %08x: %s at %08x\n", victim, script, attacker);
    }
}
static int spell_in_group(const char *spell, const char *group)        /* world/global/monster_types.gas [group*] */
{
    if (!*group) return 1;
    static GasBlock *mt; static int tried; if (!tried) { tried = 1; mt = layer_gas("world/global/monster_types.gas", "monster_types"); }
    for (int i = 0; mt && i < mt->nchild; i++) {
        GasBlock *g = mt->child[i]; const char *nm = gas_get(g, "name", ""); char n2[64]; snprintf(n2, sizeof n2, "%s", nm);
        if (*n2 == '"') { memmove(n2, n2 + 1, strlen(n2)); char *z = strchr(n2, '"'); if (z) *z = 0; }
        if (strcasecmp(n2, group)) continue;
        GasBlock *t = gas_child(g, "templates");
        for (int k = 0; t && k < t->nkey; k++) if (!strcasecmp(t->val[k], spell)) return 1;
        return 0;
    }
    return 0;
}
/* the factor a character's bonuses give a spell's cost or damage: values from 1 up are percentages (5 = 5%), smaller
 * ones factors (the Book of Trickery's 0.7) */
static float spell_factor(Ctx *c, uint32_t caster, int which, const char *spell)
{
    LoaBonus b[32]; int n = character_bonuses(c, caster, b, 32); float f = 1;
    for (int i = 0; i < n; i++) {
        if (b[i].which != which || !spell_in_group(spell, b[i].group) || b[i].v <= 0) continue;
        if (b[i].v < 1) f *= which == LA_SPELL_COST ? b[i].v : 1 / b[i].v;
        else f *= which == LA_SPELL_COST ? (b[i].v >= 100 ? 0 : 1 - b[i].v / 100) : 1 + b[i].v / 100;
    }
    return f;
}
static void set_items_update(Ctx *c, uint32_t wielder)
{
    uint32_t inv = wielder ? go_comp(c, wielder, "?GetInventory@Go@@QAEPAVGoInventory@@XZ") : 0, wg = wielder ? GO_GOID(wielder) : 0;
    if (!inv || !wg) return;
    uint32_t godb = w32_callback(c, FX("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"), 0, 0);
    uint32_t r[3] = {wg, wg, 1}; ext_thiscall(c, GODB_REMOVE_ENCH, godb, 3, r);   /* the previous set bonuses */
    static uint32_t all[256]; int na = item_list_at(c, inv, all, 256, "il_all");
    uint32_t items[32]; char group[32][64], file[32][64]; int n = 0;
    for (int q = 0; q < na && n < 32; q++) {
        uint32_t it = all[q];
        if (!(ext_thiscall(c, FX("?IsEquipped@GoInventory@@QBE_NPBVGo@@@Z"), inv, 1, &it) & 0xff)) continue;
        uint32_t as = GO_ASPECT(it); if (!as) continue;
        snprintf(group[n], 64, "%s", interned_str(side_get(as, S_SET_GROUP, 0)));
        snprintf(file[n], 64, "%s", interned_str(side_get(as, S_SET_FILE, 0)));
        if (*group[n] && *file[n]) items[n++] = it;
    }
    for (int i = 0; i < n; i++) {
        int count = 0; for (int j = 0; j < n; j++) count += !strcasecmp(group[i], group[j]);
        struct SetMod *m = set_modifiers(c, file[i]); if (!m) continue;
        for (int k = 0; k < m->n; k++) {
            if (count < m->req[k]) continue;
            set_count_now = count;
            uint32_t a[4] = {wg, wg, wg, 1}; ext_thiscall(c, ENCH_APPLY, m->storage[k], 4, a);
            set_count_now = -1;
        }
        if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: %08x wears %d of set %s (%s)\n", wielder, count, group[i], file[i]);
    }
    set_alteration_sums(c, wielder, group, file, n);
    modifiers_dirty(c, wielder);
}
/* ---- backpacks: an item with its own inventory (DSX_base_backpack, [inventory] is_backpack), opened with a right
 * click into the expansion's dsx_backpack_ui. As for a spellbook, the engine makes the item's inventory grid
 * (0x5df7a0, laid out after the interface's gridbox_8x4) and the inventory manager fills it (0x5003f8); items are then
 * dragged in and out like any inventory grid. ---- */
static uint32_t open_backpack, saved_container[2]; static int spell_was_visible;
#define INV_MANAGER rt_r32(G_MEM, 0x7a0944u)      /* UIInventoryManager: +8 / +0xc the Goids of an opened container's opener and
                                                   * container, by which its grid finds what it shows */
static int iface_visible(Ctx *c, const char *name)
{
    uint32_t n = gpstr(c, name); return UISHELL && (ext_thiscall(c, FX("?IsInterfaceVisible@UIShell@@QAE_NABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@@Z"), UISHELL, 1, &n) & 0xff);
}
static void iface_show(Ctx *c, const char *name, int show)
{
    uint32_t n = gpstr(c, name);
    ext_thiscall(c, show ? FX("?ShowInterface@UIShell@@QAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@@Z")
                         : FX("?HideInterface@UIShell@@QAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@@Z"), UISHELL, 1, &n);
}
static uint32_t backpack_grid(Ctx *c, uint32_t bp)
{
    uint32_t inv = go_comp(c, bp, "?GetInventory@Go@@QAEPAVGoInventory@@XZ"); if (!inv) return 0;
    if (!rt_r32(G_MEM, inv + 0x94)) {
        uint32_t a[2] = {bp, 0}, g = w32_callback(c, 0x5df7a0u, 2, a); rt_w32(G_MEM, inv + 0x94, g);
        /* as the engine does for a party member's new grid (0x56f3e6): the inventory's pending item placements
         * (+0x24, 0x28-byte records with a rectangle first) move into it, offset by the grid's origin */
        uint32_t b = rt_r32(G_MEM, inv + 0x28), e = rt_r32(G_MEM, inv + 0x2c); int n = 0;
        for (uint32_t r = b; g && b && r + 0x28 <= e; r += 0x28, n++) {
            uint32_t ox = rt_r32(G_MEM, g + 0x60), oy = rt_r32(G_MEM, g + 0x64);
            rt_w32(G_MEM, r, rt_r32(G_MEM, r) + ox); rt_w32(G_MEM, r + 8, rt_r32(G_MEM, r + 8) + ox);
            rt_w32(G_MEM, r + 4, rt_r32(G_MEM, r + 4) + oy); rt_w32(G_MEM, r + 0xc, rt_r32(G_MEM, r + 0xc) + oy);
            uint32_t rec[10]; for (int k = 0; k < 10; k++) rec[k] = rt_r32(G_MEM, r + 4 * (uint32_t)k);
            ext_thiscall(c, 0x705045u, g, 10, rec);
        }
        if (g && b) { uint32_t er[2] = {b, e}; ext_thiscall(c, 0x572999u, inv + 0x24, 2, er); }   /* the list is emptied */
        /* items without a placement: put where there is room, as an item entering a party member's inventory is */
        uint32_t it[64]; int ni = g ? item_list_at(c, inv, it, 64, "il_all") : 0, placed = 0;
        for (int i = 0; !n && i < ni; i++) {
            uint32_t esp = c->esp, name = scratch(c, 16); ext_thiscall(c, GPSTR_CTOR, name, 0, 0);
            uint32_t na[2] = {name, it[i]}; w32_callback(c, 0x56f625u, 2, na);
            uint32_t pa[4] = {rt_r32(G_MEM, name) ? rt_r32(G_MEM, name) : 0x721414u, 1, GO_GOID(it[i]), rt_r32(G_MEM, 0x72346cu)};
            placed += (int)(ext_thiscall(c, 0x705080u, g, 4, pa) & 0xff);
            ext_thiscall(c, 0x48899au, name, 0, 0); scratch_end(c, esp);
        }
        if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: backpack grid %08x made: %d placements, %d of %d items placed\n", g, n, placed, ni);
    }
    return rt_r32(G_MEM, inv + 0x94);
}
static void backpack_close(Ctx *c)
{
    uint32_t bp = open_backpack ? open_backpack : 0; open_backpack = 0;
    if (bp) { uint32_t g = backpack_grid(c, bp), off = 0; if (g) ext_thiscall(c, rt_r32(G_MEM, rt_r32(G_MEM, g) + 0x48), g, 1, &off); }
    uint32_t n = gpstr(c, "dsx_backpack_ui");
    ext_thiscall(c, FX("?MarkInterfaceForDeactivation@UIShell@@QAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@@Z"), UISHELL, 1, &n);
    if (bp && INV_MANAGER) { rt_w32(G_MEM, INV_MANAGER + 8, saved_container[0]); rt_w32(G_MEM, INV_MANAGER + 0xc, saved_container[1]); }
    if (spell_was_visible) iface_show(c, "spell", 1);                     /* the spellbook panel it stood in for */
    spell_was_visible = 0;
}
static void backpack_open(Ctx *c, uint32_t bp)
{
    if (open_backpack && open_backpack != bp) backpack_close(c);
    if (!open_backpack) { spell_was_visible = iface_visible(c, "spell"); if (spell_was_visible) iface_show(c, "spell", 0); }   /* same place */
    uint32_t a[2] = {gpstr(c, "ui:interfaces:backend:dsx_backpack_ui"), 1};
    ext_thiscall(c, FX("?ActivateInterface@UIShell@@QAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@_N@Z"), UISHELL, 2, a);
    uint32_t g = backpack_grid(c, bp); if (!g) { fprintf(stderr, "loa: backpack %08x has no grid\n", bp); return; }
    uint32_t on = 1; ext_thiscall(c, rt_r32(G_MEM, rt_r32(G_MEM, g) + 0x48), g, 1, &on);
    uint32_t mgr = INV_MANAGER, holder = ext_thiscall(c, FX("?GetParent@Go@@QBEPAV1@XZ"), bp, 0, 0);
    if (mgr && !open_backpack) { saved_container[0] = rt_r32(G_MEM, mgr + 8); saved_container[1] = rt_r32(G_MEM, mgr + 0xc); }
    if (mgr && holder) { rt_w32(G_MEM, mgr + 8, GO_GOID(holder)); rt_w32(G_MEM, mgr + 0xc, GO_GOID(bp)); }
    ext_thiscall(c, 0x5003f8u, mgr, 1, &g);                                 /* fill it */
    open_backpack = bp;
    if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: backpack %08x open (grid %08x)\n", bp, g);
}
static int is_backpack(Ctx *c, uint32_t go)       /* an item with its own inventory that is not a spellbook */
{
    return go && go_comp(c, go, "?GetInventory@Go@@QAEPAVGoInventory@@XZ") && !(ext_thiscall(c, FX("?IsSpellBook@Go@@QBE_NXZ"), go, 0, 0) & 0xff) &&
           !(ext_thiscall(c, FX("?HasActor@Go@@QBE_NXZ"), go, 0, 0) & 0xff);
}
static int override_impl(Ctx *c, uint32_t addr);
/* an override either performs the whole call or returns 0 to let the original run; calls made while deciding (into the
 * game) clobber the registers the original expects at its entry, so they are put back */
int loa_override(Ctx *c, uint32_t addr)
{
    uint32_t eax = c->eax, ecx = c->ecx, edx = c->edx, ebx = c->ebx, esi = c->esi, edi = c->edi, ebp = c->ebp;
    if (override_impl(c, addr)) return 1;
    c->eax = eax; c->ecx = ecx; c->edx = edx; c->ebx = ebx; c->esi = esi; c->edi = edi; c->ebp = ebp;
    return 0;
}
static int override_impl(Ctx *c, uint32_t addr)
{
    switch (addr) {
    case 0x5abf1e: {                                  /* Rules::ChangeLife(Goid, float delta, DWORD): damage transference */
        static int inside; if (inside || bitsf(ARG(1)) >= 0) return 0;
        uint32_t aspect = GO_ASPECT(goid_go(c, ARG(0))), taker = aspect ? side_get(aspect, S_DAMAGE_TAKER, 0) : 0;
        if (!taker || !goid_go(c, taker)) return 0;
        inside = 1; uint32_t a[3] = {taker, ARG(1), ARG(2)}; ext_thiscall(c, addr, c->ecx, 3, a); inside = 0;
        c->esp += 4 + 12; return 1;
    }
    case 0x5d281f: {                                  /* Job* GoMind::SDoJob(const JobReq&): frozen minds take no movement jobs */
        uint32_t jat = rt_r32(G_MEM, ARG(0));         /* JobReq::m_Jat */
        static uint32_t jat_get, jat_talk; if (!jat_get) { fubi_enum(c, "eJobAbstractType", "jat_get", &jat_get); fubi_enum(c, "eJobAbstractType", "jat_talk", &jat_talk); }
        if ((jat == jat_get || jat == jat_talk) && is_transformed(c, COMP_GO(c->ecx))) { c->eax = 0; c->esp += 8; return 1; }   /* a creature can neither pick up nor talk */
        if (side_get(c->ecx, S_ALLOW_MOVE, 1)) return 0;
        if (jat != 25 && jat != 19 && jat != 26 && jat != 18 && jat != JAT_APPROACH) return 0;   /* move, follow, patrol, flee, approach */
        c->eax = 0; c->esp += 8; return 1;
    }
    case 0x4f0b34: {                                  /* the in-game interface's commands (UI "notify" messages) */
        uint32_t p = rt_r32(G_MEM, ARG(0)); const char *m = p ? GS(p) : "";
        if (!strcmp(m, "redistribute_potions")) redistribute_potions(c, 0);
        else if (!strcmp(m, "activate_world_map")) world_map_open(c);
        else if (!strcmp(m, "exit_world_map")) world_map_close(c);
        else if (!strcmp(m, "unsummon_creatures")) end_party_spells(c, 0);
        else if (!strcmp(m, "auto_sell_activate")) auto_sell(c);
        else if (!strcmp(m, "backpack_close")) backpack_close(c);
        else if (!strcmp(m, "arrange_backpack_inventory")) {       /* as arrange_inventory does for a party member's grid */
            uint32_t g = open_backpack ? backpack_grid(c, open_backpack) : 0;
            if (g) { ext_thiscall(c, 0x7045a5u, g, 0, 0); ext_thiscall(c, 0x5003f8u, INV_MANAGER, 1, &g); }
        }
        else if (!strcmp(m, "auto_sell_list_options")) sell_list(c, 1);
        else if (!strcmp(m, "auto_sell_hide_options")) sell_list(c, 0);
        else if (!strcmp(m, "eg_close")) {            /* closing the end-of-game dialog: ours, then the base game's own handling */
            uint32_t n = gpstr(c, "dsx_end_game");
            ext_thiscall(c, FX("?MarkInterfaceForDeactivation@UIShell@@QAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@@Z"), UISHELL, 1, &n);
            return 0;
        }
        else if (!strcmp(m, "untransform_characters")) end_party_spells(c, 1);
        else return 0;                                /* the base engine's own commands */
        c->esp += 4 + 8; return 1;
    }
    case 0x4e72f3: {                                  /* UIGame: publish the in-game key commands */
        static int inside; if (inside) return 0;
        inside = 1; ext_thiscall(c, addr, c->ecx, 0, 0); publish_keys(c, c->ecx); inside = 0;
        c->esp += 4; return 1;
    }
    case 0x533eb3: {                                  /* GoAspect::Xfer (saving, cloning): a transformed character as itself */
        static int inside; uint32_t a = c->ecx, go = COMP_GO(a);
        if (inside || !is_transformed(c, go)) return 0;
        uint32_t cur = rt_r32(G_MEM, a + 0x34), ptr = rt_r32(G_MEM, a + 0x38), scale = rt_r32(G_MEM, a + 0x18), own = side_get(go, S_OWN_ASPECT, 0);
        rt_w32(G_MEM, a + 0x34, own); rt_w32(G_MEM, a + 0x38, ext_thiscall(c, ASPECT_PTR, ASPECT_OBJECTS, 1, &own));
        rt_w32(G_MEM, a + 0x18, side_get(go, S_OWN_SCALE, scale));
        uint32_t arg = ARG(0); inside = 1; ext_thiscall(c, addr, a, 1, &arg); inside = 0;
        rt_w32(G_MEM, a + 0x34, cur); rt_w32(G_MEM, a + 0x38, ptr); rt_w32(G_MEM, a + 0x18, scale);
        c->esp += 8; return 1;
    }
    case 0x4997d7: {                                  /* the campaign is won: the expansion's own end-of-game dialog */
        uint32_t a[2] = {gpstr(c, "ui:interfaces:backend:dsx_end_game"), 1};
        ext_thiscall(c, FX("?ActivateInterface@UIShell@@QAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@_N@Z"), UISHELL, 2, a);
        static uint32_t iface, mp, sp; if (!iface) { iface = gstr("dsx_end_game"); mp = gstr("text_box_eg_mp"); sp = gstr("text_box_eg"); }
        for (int k = 0; k < 2; k++) {                 /* as the base game: the "continue or start anew" text */
            uint32_t f[2] = {k ? sp : mp, iface}, w = ext_thiscall(c, UI_FIND_WINDOW, UISHELL, 2, f), v = !k;
            if (w) ext_thiscall(c, rt_r32(G_MEM, rt_r32(G_MEM, w) + 0x48), w, 1, &v);
        }
        c->esp += 4; return 1;
    }
    case 0x4b8f1b: {                                  /* the options screen's commands: the base game's, then the expansion's */
        static int inside; if (inside) return 0;
        uint32_t a[2] = {ARG(0), ARG(1)}, p = rt_r32(G_MEM, ARG(0)); char m[64]; snprintf(m, sizeof m, "%s", p ? GS(p) : "");
        inside = 1; ext_thiscall(c, addr, c->ecx, 2, a); inside = 0;
        options_message(c, m, a[1]);
        c->esp += 4 + 8; return 1;
    }
    case 0x4e21c1: {                                  /* the intro's interface messages (const gpstring&, UIWindow&) */
        uint32_t p = rt_r32(G_MEM, ARG(0));
        if (!intro_message(c, c->ecx, p ? GS(p) : "")) return 0;
        c->esp += 4 + 8; return 1;
    }
    case 0x4e2435: {                                  /* the intro: a beat is over */
        uint32_t t = rt_r32(G_MEM, c->ecx + 0x10);
        if (!t || strcmp(GS(t), "maddoc_beat")) return 0;
        intro_fade(c, "maddoc_fade_out"); intro_step(c, c->ecx, "maddoc_fade_out");
        c->esp += 4; return 1;
    }
    case 0x6fcf19: {                                  /* Messenger::Notify(const gpstring& message, UIWindow*): every UI command */
        extern int w32_import_from_ds1;
        uint32_t p = rt_r32(G_MEM, ARG(0)); const char *m = p ? GS(p) : "";
        if (!strcmp(m, "staging_import_dsx_character")) {   /* "Import DS LOA Character": the base game's import, from the expansion's saves */
            static uint32_t alias; if (!alias) alias = gpstr(c, "staging_import_character");
            w32_import_from_ds1 = 0; rt_w32(G_MEM, c->esp + 4, alias);
        }
        else if (!strcmp(m, "staging_import_character")) w32_import_from_ds1 = 1;   /* "Import DS Character": Dungeon Siege's saves */
        else if (!strcasestr(m, "import")) w32_import_from_ds1 = 0;   /* any other command: the import screen is gone */
        return 0;
    }
    case 0x69c1be: {                                  /* nema::Blender::Update(float dt): a speed modifier scales the step */
        if (set_pending[0]) set_items_pending(c);     /* (also the frame tick for work deferred from scripts) */
        {   /* alter_render_scale (Diminution): the creature drawn smaller while the enchantment lasts (checked 4x a second) */
            uint32_t na = rt_r32(G_MEM, c->ecx), go = na ? goid_go(c, rt_r32(G_MEM, na + 0x10)) : 0;
            uint32_t ms = (uint32_t)(now_s() * 1000), last = go ? side_get(go, S_SHRINK_CHECK, 0) : 0;
            if (go && ms - last > 250) {
                side_set(go, S_SHRINK_CHECK, ms ? ms : 1);
                restore_transformation(c, go);
                float f = applied_alteration(go, loa_alter_base() + LA_RENDER_SCALE, 1);
                uint32_t as = GO_ASPECT(go), base = side_get(go, S_SHRINK_BASE, 0);
                if (as && f > 0.05f && f < 0.999f) {
                    if (!base) { base = rt_r32(G_MEM, as + 0x1c); side_set(go, S_SHRINK_BASE, base); }
                    rt_wf32(G_MEM, as + 0x1c, bitsf(base) * f);
                } else if (as && base) { rt_w32(G_MEM, as + 0x1c, base); side_set(go, S_SHRINK_BASE, 0); }
            }
        }
        uint32_t m = side_get(c->ecx, S_BLEND_SPEED, 0);
        if (m) rt_wf32(G_MEM, c->esp + 4, ARGF(0) / bitsf(m));   /* a duration factor: slow 2.0, haste 0.8 ("1 / 0.8 = 1.25") */
        if (m && getenv("DS_LOA_SPEEDTEST")) { static int n; if (!(n++ % 120)) fprintf(stderr, "loa: blender %08x step scaled by 1/%.2f\n", c->ecx, bitsf(m)); }
        return 0;
    }
    case 0x60e5fa: {                                  /* formula evaluation (const char* formula, ...): #itemsequipped */
        if (set_count_now < 0) return 0;
        uint32_t f = ARG(0); const char *t = f ? GS(f) : ""; if (!strcasestr(t, "#itemsequipped")) return 0;
        static uint32_t buf; if (!buf) buf = heap_alloc(w32_process_heap, 8, 8192);
        char *o = (char *)GP(buf), num[16]; size_t k = 0, nl = (size_t)snprintf(num, sizeof num, "%d", set_count_now);
        for (const char *q = t; *q && k < 8000; ) {
            if (!strncasecmp(q, "#itemsequipped", 14)) { memcpy(o + k, num, nl); k += nl; q += 14; } else o[k++] = *q++;
        }
        o[k] = 0; rt_w32(G_MEM, c->esp + 4, buf);
        return 0;
    }
    case 0x5a2c1d: {                                  /* bool FromString(const char*, eAlteration&): the expansion's names */
        uint32_t p = ARG(0); const char *n = p ? GS(p) : "";
        for (int k = 0; k < LA_COUNT; k++) if (!strcasecmp(n, loa_alter_names[k])) { rt_w32(G_MEM, ARG(1), loa_alter_base() + (uint32_t)k); c->eax = 1; c->esp += 4; return 1; }
        return 0;
    }
    case 0x5a2c0e: {                                  /* const char* ToString(eAlteration) */
        uint32_t v = ARG(0), b = loa_alter_base(); if (v < b || v >= b + LA_COUNT) return 0;
        if (!loa_alter_str[v - b]) loa_alter_str[v - b] = gstr(loa_alter_names[v - b]);
        c->eax = loa_alter_str[v - b]; c->esp += 4; return 1;
    }
    case 0x5cde38: {                                  /* GoMagic: mana cost (Go* caster, Go* target, bool): spell cost */
        static int inside; if (inside || !ARG(0)) return 0;
        float f = spell_factor(c, ARG(0), LA_SPELL_COST, go_template(c, COMP_GO(c->ecx))); if (f == 1) return 0;
        uint32_t a[3] = {ARG(0), ARG(1), ARG(2)}; inside = 1; double v = ext_thiscall_f(c, addr, c->ecx, 3, a); inside = 0;
        if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: mana cost of %s x%.2f -> %.1f\n", go_template(c, COMP_GO(c->ecx)), f, v * f);
        v *= f;
        FPUSH(v); c->esp += 4 + 12; return 1;
    }
    case 0x5a8af3: {                                  /* Rules::GetDamageRange(Goid attacker, Goid weapon, float&, float&, bool) */
        static int inside; if (inside) return 0;
        uint32_t a[5] = {ARG(0), ARG(1), ARG(2), ARG(3), ARG(4)}; inside = 1; uint32_t r = ext_thiscall(c, addr, c->ecx, 5, a); inside = 0;
        uint32_t att = goid_go(c, a[0]), wpn = goid_go(c, a[1]);
        if (att && wpn && (ext_thiscall(c, FX("?IsSpell@Go@@QBE_NXZ"), wpn, 0, 0) & 0xff)) {   /* spell damage */
            float f = spell_factor(c, att, LA_SPELL_DAMAGE, go_template(c, wpn));
            if (f != 1) { rt_wf32(G_MEM, a[2], rt_rf32(G_MEM, a[2]) * f); rt_wf32(G_MEM, a[3], rt_rf32(G_MEM, a[3]) * f); }
        }
        c->eax = r; c->esp += 4 + 20; return 1;
    }
    case 0x5c5515: {                                  /* GoAttack::GetAttackRange(): ranged range */
        static int inside; if (inside) return 0;
        uint32_t wpn = COMP_GO(c->ecx), holder = wpn ? ext_thiscall(c, FX("?GetParent@Go@@QBEPAV1@XZ"), wpn, 0, 0) : 0; float add = 0;
        LoaEnchDef d[8]; int nd = wpn ? item_enchantments(c, wpn, d, 8) : 0;              /* the weapon's own */
        for (int k = 0; k < nd; k++) if (d[k].which == LA_RANGED_RANGE) add += eval_formula(c, d[k].value, holder ? GO_GOID(holder) : GO_GOID(wpn));
        for (int i = 0; holder && i < 32; i++) if (set_bonus[i].go == holder)              /* and its wielder's set bonuses */
            for (int k = 0; k < set_bonus[i].n; k++) if (set_bonus[i].b[k].which == LA_RANGED_RANGE) add += set_bonus[i].b[k].v;
        if (add <= 0) return 0;
        inside = 1; double v = ext_thiscall_f(c, addr, c->ecx, 0, 0); inside = 0;
        FPUSH(v + add); c->esp += 4; return 1;
    }
    case 0x5a97b8: {                                  /* Rules: damage (Goid victim, Goid attacker, Goid weapon, float, bool, bool, int) */
        static int inside; if (inside) return 0;
        uint32_t a[7] = {ARG(0), ARG(1), ARG(2), ARG(3), ARG(4), ARG(5), ARG(6)};
        inside = 1; uint32_t r = ext_thiscall(c, addr, c->ecx, 7, a);
        uint32_t victim = goid_go(c, a[0]), attacker = goid_go(c, a[1]);
        if (victim && attacker && victim != attacker && bitsf(a[3]) > 0 && (ext_thiscall(c, FX("?HasActor@Go@@QBE_NXZ"), attacker, 0, 0) & 0xff)) {
            uint32_t mind = GO_MIND(victim);
            if (!(mind && (ext_thiscall(c, FX("?IsFriend@GoMind@@QBE_NPBVGo@@@Z"), mind, 1, &attacker) & 0xff))) special_defense(c, victim, attacker);
        }
        inside = 0; c->eax = r; c->esp += 4 + 28; return 1;
    }
    case 0x4ff967: {                                  /* an inventory item is used (right click): backpacks open */
        uint32_t item = goid_go(c, rt_r32(G_MEM, c->ecx + 0x14));
        if (!is_backpack(c, item)) return 0;
        if (open_backpack == item) backpack_close(c); else backpack_open(c, item);
        c->esp += 4 + 4; return 1;
    }
    case 0x43b01e: {                                  /* an input binder handles a key: the game's, unless switched off */
        if (!binder_off_since || c->ecx != game_binder) return 0;
        uint32_t ws = rt_r32(G_MEM, rt_r32(G_MEM, 0x7a05c0u) + 0x20);
        if (ws == 27 || now_s() - binder_off_since > 10) { binder_off_since = 0; return 0; }   /* ws_sp_nis */
        c->eax = 0; c->esp += 4 + 4; return 1;
    }
    case 0x62e80b: case 0x62eae8: case 0x62ee57: {    /* the sound system starts a sample (2D, positional) or stream: */
        /* the expansion's Voice Overs options: spoken dialogue (s_v_*) is left out, or plays at the Voice Over volume
         * (the sound type's volume, at +0xfc + 4 * type, is read when a sound starts) */
        static int inside; if (inside) return 0;
        int nargs = addr == 0x62e80bu ? 4 : addr == 0x62eae8u ? 7 : 3;
        uint32_t nm = ARG(0), t = nm ? rt_r32(G_MEM, nm) : 0; const char *name = t ? GS(t) : "";
        uint32_t type = addr == 0x62e80bu ? ARG(2) : addr == 0x62eae8u ? ARG(5) : ARG(1);
        if (getenv("DS_SOUNDLOG")) fprintf(stderr, "loa: sound %08x %s type %u\n", addr, name, type);
        if (strncasecmp(name, "s_v_", 4) || type > 2) return 0;
        if (!opt.loaded) opt_load();
        if (!opt.vo) { c->eax = addr == 0x62ee57u ? 0 : 0xffffffffu; c->esp += 4 + 4 * (uint32_t)nargs; return 1; }
        uint32_t slot = c->ecx + 0xfc + 4 * type, keep = rt_r32(G_MEM, slot), a[7];
        for (int i = 0; i < nargs; i++) a[i] = ARG(i);
        rt_w32(G_MEM, slot, (uint32_t)opt.vo_volume);
        inside = 1; c->eax = ext_thiscall(c, addr, c->ecx, nargs, a); inside = 0;
        rt_w32(G_MEM, slot, keep);
        c->esp += 4 + 4 * (uint32_t)nargs; return 1;
    }
    case 0x5a4d17: {                                  /* Enchantment: apply its alteration (enchantment in ecx) */
        /* alter_combat_magic_to_nature_magic (Convert Combat) is the base engine's nature-to-combat transfer the other
         * way round: applied as that one, with the two skills swapped in the transfer (0x5a6417) */
        static int inside; uint32_t en = c->ecx;
        if (inside || rt_r32(G_MEM, en) != loa_alter_base() + LA_COMBAT_TO_NATURE) return 0;
        static uint32_t to_combat; if (!to_combat && !fubi_enum(c, "eAlteration", "alter_nature_magic_to_combat_magic", &to_combat)) return 0;
        rt_w32(G_MEM, en, to_combat); inside = 1; skills_reversed = 1;
        ext_thiscall(c, addr, en, 0, 0);
        skills_reversed = 0; inside = 0; rt_w32(G_MEM, en, loa_alter_base() + LA_COMBAT_TO_NATURE);
        c->esp += 4; return 1;
    }
    case 0x5a6417:                                    /* Enchantment: move skill points (from, to, amount) */
        if (skills_reversed) { uint32_t f = ARG(0); rt_w32(G_MEM, c->esp + 4, ARG(1)); rt_w32(G_MEM, c->esp + 8, f); }
        return 0;
    case 0x412d12: {                                  /* ReportSys Context::OutputF(ctx, fmt, ...): DS_REPORTLOG shows reports */
        if (!getenv("DS_REPORTLOG")) return 0;
        uint32_t f = ARG(1); const char *fmt = f ? GS(f) : ""; char out[4096]; size_t o = 0; int ai = 2;
        for (const char *q = fmt; *q && o < sizeof out - 512; q++) {
            if (*q != '%') { out[o++] = *q; continue; }
            q++; while (*q && strchr("0123456789.-#l", *q)) q++;
            uint32_t v = ARG(ai++);
            if (*q == 's') o += (size_t)snprintf(out + o, 400, "%s", v ? GS(v) : "(null)");
            else if (*q == 'S') { for (uint32_t w = v; w && rt_r16(G_MEM, w) && o < sizeof out - 8; w += 2) out[o++] = (char)rt_r16(G_MEM, w); }
            else o += (size_t)snprintf(out + o, 40, "0x%x", v);
        }
        out[o] = 0; fprintf(stderr, "report: %s\n", out);
        for (int i = 2; i < 9; i++) { uint32_t v = ARG(i); fprintf(stderr, "report arg %d: %08x", i, v);
            if (v > 0x10000 && v < 0xf0000000u) { char a8[48] = ""; for (int k = 0; k < 40; k++) { uint8_t ch = G_MEM[v + (uint32_t)k]; a8[k] = ch >= 32 && ch < 127 ? (char)ch : '.'; } fprintf(stderr, " [%s]", a8); }
            fprintf(stderr, "\n"); }
        return 0;
    }
    case 0x4e271b:                                    /* UIIntro: start (bool with logos) */
        if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: intro start (%u)\n", ARG(0) & 0xff);
        return 0;
    case 0x6dec5c: return ui_wrap(c, addr, 1);        /* ShowInterface(const gpstring&) */
    case 0x6dee75: return ui_wrap(c, addr, 4);        /* ShowGroup(group, show, ..., interface) */
    case 0x5cfa0d:                                    /* const char* ToString(eJobAbstractType) */
        if (ARG(0) != JAT_APPROACH) return 0;
        c->eax = s_jat_approach; c->esp += 4; return 1;
    case 0x5cfa1e:                                    /* bool FromString(const char*, eJobAbstractType&) */
        if (strcasecmp(GS(ARG(0)), "jat_approach")) return 0;
        rt_w32(G_MEM, ARG(1), JAT_APPROACH); c->eax = 1; c->esp += 4; return 1;
    case 0x51f739:                                    /* const char* ToString(eQueryTrait) */
        if (ARG(0) != QT_UNDERATTACK) return 0;
        c->eax = s_qt_underattack; c->esp += 4; return 1;
    case 0x5e179b: {                                  /* bool AIQuery::Is(Go const* from, Go const* target, eQueryTrait) */
        if (ARG(2) != QT_UNDERATTACK) return 0;
        uint32_t mind = GO_MIND(ARG(1)), r = 0;
        if (mind) {
            uint32_t coll = ext_thiscall(c, FX("?GetTempGopColl3@AIQuery@@QAEAAUGopColl@@XZ"), c->ecx, 0, 0);
            ext_thiscall(c, FX("?Clear@GopColl@@AAEXXZ"), coll, 0, 0);
            ext_thiscall(c, FX("?GetEngagedMeEnemies@GoMind@@QBE_NAAUGopColl@@@Z"), mind, 1, &coll);
            r = ext_thiscall(c, FX("?Size@GopColl@@ABEHXZ"), coll, 0, 0) > 0;
        }
        c->eax = r; c->esp += 4 + 12; return 1;
    }
    case 0x5cfa33: {                                  /* DWORD job type flags */
        if (ARG(0) != JAT_APPROACH) return 0;
        uint32_t follow = JAT_FOLLOW; c->eax = w32_callback(c, 0x5cfa33, 1, &follow); c->esp += 4; return 1;
    }
    }
    return 0;
}

void loa_hook(Ctx *c, uint32_t addr)
{
    switch (addr) {
    case 0x5a39a6: {                                  /* the enchantment update picks its pass by the alteration's category
                                                       * (a byte table indexed by alteration, 0x78978c): the expansion's
                                                       * values lie past it, so they get theirs here (skill transfer: 1) */
        uint32_t en = rt_r32(G_MEM, c->esi), alt = en ? rt_r32(G_MEM, en) : 0, b = loa_alter_base();
        if (b && alt >= b && alt < b + LA_COUNT) c->eax = (c->eax & ~0xffu) | (alt == b + LA_COMBAT_TO_NATURE ? 1u : 0u);
        break;
    }
    case 0x4acb46:                                    /* a FuBi enum spec was constructed (this in eax) */
        if (c->eax == 0x7a9fa0u) rt_w32(G_MEM, 0x7a9fa0u + 0x20, JAT_APPROACH + 1);   /* eJobAbstractType: 34 values */
        break;
    case 0x4036a8:                                    /* the same, second copy of the constructor */
        if (c->eax == 0x7a7980u) rt_w32(G_MEM, 0x7a7980u + 0x20, QT_UNDERATTACK + 1);  /* eQueryTrait: 50 values */
        break;
    case 0x5d1fcf: {                                  /* GoMind: template jobs loaded (ebx: the mind's data, esi: GoMind) */
        uint32_t esp = c->esp, t = scratch(c, 64), str = t, out = t + 0x20, pair = t + 0x28;
        uint32_t a[3];
        ext_thiscall(c, 0x42aea8u, str, 0, 0);                                    /* gpstring() */
        a[0] = s_jat_approach; a[1] = str; ext_thiscall(c, 0x5da61eu, c->ebx, 2, a);  /* the template's jat_approach */
        int empty = ext_thiscall(c, 0x495958u, str, 0, 0) & 0xff;
        a[0] = s_jat_none; a[1] = rt_r32(G_MEM, 0x721418u);
        int none = !empty && (ext_thiscall(c, 0x495925u, str, 2, a) & 0xff);
        if (!empty && !none) {
            uint32_t interior = ext_thiscall(c, 0x474107u, c->ebx, 0, 0) & 0xff;
            uint32_t ai = w32_callback(c, 0x47338au, 0, 0);                        /* AIAction singleton */
            a[0] = out; a[1] = str; a[2] = interior;
            uint32_t r = ext_thiscall(c, 0x5ea61bu, ai, 3, a);                     /* the job's AI action */
            ext_thiscall(c, 0x5d207eu, pair, 0, 0);
            rt_w32(G_MEM, pair, JAT_APPROACH); rt_w32(G_MEM, pair + 4, rt_r32(G_MEM, r));
            a[0] = pair; ext_thiscall(c, 0x5d908du, c->esi + 0x20c, 1, a);         /* the mind's job map */
        }
        ext_thiscall(c, 0x48899au, str, 0, 0);                                    /* ~gpstring() */
        scratch_end(c, esp);
        break;
    }
    }
}

/* ---- the overhead world map (Legends of Aranna): the map's info/overheadmap.gas lists the pieces of the world
 * image revealed as the party explores (256x256 textures at x,y on a 1024x768 map) and the named area markers. Which
 * pieces are revealed and which marker is current are kept in the game's quest database (saved with the game). ---- */
/* a gpstring with the given text for passing to the game (read-only): made once per distinct text and kept, so that
 * calls made on every interface change or key press do not allocate */
static uint32_t fmt_s(void) { static uint32_t f; if (!f) f = gstr("%s"); return f; }
uint32_t gpstr(Ctx *c, const char *text)
{
    static struct { char *text; uint32_t g; } cache[2048]; static int n;
    for (int i = 0; i < n; i++) if (!strcmp(cache[i].text, text)) return cache[i].g;
    uint32_t g = heap_alloc(w32_process_heap, 8, 16); ext_thiscall(c, GPSTR_CTOR, g, 0, 0);
    static uint32_t fmt; if (!fmt) fmt = gstr("%s");
    uint32_t esp = c->esp, a[3] = {g, fmt, sstr(c, text)};
    w32_callback(c, FX("?AssignF@String@@CAAAV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@AAV2@PBDZZ"), 3, a);
    scratch_end(c, esp);
    if (n < 2048) { cache[n].text = strdup(text); cache[n].g = g; n++; }
    return g;
}
static GasBlock *omap; static char omap_for[128];
static GasBlock *layer_gas(const char *file, const char *block)   /* a .gas block from the expansion's resources */
{
    extern char w32_game_layer[1024]; GasBlock *g = 0;
    char dir[1100], path[1400]; snprintf(dir, sizeof dir, "%s/Resources", w32_game_layer);
    DIR *d = opendir(dir); struct dirent *e;
    while (d && !g && (e = readdir(d))) {
        if (!strcasestr(e->d_name, ".dsres")) continue;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name); uint8_t *data; size_t n;
        if (!tank_read(path, file, &data, &n)) {
            char *t = malloc(n + 1); memcpy(t, data, n); t[n] = 0; free(data); g = gas_child(gas_parse(t), block); free(t);
        }
    }
    if (d) closedir(d);
    return g;
}
static GasBlock *wmap_settings(void)                     /* ui:config:worldmap_settings (font, colours, marker texture) */
{
    static GasBlock *g; static int tried;
    if (!tried) { tried = 1; g = layer_gas("ui/config/worldmap_settings/worldmap_settings.gas", "worldmap_settings"); }
    return g;
}
static GasBlock *overheadmap(Ctx *c)                      /* the current map's overhead map description */
{
    extern char w32_game_layer[1024];
    uint32_t wm = w32_callback(c, FX("?FUBI_GetClassSingleton@WorldMap@@CAPAV1@XZ"), 0, 0);
    uint32_t np = wm ? rt_r32(G_MEM, wm + 4) : 0; const char *map = np ? GS(np) : "";
    if (omap && !strcmp(map, omap_for)) return omap;
    gas_free(omap); omap = 0; snprintf(omap_for, sizeof omap_for, "%s", map);
    char dir[1100], path[1400], inside[256]; snprintf(dir, sizeof dir, "%s/Maps", w32_game_layer);
    snprintf(inside, sizeof inside, "world/maps/%s/info/overheadmap.gas", map);
    DIR *d = opendir(dir); struct dirent *e;
    while (d && !omap && (e = readdir(d))) {
        if (!strcasestr(e->d_name, ".dsmap")) continue;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        uint8_t *data; size_t n;
        if (!tank_read(path, inside, &data, &n)) { char *t = malloc(n + 1); memcpy(t, data, n); t[n] = 0; free(data); omap = gas_child(gas_parse(t), "overheadmap"); free(t); }
    }
    if (d) closedir(d);
    return omap;
}
static void quest_set(Ctx *c, const char *key, int value, int is_bool)
{
    uint32_t godb = w32_callback(c, FX("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"), 0, 0), any = w32_callback(c, FX("?GetAnyGoid@Goid_@@CAPBU1@XZ"), 0, 0);
    static uint32_t cat; if (!cat) cat = gstr("dsx_overheadmap");
    uint32_t esp = c->esp, a[4] = {any, cat, sstr(c, key), (uint32_t)value};          /* (the quest database copies the key) */
    ext_thiscall(c, is_bool ? FX("?SSetQuestBool@GoDb@@QAEXPBUGoid_@@PBD1_N@Z") : FX("?SSetQuestInt@GoDb@@QAEXPBUGoid_@@PBD1H@Z"), godb, 4, a);
    scratch_end(c, esp);
}
static int quest_get(Ctx *c, const char *key, int is_bool)    /* written for every player (AnyGoid), read for the screen hero */
{
    uint32_t godb = w32_callback(c, FX("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"), 0, 0);
    uint32_t server = w32_callback(c, FX("?FUBI_GetClassSingleton@Server@@CAPAV1@XZ"), 0, 0);
    uint32_t hero = server ? ext_thiscall(c, FX("?GetScreenHero@Server@@QAEPAVGo@@XZ"), server, 0, 0) : 0, any = hero ? GO_GOID(hero) : 0;
    if (!godb || !any) return 0;
    static uint32_t cat; if (!cat) cat = gstr("dsx_overheadmap");
    uint32_t esp = c->esp, t = scratch(c, 64); snprintf((char *)GP(t), 64, "%s", key);
    uint32_t a[3] = {any, cat, t};
    int r = (int)ext_thiscall(c, is_bool ? FX("?GetQuestBool@GoDb@@QBE_NPBUGoid_@@PBD1@Z") : FX("?GetQuestInt@GoDb@@QBEHPBUGoid_@@PBD1@Z"), godb, 3, a);
    scratch_end(c, esp); return is_bool ? (r & 0xff) : r;
}
static void OverheadMap_RSSetCurrentBackground(Ctx *c) { RET(0, 2); }       /* one background (mainland) */
static void OverheadMap_RSUpdateCurrentAreaMarker(Ctx *c)                    /* (const gpstring& marker, Goid) */
{
    GasBlock *m = gas_child(overheadmap(c), "markers"); const char *name = gpstr_text(ARG(0));
    for (int i = 0; m && i < m->nchild; i++) if (!strcasecmp(m->child[i]->name, name)) quest_set(c, "current_marker", i + 1, 0);
    RET(0, 2);
}
static void OverheadMap_RSUpdateMapPieceVisibility(Ctx *c)                   /* (const gpstring& piece, bool visible, Goid) */
{
    char key[96]; snprintf(key, sizeof key, "piece_%s", gpstr_text(ARG(0))); quest_set(c, key, ARG(1) & 0xff, 1);
    RET(0, 3);
}
/* a window on the world map interface: texture (or text) at a rectangle given in the map's 1024x768 coordinates */
static uint32_t wmap_window(Ctx *c, const char *type, const char *name, int x0, int y0, int x1, int y1)
{
    uint32_t sh = UISHELL, tp = gpstr(c, type);
    uint32_t w = ext_thiscall(c, FX("?CreateDefaultWindowOfType@UIShell@@QAEPAVUIWindow@@ABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@@Z"), sh, 1, &tp);
    if (!w) return 0;
    uint32_t nm = gpstr(c, name); ext_thiscall(c, FX("?SetName@UIWindow@@QAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@@Z"), w, 1, &nm);
    int W = (int)ext_thiscall(c, FX("?GetScreenWidth@UIShell@@QBEHXZ"), sh, 0, 0), H = (int)ext_thiscall(c, FX("?GetScreenHeight@UIShell@@QBEHXZ"), sh, 0, 0);
    uint32_t r = ext_thiscall(c, FX("?GetRect@UIWindow@@QAEAAUGRect@@XZ"), w, 0, 0);
    rt_w32(G_MEM, r, (uint32_t)(x0 * W / 1024)); rt_w32(G_MEM, r + 4, (uint32_t)(y0 * H / 768));
    rt_w32(G_MEM, r + 8, (uint32_t)(x1 * W / 1024)); rt_w32(G_MEM, r + 12, (uint32_t)(y1 * H / 768));
    uint32_t order = 5; ext_thiscall(c, FX("?SetDrawOrder@UIWindow@@QAEXH@Z"), w, 1, &order);
    uint32_t a[3] = {w, gpstr(c, "world_map"), 1};
    ext_thiscall(c, FX("?AddWindowToInterface@UIShell@@QAEXPAVUIWindow@@ABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@_N@Z"), sh, 3, a);
    uint32_t on = 1; ext_thiscall(c, rt_r32(G_MEM, rt_r32(G_MEM, w) + 0x48), w, 1, &on);
    return w;
}
static void wmap_texture(Ctx *c, uint32_t w, const char *tex)
{
    uint32_t on = 1; ext_thiscall(c, FX("?SetHasTexture@UIWindow@@QAEX_N@Z"), w, 1, &on);
    uint32_t uv = ext_thiscall(c, FX("?GetUVRect@UIWindow@@QBEABVUINormalizedRect@@XZ"), w, 0, 0);   /* the whole texture */
    rt_wf64(G_MEM, uv, 0); rt_wf64(G_MEM, uv + 8, 1); rt_wf64(G_MEM, uv + 16, 0); rt_wf64(G_MEM, uv + 24, 1);   /* left, right, top, bottom (doubles) */
    uint32_t a[2] = {gpstr(c, tex), 0}; ext_thiscall(c, FX("?FUBI_RENAME_LoadTexture@UIWindow@@QAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@_N@Z"), w, 2, a);
    uint32_t one = fbits(1.0f), off = 0;
    ext_thiscall(c, FX("?SetAlpha@UIWindow@@QAEXM@Z"), w, 1, &one);
    ext_thiscall(c, FX("?SetBackgroundFill@UIWindow@@QAEX_N@Z"), w, 1, &off);
    uint32_t white = 0xffffffffu; ext_thiscall(c, FX("?SetBackgroundColor@UIWindow@@QAEXI@Z"), w, 1, &white);
    if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: texture %s -> index %u\n", tex, ext_thiscall(c, FX("?GetTextureIndex@UIWindow@@QBEIXZ"), w, 0, 0));
}
static void world_map_open(Ctx *c)
{
    GasBlock *om = overheadmap(c); if (!om || !UISHELL) return;
    if (getenv("DS_LOA_MAPTEST")) { quest_set(c, "piece_arhok", 1, 1); quest_set(c, "piece_beach", 1, 1); quest_set(c, "current_marker", 1, 0); }   /* development */
    uint32_t a[2] = {gpstr(c, "ui:interfaces:backend:world_map"), 1};
    ext_thiscall(c, FX("?ActivateInterface@UIShell@@QAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@_N@Z"), UISHELL, 2, a);
    GasBlock *pieces = gas_child(om, "pieces"), *markers = gas_child(om, "markers");
    for (int i = 0; pieces && i < pieces->nchild; i++) {
        GasBlock *p = pieces->child[i]; char key[96], nm[96]; snprintf(key, sizeof key, "piece_%s", p->name);
        if (!quest_get(c, key, 1)) continue;
        int x = atoi(gas_get(p, "x", "0")), y = atoi(gas_get(p, "y", "0"));
        snprintf(nm, sizeof nm, "dsx_wmap_piece_%s", p->name);
        uint32_t w = wmap_window(c, "window", nm, x, y, x + 256, y + 256);
        if (w) wmap_texture(c, w, gas_get(p, "texture", ""));
        if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: world map piece %s at %d,%d -> window %08x\n", p->name, x, y, w);
    }
    int cur = quest_get(c, "current_marker", 0);
    if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: world map for '%s': %d pieces, %d markers, current %d\n", omap_for, pieces ? pieces->nchild : -1, markers ? markers->nchild : -1, cur);
    if (markers && cur > 0 && cur <= markers->nchild) {
        GasBlock *m = markers->child[cur - 1]; int x = atoi(gas_get(m, "x", "0")), y = atoi(gas_get(m, "y", "0"));
        uint32_t w = wmap_window(c, "window", "dsx_wmap_marker", x - 16, y - 16, x + 16, y + 16);
        GasBlock *st = wmap_settings();
        if (w) wmap_texture(c, w, gas_get(st, "default_marker_texture", "b_gui_ig_mnu_wmap_marker"));
        uint32_t t = wmap_window(c, "text", "dsx_wmap_marker_name", x - 300, y + 16, x + 300, y + 66);
        if (t) {
            uint32_t f = gpstr(c, gas_get(st, "font", "b_gui_fnt_16p_copperplate-light"));
            uint32_t col = (uint32_t)strtoul(gas_get(st, "default_text_color", "0xFFEDE6C7"), 0, 16), just = 2;   /* justify_center */
            ext_thiscall(c, FX("?SetFont@UIText@@QAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@@Z"), t, 1, &f);
            ext_thiscall(c, FX("?SetColor@UIText@@QAEXI@Z"), t, 1, &col);
            ext_thiscall(c, FX("?SetJustification@UIText@@QAEXW4JUSTIFICATION@@@Z"), t, 1, &just);
            uint32_t ta[2] = {gpstr(c, gas_get(m, "screen_name", m->name)), 0};
            ext_thiscall(c, FX("?SetText@UIText@@AAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@_N@Z"), t, 2, ta);
        }
    }
}
static void world_map_close(Ctx *c)
{
    uint32_t n = gpstr(c, "world_map");
    /* deferred: this runs while the map's own button is handling the click */
    ext_thiscall(c, FX("?MarkInterfaceForDeactivation@UIShell@@QAEXABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@@Z"), UISHELL, 1, &n);
}

/* ---- the party's spells: dismissing summoned creatures and ending transformations. Both kinds of spell keep a
 * generic state on the party member naming the controlling spell object, which ends the effect on WE_REQ_DEACTIVATE
 * (the expansion's own buttons do the same). The states are a std::map (MSVC: head node at map+4, nodes
 * {left, parent, right, key gpstring, value}, leaves point at a shared nil node). */
int party_members(Ctx *c, uint32_t *out, int max)
{
    uint32_t server = w32_callback(c, FX("?FUBI_GetClassSingleton@Server@@CAPAV1@XZ"), 0, 0);
    uint32_t party = server ? ext_thiscall(c, FX("?GetScreenParty@Server@@QAEPAVGo@@XZ"), server, 0, 0) : 0;
    if (!party) return 0;
    uint32_t kids = ext_thiscall(c, FX("?GetChildren@Go@@QBEABUGopColl@@XZ"), party, 0, 0);
    int n = (int)ext_thiscall(c, FX("?Size@GopColl@@ABEHXZ"), kids, 0, 0), m = 0;
    for (int i = 0; i < n && m < max; i++) { uint32_t k = (uint32_t)i, g = ext_thiscall(c, FX("?Get@GopColl@@ABEPAVGo@@H@Z"), kids, 1, &k); if (g) out[m++] = g; }
    return m;
}
static int generic_states(uint32_t actor, uint32_t *node, int max) { return map_nodes(actor + 0x48, node, max); }
#define STATE_NAME(node)  rt_r32(G_MEM, (node) + 0xc)
#define STATE_SPELL(node) rt_r32(G_MEM, (node) + 0x20)
static int end_party_spells(Ctx *c, int transforms)
{
    static uint32_t we_deactivate; if (!we_deactivate && !fubi_enum(c, "eWorldEvent", "we_req_deactivate", &we_deactivate)) return 0;
    static const char *const summon[] = {"spell_summon", "spell_summon_clone", "spell_summon_multiple", "spell_summon_random"};
    uint32_t member[16], node[64]; int n = party_members(c, member, 16), done = 0;
    for (int i = 0; i < n; i++) {
        uint32_t actor = GO_ACTOR(member[i]); if (!actor) continue;
        int k = generic_states(actor, node, 64);
        for (int j = 0; j < k; j++) {
            uint32_t nm = STATE_NAME(node[j]), spell = STATE_SPELL(node[j]), sg = goid_go(c, spell); int hit = 0;
            if (!sg) continue;
            if (transforms) hit = nm && !strcasecmp(GS(nm), "transformed");
            else for (int q = 0; q < 4 && !hit; q++) {
                static uint32_t cn[4]; if (!cn[q]) cn[q] = gstr(summon[q]);
                hit = ext_thiscall(c, FX("?HasComponent@Go@@QBE_NPBD@Z"), sg, 1, &cn[q]) & 0xff;
            }
            if (!hit) continue;
            uint32_t a[5] = {we_deactivate, GO_GOID(member[i]), spell, GO_GOID(member[i]), 0};
            w32_callback(c, fn_post_data, 5, a); done++;
            if (getenv("DS_EXTLOG")) fprintf(stderr, "loa: ending %s spell %08x of %08x\n", transforms ? "transformation" : "summon", spell, GO_GOID(member[i]));
        }
    }
    return done;
}

/* ---- the expansion's key commands, published to the game's input binder next to the base game's (the bindings
 * themselves come from the expansion's config/input_bindings.gas) ---- */
static int world_map_visible(Ctx *c) { uint32_t n = gpstr(c, "world_map"); return UISHELL && (ext_thiscall(c, FX("?IsInterfaceVisible@UIShell@@QAE_NABV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@@Z"), UISHELL, 1, &n) & 0xff); }
static void key_toggle_world_map(Ctx *c) { if (world_map_visible(c)) world_map_close(c); else world_map_open(c); RET(1, 0); }
static void key_redistribute_potions(Ctx *c) { redistribute_potions(c, 0); RET(1, 0); }
static void key_unsummon(Ctx *c) { end_party_spells(c, 0); RET(1, 0); }
/* Attack Area (Shift): as the base game's Attack key, at what is under the cursor or else at the ground there */
static void key_attack_area(Ctx *c)
{
    static double last; double t = now_s();
    if (ui_game && t - last > 0.3) { last = t; ext_thiscall(c, 0x511483u, ui_game, 0, 0); }   /* (key down and up both arrive) */
    RET(1, 0);
}
static void key_untransform(Ctx *c)
{
    const char *test = getenv("DS_LOA_TRANSFORMTEST");      /* development: Y turns the first party member into <template> and back */
    const char *spell = getenv("DS_LOA_SPELLTEST");         /* development: Y casts spell <template> from the first member on itself */
    uint32_t m[16];
    if (getenv("DS_LOA_ENDTEST")) { w32_callback(c, 0x4997d7u, 0, 0); RET(1, 0); }   /* development: Y shows the end-of-game dialog */
    if (getenv("DS_LOA_CONVERTTEST") && party_members(c, m, 16)) {  /* development: Y casts Convert Combat's enchantments on the hero */
        uint32_t actor = GO_ACTOR(m[0]), cm = actor ? skill_entry(actor, "combat magic") : 0, nm = actor ? skill_entry(actor, "nature magic") : 0;
        static int done;
        if (!done && cm) {
            done = 1; rt_wf32(G_MEM, cm + SKILL_NATURAL, 20); modifiers_dirty(c, m[0]);
            uint32_t godb = w32_callback(c, FX("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"), 0, 0);
            uint32_t esp = c->esp, a[2] = {GO_GOID(m[0]), sstr(c, "spell_convertcombat")};
            uint32_t req = w32_callback(c, FX("?MakeGoCloneReq@@YAAAUGoCloneReq@@PBUGoid_@@PBD@Z"), 2, a);
            uint32_t sp = ext_thiscall(c, FX("?SCloneGo@GoDb@@QAEPBUGoid_@@ABUGoCloneReq@@@Z"), godb, 1, &req);
            scratch_end(c, esp);
            uint32_t mg = go_comp(c, goid_go(c, sp), "?GetMagic@Go@@QAEPAVGoMagic@@XZ"), ea[2] = {GO_GOID(m[0]), GO_GOID(m[0])};
            if (mg) ext_thiscall(c, FX("?SApplyEnchantments@GoMagic@@QAEXPBUGoid_@@0@Z"), mg, 2, ea);
        }
        modifiers_dirty(c, m[0]);
        fprintf(stderr, "loa: applied convert %.2f, combat %.2f\n", applied_alteration(m[0], loa_alter_base() + LA_COMBAT_TO_NATURE, 0), applied_alteration(m[0], 15, 0));
        if (cm && nm) fprintf(stderr, "loa: combat magic %.1f+%.1f, nature magic %.1f+%.1f\n", rt_rf32(G_MEM, cm + SKILL_NATURAL), rt_rf32(G_MEM, cm + SKILL_BONUS), rt_rf32(G_MEM, nm + SKILL_NATURAL), rt_rf32(G_MEM, nm + SKILL_BONUS));
        RET(1, 0);
    }
    if (getenv("DS_LOA_SHRINKTEST") && party_members(c, m, 16)) {  /* development: Y spawns a bear, then shrinks it (Diminution) */
        static uint32_t bear;
        uint32_t ha = GO_ASPECT(m[0]), yes = 1; if (ha) ext_thiscall(c, FX("?SetIsInvincible@GoAspect@@QAEX_N@Z"), ha, 1, &yes);
        uint32_t godb = w32_callback(c, FX("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"), 0, 0);
        if (!bear) {
            uint32_t esp = c->esp, a2[1] = {sstr(c, "dsx_bear")};
            uint32_t req = w32_callback(c, FX("?MakeGoCloneReq@@YAAAUGoCloneReq@@PBD@Z"), 1, a2);
            uint32_t pl = go_comp(c, m[0], "?GetPlacement@Go@@QAEPAVGoPlacement@@XZ"), pos = ext_thiscall(c, FX("?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ"), pl, 0, 0);
            ext_thiscall(c, FX("?SetStartingPos@GoCloneReq@@QAEXABUSiegePos@@@Z"), req, 1, &pos);
            bear = ext_thiscall(c, FX("?SCloneGo@GoDb@@QAEPBUGoid_@@ABUGoCloneReq@@@Z"), godb, 1, &req);
            scratch_end(c, esp); fprintf(stderr, "loa: test bear %08x\n", bear); RET(1, 0);
        }
        static int applied; uint32_t aiq0 = w32_callback(c, FX("?FUBI_GetClassSingleton@AIQuery@@CAPAV1@XZ"), 0, 0);
        if (applied) {
            static uint32_t armor; if (!armor) fubi_enum(c, "eAlteration", "alter_melee_damage_min", &armor);
            uint32_t q1[2] = {goid_go(c, bear), loa_alter_base() + LA_RENDER_SCALE}, q2[2] = {goid_go(c, bear), armor};
            (void)q1; (void)q2; (void)aiq0;
            fprintf(stderr, "loa: bear applied: render scale %.2f, melee min %.2f; scale mult %.2f\n", applied_alteration(goid_go(c, bear), loa_alter_base() + LA_RENDER_SCALE, 1),
                    applied_alteration(goid_go(c, bear), armor, 0), rt_rf32(G_MEM, GO_ASPECT(goid_go(c, bear)) + 0x1c));
            RET(1, 0);
        }
        applied = 1;
        uint32_t esp = c->esp, a[2] = {GO_GOID(m[0]), sstr(c, "spell_diminution")};
        uint32_t req = w32_callback(c, FX("?MakeGoCloneReq@@YAAAUGoCloneReq@@PBUGoid_@@PBD@Z"), 2, a);
        uint32_t sp = ext_thiscall(c, FX("?SCloneGo@GoDb@@QAEPBUGoid_@@ABUGoCloneReq@@@Z"), godb, 1, &req);
        scratch_end(c, esp);
        uint32_t mg = go_comp(c, goid_go(c, sp), "?GetMagic@Go@@QAEPAVGoMagic@@XZ"), ea[2] = {bear, GO_GOID(m[0])};
        if (mg) ext_thiscall(c, FX("?SApplyEnchantments@GoMagic@@QAEXPBUGoid_@@0@Z"), mg, 2, ea);
        uint32_t aiq = w32_callback(c, FX("?FUBI_GetClassSingleton@AIQuery@@CAPAV1@XZ"), 0, 0), q[2] = {goid_go(c, bear), loa_alter_base() + LA_RENDER_SCALE};
        fprintf(stderr, "loa: diminution applied to %08x: render scale sum %.2f\n", bear, ext_thiscall_f(c, FX("?GetAlterationSum@AIQuery@@QBEMPBVGo@@W4eAlteration@@@Z"), aiq, 2, q));
        RET(1, 0);
    }
    if (getenv("DS_LOA_FXTEST") && party_members(c, m, 16)) {     /* development: Y spawns a ghost, then pauses/resumes its effects */
        static uint32_t ghost; static int step;
        if (!ghost) {
            uint32_t esp = c->esp, a2[1] = {sstr(c, getenv("DS_LOA_FXTEST"))};
            uint32_t req = w32_callback(c, FX("?MakeGoCloneReq@@YAAAUGoCloneReq@@PBD@Z"), 1, a2);
            uint32_t pl = go_comp(c, m[0], "?GetPlacement@Go@@QAEPAVGoPlacement@@XZ"), pos = ext_thiscall(c, FX("?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ"), pl, 0, 0);
            ext_thiscall(c, FX("?SetStartingPos@GoCloneReq@@QAEXABUSiegePos@@@Z"), req, 1, &pos);
            ghost = ext_thiscall(c, FX("?SCloneGo@GoDb@@QAEPBUGoid_@@ABUGoCloneReq@@@Z"), w32_callback(c, FX("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"), 0, 0), 1, &req);
            scratch_end(c, esp);
            uint32_t ha = GO_ASPECT(m[0]), yes = 1; if (ha) ext_thiscall(c, FX("?SetIsInvincible@GoAspect@@QAEX_N@Z"), ha, 1, &yes);   /* the hero survives it */
            fprintf(stderr, "loa: test creature %08x\n", ghost); RET(1, 0);
        }
        uint32_t g = goid_go(c, ghost), cm = g ? GO_COMMON(g) : 0;
        if (cm) {
            uint32_t esp = c->esp, ev = scratch(c, 16); ext_thiscall(c, GPSTR_CTOR, ev, 0, 0);
            uint32_t fa[3] = {ev, fmt_s(), sstr(c, "WE_ENEMY_SPOTTED")}; w32_callback(c, FX("?AssignF@String@@CAAAV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@AAV2@PBDZZ"), 3, fa);
            uint32_t sv = c->esp; c->esp -= 12; rt_w32(G_MEM, c->esp + 4, ev); rt_w32(G_MEM, c->esp + 8, step & 1); uint32_t ecx = c->ecx; c->ecx = cm;
            GoCommon_SToggleTriggeredEffects(c); c->ecx = ecx; c->esp = sv;
            ext_thiscall(c, 0x48899au, ev, 0, 0); scratch_end(c, esp); step++;
        }
        RET(1, 0);
    }
    if (getenv("DS_LOA_BACKPACKTEST") && party_members(c, m, 16)) {   /* development: Y opens/closes the first backpack carried */
        uint32_t inv = go_comp(c, m[0], "?GetInventory@Go@@QAEPAVGoInventory@@XZ"), it[64]; int n = inv ? item_list_at(c, inv, it, 64, "il_all") : 0;

        for (int i = 0; i < n; i++) if (is_backpack(c, it[i])) { if (open_backpack == it[i]) backpack_close(c); else backpack_open(c, it[i]); RET(1, 0); }
        uint32_t esp = c->esp, a[1] = {sstr(c, "DSX_backpack_potions")};        /* none: one is given */
        uint32_t req = w32_callback(c, FX("?MakeGoCloneReq@@YAAAUGoCloneReq@@PBD@Z"), 1, a);
        uint32_t godb = w32_callback(c, FX("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"), 0, 0);
        uint32_t bp = ext_thiscall(c, FX("?SCloneGo@GoDb@@QAEPBUGoid_@@ABUGoCloneReq@@@Z"), godb, 1, &req);
        scratch_end(c, esp);
        static uint32_t il_main, ao; if (!ao) { fubi_enum(c, "eInventoryLocation", "il_main", &il_main); fubi_enum(c, "eActionOrigin", "ao_command", &ao); }
        uint32_t add[4] = {goid_go(c, bp), il_main, ao, 1};
        if (inv && add[0]) ext_thiscall(c, FX("?RSAdd@GoInventory@@QAEPAUCookie__@FuBi@@PAVGo@@W4eInventoryLocation@@W4eActionOrigin@@_N@Z"), inv, 4, add);
        fprintf(stderr, "loa: test backpack %08x given\n", bp); RET(1, 0);
    }
    if (getenv("DS_LOA_SETTEST") && party_members(c, m, 16)) {     /* development: Y gives the first member these items, equipped */
        static uint32_t es_none, ao; if (!ao) { fubi_enum(c, "eEquipSlot", "es_any", &es_none); fubi_enum(c, "eActionOrigin", "ao_command", &ao); }
        char list[512]; snprintf(list, sizeof list, "%s", getenv("DS_LOA_SETTEST"));
        uint32_t inv = go_comp(c, m[0], "?GetInventory@Go@@QAEPAVGoInventory@@XZ");
        static uint32_t made[16]; static int nmade, phase;           /* Y: made; Y: equipped (as in play); Y: bonuses listed */
        if (!nmade && phase == 2) {
            LoaBonus b[32]; int n = character_bonuses(c, m[0], b, 32);
            fprintf(stderr, "loa: %d expansion bonuses on %08x\n", n, m[0]);
            for (int i = 0; i < n; i++) fprintf(stderr, "loa:   %s %.2f group '%s'\n", loa_alter_names[b[i].which], b[i].v, b[i].group);
            fprintf(stderr, "loa: spell_sleepygas cost x%.2f, spell_fireball cost x%.2f\n", spell_factor(c, m[0], LA_SPELL_COST, "spell_sleepygas"), spell_factor(c, m[0], LA_SPELL_COST, "spell_fireball"));
            if (getenv("DS_LOA_DEFTEST")) {                          /* a bear hits the hero 20 times */
                uint32_t esp = c->esp, a2[1] = {sstr(c, "dsx_bear")};
                uint32_t req = w32_callback(c, FX("?MakeGoCloneReq@@YAAAUGoCloneReq@@PBD@Z"), 1, a2);
                uint32_t pl = go_comp(c, m[0], "?GetPlacement@Go@@QAEPAVGoPlacement@@XZ");
                uint32_t pos = ext_thiscall(c, FX("?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ"), pl, 0, 0);
                ext_thiscall(c, FX("?SetStartingPos@GoCloneReq@@QAEXABUSiegePos@@@Z"), req, 1, &pos);
                uint32_t godb = w32_callback(c, FX("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"), 0, 0);
                uint32_t bear = ext_thiscall(c, FX("?SCloneGo@GoDb@@QAEPBUGoid_@@ABUGoCloneReq@@@Z"), godb, 1, &req);
                scratch_end(c, esp);
                uint32_t rules = w32_callback(c, FX("?FUBI_GetClassSingleton@Rules@@CAPAV1@XZ"), 0, 0);
                for (int k = 0; k < 20 && bear; k++) { uint32_t d[6] = {GO_GOID(m[0]), bear, 0, fbits(1.0f), 0, 0}; ext_thiscall(c, FX("?DamageGo@Rules@@QAE_NPBUGoid_@@00M_N1@Z"), rules, 6, d); }
                fprintf(stderr, "loa: test bear %08x hit the hero 20 times\n", bear);
            }
            RET(1, 0);
        }
        phase++;
        uint32_t actor0 = GO_ACTOR(m[0]);                            /* (strong enough for any requirement) */
        for (const char *const *sk = (const char *const[]){"Strength", "Dexterity", "Intelligence", 0}; *sk && actor0; sk++) { uint32_t e = skill_entry(actor0, *sk); if (e) rt_wf32(G_MEM, e + SKILL_NATURAL, 60); }
        modifiers_dirty(c, m[0]);
        if (nmade) {
            for (int i = 0; i < nmade && inv; i++) { uint32_t e[3] = {es_none, made[i], ao}; ext_thiscall(c, FX("?RSAutoEquip@GoInventory@@QAEPAUCookie__@FuBi@@W4eEquipSlot@@PBUGoid_@@W4eActionOrigin@@@Z"), inv, 3, e); }
            fprintf(stderr, "loa: test items equipped\n"); nmade = 0; RET(1, 0);
        }
        for (char *t = strtok(list, ","); t && inv; t = strtok(0, ",")) {
            uint32_t esp = c->esp, a[2] = {GO_GOID(m[0]), sstr(c, t)};
            uint32_t req = w32_callback(c, FX("?MakeGoCloneReq@@YAAAUGoCloneReq@@PBUGoid_@@PBD@Z"), 2, a);
            uint32_t godb = w32_callback(c, FX("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"), 0, 0);
            uint32_t it = ext_thiscall(c, FX("?SCloneGo@GoDb@@QAEPBUGoid_@@ABUGoCloneReq@@@Z"), godb, 1, &req);
            scratch_end(c, esp);
            if (nmade < 16) made[nmade++] = it;
            fprintf(stderr, "loa: test item %s (%08x) made\n", t, it);
        }
        RET(1, 0);
    }
    if (getenv("DS_LOA_SPEEDTEST") && party_members(c, m, 16)) {   /* development: Y gives the first member's animations a speed modifier */
        uint32_t as = GO_ASPECT(m[0]), np = as ? rt_r32(G_MEM, as + 0x38) : 0, bl = np ? rt_r32(G_MEM, np + 0xe8) : 0;
        float f = (float)atof(getenv("DS_LOA_SPEEDTEST")); side_set(bl, S_BLEND_SPEED, fbits(f));
        fprintf(stderr, "loa: test speed modifier %.2f on blender %08x\n", f, bl); RET(1, 0);
    }
    if (test && party_members(c, m, 16)) { if (!untransform_go(c, m[0])) transform_go(c, m[0], test); }
    else if (spell && party_members(c, m, 16) && is_transformed(c, m[0])) { if (!end_party_spells(c, 1)) fprintf(stderr, "loa: no transformation to end\n"); }
    else if (spell && party_members(c, m, 16)) {
        static uint32_t we_cast; if (!we_cast) fubi_enum(c, "eWorldEvent", getenv("DS_LOA_SPELLEVENT") ? getenv("DS_LOA_SPELLEVENT") : "we_req_cast", &we_cast);
        uint32_t esp = c->esp, hero = GO_GOID(m[0]), a[2] = {hero, sstr(c, spell)};
        uint32_t req = w32_callback(c, FX("?MakeGoCloneReq@@YAAAUGoCloneReq@@PBUGoid_@@PBD@Z"), 2, a);
        uint32_t godb = w32_callback(c, FX("?FUBI_GetClassSingleton@GoDb@@CAPAV1@XZ"), 0, 0);
        uint32_t sp = ext_thiscall(c, FX("?SCloneGo@GoDb@@QAEPBUGoid_@@ABUGoCloneReq@@@Z"), godb, 1, &req);
        scratch_end(c, esp);
        uint32_t p[5] = {we_cast, hero, sp, hero, 0}; w32_callback(c, fn_post_data, 5, p);
        fprintf(stderr, "loa: test cast of %s (spell %08x) by %08x\n", spell, sp, hero);
    }
    else end_party_spells(c, 1);
    RET(1, 0);
}
static void publish_keys(Ctx *c, uint32_t uigame)
{
    static const struct { const char *name; void (*fn)(Ctx *); } keys[] = {
        {"toggle_world_map", key_toggle_world_map}, {"redistribute_potions", key_redistribute_potions},
        {"unsummon_critter", key_unsummon}, {"untransform_actor", key_untransform}, {"attack_area", key_attack_area},
    };
    uint32_t binder = rt_r32(G_MEM, uigame + 8);                  /* the in-game input binder */
    game_binder = binder; ui_game = uigame;
    for (unsigned i = 0; i < sizeof keys / sizeof *keys; i++) {
        static uint32_t thunk[16]; if (!thunk[i]) thunk[i] = w32_thunk_register(keys[i].name, keys[i].fn);
        uint32_t a[5] = {gpstr(c, keys[i].name), thunk[i], 0, uigame, 0x4e1adau};   /* name; functor {method, adjust, object, invoker} */
        ext_thiscall(c, 0x43b0fau, binder, 5, a);
    }
}

void loa_register(void)
{
    loa_active = 1;
    s_jat_approach = gstr("jat_approach"); s_jat_none = gstr("jat_none"); s_qt_underattack = gstr("qt_underattack");
    fn_is_completed = ext_export("?IsQuestCompleted@Victory@@QAE_N" GPS "@Z");
    fn_is_active = ext_export("?IsQuestActive@Victory@@QAE_N" GPS "@Z");
    fn_order = ext_export("?GetQuestOrder@Victory@@QAEH" GPS "@Z");
    fn_activate = ext_export("?RSActivateQuest@Victory@@QAEXPBDH@Z");
    fn_deactivate = ext_export("?RSDeactivateQuest@Victory@@QAEXPBD@Z");
    fn_post_data = ext_export("?PostWorldMessage@@YAXW4eWorldEvent@@PBUGoid_@@1KM@Z");
    fn_post_scid_data = ext_export("?PostWorldMessage@@YAXW4eWorldEvent@@PBUGoid_@@PBUScid_@@KM@Z");
    fn_data1 = ext_export("?FUBI_RENAME_GetData1@WorldMessage@@QBEHXZ");
    ext_add("?IsQuestCompleted@Victory@@QAE_N" GPS "PBUGoid_@@@Z", Victory_IsQuestCompleted);
    ext_add("?IsQuestActive@Victory@@QAE_N" GPS "PBUGoid_@@@Z", Victory_IsQuestActive);
    ext_add("?GetQuestOrder@Victory@@QAEH" GPS "PBUGoid_@@@Z", Victory_GetQuestOrder);
    ext_add("?RSActivateQuest@Victory@@QAEXPBDHPBUGoid_@@@Z", Victory_RSActivateQuest);
    ext_add("?RSDeactivateQuest@Victory@@QAEXPBDPBUGoid_@@@Z", Victory_RSDeactivateQuest);
    ext_add("?PostWorldMessage@@YAXW4eWorldEvent@@PBUGoid_@@PBUScid_@@1M@Z", PostWorldMessage_activator);
    ext_add("?SPostWorldMessage@@YAXW4eWorldEvent@@PBUGoid_@@1KM@Z", SPostWorldMessage_goid_data);
    ext_add("?SPostWorldMessage@@YAXW4eWorldEvent@@PBUGoid_@@1M@Z", SPostWorldMessage_goid);
    ext_add("?GetActivator@WorldMessage@@QBEPBUGoid_@@XZ", WorldMessage_GetActivator);
#define GPS_ "AAV?$gpbstring@DU?$char_traits@D@std@@V?$allocator@D@2@@@"
    ext_add("?SetAllowNewMovementJobs@GoMind@@QAEX_N@Z", GoMind_SetAllowNewMovementJobs);
    ext_add("?GetAllowNewMovementJobs@GoMind@@QBE_NXZ", GoMind_GetAllowNewMovementJobs);
    ext_add("?GetBestSupportEnemy@GoMind@@QBEPAVGo@@PAUGopColl@@@Z", GoMind_GetBestSupportEnemy);
    ext_add("?RSApproach@GoMind@@QAEXPAVGo@@MW4eQPlace@@W4eActionOrigin@@_N@Z", GoMind_RSApproach);
    ext_add("?RSCopyMind@GoMind@@QAEXABV1@@Z", GoMind_RSCopyMind);
    ext_add("?GetEnemiesOfGoInSphere@AIQuery@@QAE_NABUSiegePos@@MPBVGo@@AAUGopColl@@@Z", AIQuery_GetEnemiesOfGoInSphere);
    ext_add("?SAddGenericState@GoActor@@QAEXPBD0HPBUGoid_@@@Z", GoActor_SAddGenericState_int);
    ext_add("?GetGenericStateCasterGoid@GoActor@@QBEPBUGoid_@@PBD@Z", GoActor_GetGenericStateCasterGoid);
    ext_add("?RSCopySkills@GoActor@@QAEXABV1@M@Z", GoActor_RSCopySkills);
    ext_add("?SetLodfi@Go@@QAEX_N@Z", Go_SetLodfi);
    ext_add("?CheckModifierRecalc@Go@@QAE_NXZ", Go_CheckModifierRecalc);
    ext_add("?IsImbuedItem@Go@@QBE_NXZ", Go_IsImbuedItem);
    ext_add("?GetIsPContentInventory@Go@@QBE_NXZ", Go_GetIsPContentInventory);
    ext_add("?SetIsPContentInventory@Go@@QAEX_N@Z", Go_SetIsPContentInventory);
    ext_add("?RSSetDoppelgangerStats@Go@@QAEXPAV1@M@Z", Go_RSSetDoppelgangerStats);
    ext_add("?SetCopyInventory@GoCloneReq@@QAEX_N@Z", GoCloneReq_SetCopyInventory);
    ext_add("?GetDamageMin@Rules@@QAEMPBUGoid_@@0@Z", Rules_GetDamageMin);
    ext_add("?GetDamageMax@Rules@@QAEMPBUGoid_@@0@Z", Rules_GetDamageMax);
    ext_add("?IsMemberofGroup@Rules@@QAE_NPBUGoid_@@" GPS "@Z", Rules_IsMemberofGroup);
    ext_add("?RSSetNaturalSkillLevel@Rules@@QAEXPBUGoid_@@PBDM@Z", Rules_RSSetNaturalSkillLevel);
    ext_add("?AdjustPosition@GoPlacement@@QAEXMMM_N@Z", GoPlacement_AdjustPosition);
    ext_add("?OrientToPosition@GoPlacement@@QAEXABUSiegePos@@@Z", GoPlacement_OrientToPosition);
    ext_add("?SetMaxMoveVelocity@GoBody@@QAEXM@Z", GoBody_SetMaxMoveVelocity);
    ext_add("?GetTerrainMovementPermissions@GoBody@@QBE?AW4eLogicalNodeFlags@siege@@XZ", GoBody_GetTerrainMovementPermissions);
    ext_add("?GetSimDuration@GoPhysics@@QBEMXZ", GoPhysics_GetSimDuration);
    ext_add("?GetPosition@WorldFx@@QAE_NHAAUSiegePos@@@Z", WorldFx_GetPosition);
    ext_add("?SetRenderScaleMultiplier@GoAspect@@QAEXM@Z", GoAspect_SetRenderScaleMultiplier);
    ext_add("?HasAspectHandle@GoAspect@@QBE_NXZ", GoAspect_HasAspectHandle);
    ext_add("?GetNumSubTextures@GoAspect@@QAEHXZ", GoAspect_GetNumSubTextures);
    ext_add("?SetDamageTaker@GoAspect@@QAEXPBUGoid_@@@Z", GoAspect_SetDamageTaker);
    ext_add("?ClearDamageTaker@GoAspect@@QAEXXZ", GoAspect_ClearDamageTaker);
    ext_add("?SSetIsSetItem@GoAspect@@QAEX_N@Z", GoAspect_SSetIsSetItem);
    ext_add("?SSetItemNumbers@GoAspect@@QAEXH@Z", GoAspect_SSetItemNumbers);
    ext_add("?SSetItemSetGroup@GoAspect@@QAEX" GPS_ "0@Z", GoAspect_SSetItemSetGroup);
    ext_add("?SSetItemSetModName@GoAspect@@QAEX" GPS_ "@Z", GoAspect_SSetItemSetModName);
    ext_add("?SInitISModifierData@GoAspect@@QAEXXZ", GoAspect_SInitISModifierData);
    ext_add("?InitializeLighting@Aspect@nema@@QAEXKK@Z", Aspect_InitializeLighting);
    ext_add("?GetAmbience@Aspect@nema@@QBEKXZ", Aspect_GetAmbience);
    ext_add("?GetAlpha@Aspect@nema@@QBEKXZ", Aspect_GetAlpha);
    ext_add("?ChangeSpeedModifier@Blender@nema@@QAEXM@Z", Blender_ChangeSpeedModifier);
    ext_add("?GetPotionAmount@GoMagic@@QBEM_N@Z", GoMagic_GetPotionAmount);
    ext_add("?SSetPotionAmountReally@GoMagic@@QAEXM@Z", GoMagic_SSetPotionAmountReally);
    ext_add("?IsHealthPotion@GoMagic@@QBE_NXZ", GoMagic_IsHealthPotion);
    ext_add("?IsManaPotion@GoMagic@@QBE_NXZ", GoMagic_IsManaPotion);
    ext_add("?GetActiveSpellBook@GoInventory@@QBEPAVGo@@XZ", GoInventory_GetActiveSpellBook);
    ext_add("?SetActiveSpellBook@GoInventory@@QAEXPAVGo@@@Z", GoInventory_SetActiveSpellBook);
    ext_add("?IsNonAggressivePack@GoInventory@@QBE_NXZ", GoInventory_IsNonAggressivePack);
    ext_add("?SSetDirtySetItem@GoInventory@@QAEXPAVGo@@K@Z", GoInventory_SSetDirtySetItem);
    ext_add("?TestGet@GoInventory@@QAE_NPBUGoid_@@@Z", GoInventory_TestGet1);
    ext_add("?TestGet@GoInventory@@QAE_NPBUGoid_@@_N@Z", GoInventory_TestGet2);
    ext_add("?GetGridbox@GoInventory@@QAEPAVUIGridbox@@XZ", GoInventory_GetGridbox);
    ext_add("?FUBI_GetClassSingleton@TransformationManager@@CAPAV1@XZ", TransformationManager_Singleton);
    ext_add("?STransformMe@TransformationManager@@QAEXPAVGo@@" GPS_ "1@Z", TransformationManager_STransformMe);
    ext_add("?SUnTransformMe@TransformationManager@@QAEXPAVGo@@@Z", TransformationManager_SUnTransformMe);
    ext_add("?GetNewTemplateName@TransformationManager@@QAE" GPS_ "PAVGo@@@Z", TransformationManager_GetNewTemplateName);
    ext_add("?FUBI_GetClassSingleton@OverheadMap@@CAPAV1@XZ", OverheadMap_Singleton);
    ext_add("?RSSetCurrentBackground@OverheadMap@@QAEX" GPS "PBUGoid_@@@Z", OverheadMap_RSSetCurrentBackground);
    ext_add("?RSUpdateCurrentAreaMarker@OverheadMap@@QAEX" GPS "PBUGoid_@@@Z", OverheadMap_RSUpdateCurrentAreaMarker);
    ext_add("?RSUpdateMapPieceVisibility@OverheadMap@@QAEX" GPS "_NPBUGoid_@@@Z", OverheadMap_RSUpdateMapPieceVisibility);
    ext_add("?GetParty@Player@@QAEPAVGo@@XZ", Player_GetParty);
    ext_add("?SetRealMinutesModifier@TimeOfDay@@QAEXM@Z", TimeOfDay_SetRealMinutesModifier);
    ext_add("?SetGameInputBinderActive@UIGame@@QAEX_N@Z", UIGame_SetGameInputBinderActive);
    ext_add("?GetUsingPlayerJournal@WorldMap@@QBE_NXZ", WorldMap_GetUsingPlayerJournal);
    ext_add("?RedistributePotions@UIPartyManager@@QAE_N_NPBUGoid_@@@Z", UIPartyManager_RedistributePotions);
    ext_add("?SToggleTriggeredEffects@GoCommon@@QAEX" GPS_ "_N@Z", GoCommon_SToggleTriggeredEffects);
    ext_add("?SRemoveEnchantments@GoDb@@QAEXPBUGoid_@@0_N@Z", GoDb_SRemoveEnchantments);
    ext_add("?LShift@Math@@YAHHH@Z", Math_LShift);
    ext_add("?RShift@Math@@YAHHH@Z", Math_RShift);
    ext_add("?SetNaturalLifeRecoveryUnit@GoAspect@@QAEXM@Z", GoAspect_SetNaturalLifeRecoveryUnit);
    ext_add("?SetLifeRecoveryUnit@GoAspect@@QAEXM@Z", GoAspect_SetLifeRecoveryUnit);
}
