/* Reaching the game's own objects from C (pad.c, play.c, view.c): its exported functions by name, a character's parts,
 * places. A SiegePos is {x, y, z, node}, a point in one terrain node's own space; "world" is the frame of the node the
 * camera follows, which changes as the party walks on: nothing in it may be kept from one frame to the next. */
#ifndef GO_H
#define GO_H
#include "w32.h"
#include "ext.h"
#include "pad.h"
#include <math.h>
#include <time.h>
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#define FX(name) ({ static uint32_t _a; if (!_a) _a = ext_export(name); _a; })
int party_members(Ctx *c, uint32_t *out, int max);                          /* loa.c */
uint32_t gpstr(Ctx *c, const char *text);                                   /* loa.c: a gpstring of the text (kept) */
int vm_committed(uint32_t addr, uint32_t size);
static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }
static int logging(void) { static int v = -1; if (v < 0) v = getenv("DS_PADLOG") != 0; return v; }
#define LOG(...) do { if (logging()) fprintf(stderr, "pad: " __VA_ARGS__); } while (0)

/* ---------------------------------------------------------------- engine access */
static uint32_t scratch(Ctx *c, uint32_t n) { c->esp -= (n + 15) & ~15u; return c->esp; }
#define go_comp(go, getter) ({ uint32_t _go = (go); _go ? ext_thiscall(c, FX(getter), _go, 0, 0) : 0; })
#define GO_MIND(go)      go_comp(go, "?GetMind@Go@@QAEPAVGoMind@@XZ")
#define ENGINE()         rt_r32(G_MEM, 0x7a05fcu)                     /* siege::SiegeEngine */
static uint32_t go_pos(Ctx *c, uint32_t go)                        /* the Go's SiegePos (guest address) */
{
    uint32_t pl = go_comp(go, "?GetPlacement@Go@@QAEPAVGoPlacement@@XZ");
    return pl ? ext_thiscall(c, FX("?GetPosition@GoPlacement@@QBEABUSiegePos@@XZ"), pl, 0, 0) : 0;
}
/* a FuBi enum constant by name (as loa.c fubi_enum, but safe for flag enums, whose ToString returns no string for a
 * value that isn't a constant), looked up once */
static int enum_lookup(Ctx *c, const char *type, const char *name, uint32_t *out)
{
    for (uint32_t sp = rt_r32(G_MEM, 0x79cf38u); sp; sp = rt_r32(G_MEM, sp + 0x28)) {
        uint32_t n = rt_r32(G_MEM, sp); if (!n || strcmp(GS(n), type)) continue;
        uint32_t to_string = rt_r32(G_MEM, sp + 0xc), b = rt_r32(G_MEM, sp + 0x1c), e = rt_r32(G_MEM, sp + 0x20);
        for (int pass = 0; pass < 2; pass++)
            for (uint32_t k = 0; k < (pass ? 32u : 512u); k++) {
                uint32_t v = pass ? 1u << k : b + k; if (!pass && v >= e) break;
                uint32_t r = w32_callback(c, to_string, 1, &v);
                if (r < 0x10000 || !vm_committed(r, 1) || !vm_committed(r + (uint32_t)strlen(name), 1)) continue;
                if (!strcasecmp(GS(r), name)) { *out = v; return 1; }
            }
    }
    return 0;
}
typedef struct { float x, y, z; } V3;
static float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 sub(V3 a, V3 b) { V3 r = {a.x - b.x, a.y - b.y, a.z - b.z}; return r; }
static V3 world(Ctx *c, uint32_t sp)                               /* a SiegePos in the frame of the node the camera follows */
{
    V3 r = {0, 0, 0}; uint32_t eng = ENGINE(); if (!eng || !sp) return r;
    uint32_t refp = rt_r32(G_MEM, eng + 0x38); if (!refp) return r;
    uint32_t esp = c->esp, buf = scratch(c, 32);                    /* the frame's origin {0, 0, 0, node} at buf, the result at buf + 16 */
    rt_w32(G_MEM, buf, 0); rt_w32(G_MEM, buf + 4, 0); rt_w32(G_MEM, buf + 8, 0); rt_w32(G_MEM, buf + 12, rt_r32(G_MEM, refp));
    uint32_t a[3] = {buf + 16, buf, sp}; w32_callback(c, 0x678e0eu, 3, a);   /* GetSiegeDifference(out, a, b) = b - a */
    r.x = rt_rf32(G_MEM, buf + 16); r.y = rt_rf32(G_MEM, buf + 20); r.z = rt_rf32(G_MEM, buf + 24);
    c->esp = esp; return r;
}
static V3 world_of(Ctx *c, uint32_t node, float x, float y, float z)
{
    uint32_t esp = c->esp, sp = scratch(c, 16);
    rt_wf32(G_MEM, sp, x); rt_wf32(G_MEM, sp + 4, y); rt_wf32(G_MEM, sp + 8, z); rt_w32(G_MEM, sp + 12, node);
    V3 r = world(c, sp); c->esp = esp; return r;
}
static V3 r_v3(uint32_t a) { V3 v = {rt_rf32(G_MEM, a), rt_rf32(G_MEM, a + 4), rt_rf32(G_MEM, a + 8)}; return v; }
static void w_v3(uint32_t a, V3 v) { rt_wf32(G_MEM, a, v.x); rt_wf32(G_MEM, a + 4, v.y); rt_wf32(G_MEM, a + 8, v.z); }
static V3 mad(V3 a, V3 b, float k) { V3 r = {a.x + b.x * k, a.y + b.y * k, a.z + b.z * k}; return r; }
static float len2(V3 v) { return sqrtf(v.x * v.x + v.z * v.z); }     /* along the ground */
static float dot2(V3 a, V3 b) { return a.x * b.x + a.z * b.z; }

/* ---------------------------------------------------------------- a character */
extern struct GoEnums { int looked, ok; uint32_t alive, clear, human, move, fidget; } en;   /* pad.c */
int enums(Ctx *c);                                                 /* 1: all of them are known */
static int is_selected(Ctx *c, uint32_t go) { return go && (ext_thiscall(c, FX("?IsSelected@Go@@QBE_NXZ"), go, 0, 0) & 0xff); }
static int is_alive(Ctx *c, uint32_t go)
{
    uint32_t as = go_comp(go, "?GetAspect@Go@@QAEPAVGoAspect@@XZ");
    return as && ext_thiscall(c, FX("?GetLifeState@GoAspect@@QBE?AW4eLifeState@@XZ"), as, 0, 0) == en.alive;
}
static int is_ghost(Ctx *c, uint32_t go) { return ext_thiscall(c, FX("?IsGhost@Go@@QBE_NXZ"), go, 0, 0) & 0xff; }
static int can_walk(Ctx *c, uint32_t go) { return is_alive(c, go) || is_ghost(c, go); }   /* a ghost goes back to its body, in multiplayer */
static uint32_t front_job(Ctx *c, uint32_t mind) { return ext_thiscall(c, FX("?GetFrontActionJat@GoMind@@QBE?AW4eJobAbstractType@@XZ"), mind, 0, 0); }
static int is_busy(Ctx *c, uint32_t mind) { return ext_thiscall(c, FX("?AmBusy@GoMind@@QBE_NXZ"), mind, 0, 0) & 0xff; }
#define COMING 1u                                                    /* instead of a Go: the host was asked to make it (returning.c) */
#pragma clang diagnostic pop
#endif
