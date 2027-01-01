// DungeonSiegeNative: the recompiled game as a native macOS app. The game runs on its own thread (recompiled code +
// Win32 layer); this file provides the window, the Metal renderer consuming the game's D3D7 command stream in-process
// (src/renderer), and input (mouse/keyboard -> Windows messages and key state, relative mouse like the original).
//   DungeonSiegeNative --exe <DungeonSiege.exe> --game <game folder> --data <folder for C: and saved files>
#import <AppKit/AppKit.h>
#import <GameController/GameController.h>
#import <CoreHaptics/CoreHaptics.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#ifndef DS_BUILD
#define DS_BUILD "dev"
#endif
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <mach/mach_time.h>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
#include <sys/file.h>
#import "../../src/renderer/renderer.h"
#include "../../src/dsr/dsr_proto.h"
#include "../../src/dsr/dsr_shm.h"
#include "../runtime/win32/w32.h"
#include "two_finger.h"

int  w32_prepare(const char *exe, const char *game_dir, const char *drive_c, const char *overlay);
uint32_t w32_run(char *msg, size_t cap);
void dsr_attach_consumer(DsrShmHeader *h);
void dsr_mode_size(uint32_t *w, uint32_t *h);
void w32_post(uint32_t tid, uint32_t hwnd, uint32_t msg, uint32_t wp, uint32_t lp);
void w32_set_cursor(int x, int y);
uint32_t w32_window_tid(uint32_t hwnd);
extern uint8_t w32_keys[256];
extern int w32_screen_w, w32_screen_h; extern double w32_screen_scale;
extern void (*w32_host_window_created)(uint32_t, int, int, int, int, uint32_t);
extern uint32_t (*w32_host_message_box)(const uint16_t *, const uint16_t *, uint32_t); extern void (*w32_host_game_over)(uint32_t); void w32_crash_modal(int);
extern void (*w32_host_window_changed)(uint32_t, int, int, int, int, int);
extern char dsr_snapshot_path[1024];

static DsrShmHeader *H; static uint8_t *ring;
static CAMetalLayer *layer; static NSWindow *win; static uint32_t game_hwnd;
static volatile int game_running = 1;
static const char *script_tick(uint32_t fno);
static int test_mode;                  // DS_TEST=1: ordinary background window, never captures the mouse or takes focus

// ---------------------------------------------------------------- rendering
void w32_crash_init(const char *data_dir, const char *build); void w32_crash_thread(const char *name);
void w32_crash_heartbeat(int which); const char *w32_crash_last_path(void);
const char *w32_crash_report(const char *kind, const char *reason, Ctx *c, uint32_t guest_pc);
static void *render_thread(void *arg)
{
    (void)arg; w32_crash_thread("renderer");
    @autoreleasepool {
        DSRRenderer *r = dsr_renderer_create(layer.device);
        dsr_renderer_set_readback(r, (uint8_t *)H + DSR_READBACK_OFFSET, DSR_READBACK_SIZE, &H->readback_done);
        uint32_t rpos = H->read_pos, frames = 0, spins = 0;
        __atomic_store_n(&H->host_ready, 1, __ATOMIC_RELEASE);
        for (;;) {
            uint32_t wpos = __atomic_load_n(&H->write_pos, __ATOMIC_ACQUIRE);
            if (rpos == wpos) { if (++spins < 2000) { __asm__ volatile("yield"); continue; } usleep(50); continue; }
            spins = 0;
            @autoreleasepool {
                while (rpos != wpos) {
                    uint32_t off = rpos % DSR_RING_SIZE;
                    if (DSR_RING_SIZE - off < 8) { rpos += DSR_RING_SIZE - off; continue; }
                    uint32_t op = *(uint32_t *)(ring + off), size = *(uint32_t *)(ring + off + 4);
                    if (op == DSR_WRAP) { rpos += 8 + size; continue; }
                    static double began; extern int w32_hitch_on; if (w32_hitch_on && !began) began = CACurrentMediaTime();
                    int present = dsr_renderer_exec(r, op, ring + off + 8, size);
                    rpos += 8 + size;
                    __atomic_store_n(&H->read_pos, rpos, __ATOMIC_RELEASE);
                    if (!present) continue;
                    uint32_t w, h; dsr_renderer_presented_size(r, &w, &h);
                    if (w && h && (layer.drawableSize.width != w || layer.drawableSize.height != h)) {
                        [CATransaction begin]; [CATransaction setDisableActions:YES]; layer.drawableSize = CGSizeMake(w, h); [CATransaction commit];
                    }
                    uint32_t fno = ++frames;
                    if (test_mode) {   // one line per second: frames presented, the mode, GPU time per frame and frame-time spikes
                        static double t0, last; double now = CACurrentMediaTime(); static uint32_t f0; static double worst; static int spikes;
                        if (!t0) t0 = now;
                        if (last) { double ft = now - last; if (ft > worst) worst = ft; if (ft > 0.025) spikes++; } last = now;
                        if (now - t0 >= 1.0) {
                            extern long dsr_stat[8]; extern double dsr_gpu_ms[100000]; extern int dsr_frame;
                            double gsum = 0, gmax = 0; int gn = 0;   // frames whose command buffers have completed (two behind)
                            for (int k = (int)f0 - 2; k < dsr_frame - 2; k++) if (k >= 0 && k < 100000) { gsum += dsr_gpu_ms[k]; if (dsr_gpu_ms[k] > gmax) gmax = dsr_gpu_ms[k]; gn++; }
                            fprintf(stderr, "DungeonSiegeNative: frame %u (%ux%u) %.1f fps; draws %ld, dropped %ld/%ld/%ld/%ld; gpu %.2f ms (max %.2f); longest frame %.1f ms, %d over 25 ms\n",
                                    fno, w, h, (fno - f0) / (now - t0), dsr_stat[0], dsr_stat[1], dsr_stat[2], dsr_stat[3], dsr_stat[4],
                                    gn ? gsum / gn : 0, gmax, worst * 1000, spikes);
                            t0 = now; f0 = fno; worst = 0; spikes = 0; }
                    }
                    {   // DS_SHOT=<path>,<frame>: save that frame as a PNG (development)
                        static long shot_at = -2; static char shot_path[1024];
                        if (shot_at == -2) { const char *e = test_mode ? getenv("DS_SHOT") : 0; shot_at = -1;   /* test mode only: it writes anywhere */ if (e) { const char *cm = strrchr(e, ','); if (cm) { snprintf(shot_path, sizeof shot_path, "%.*s", (int)(cm - e), e); shot_at = atol(cm + 1); } } }
                        const char *sp = test_mode ? script_tick(fno) : 0;
                        if (sp) { snprintf(shot_path, sizeof shot_path, "%s", sp); shot_at = fno; }
                        if ((long)fno == shot_at) {
                            id<MTLTexture> tex = dsr_renderer_presented(r); dsr_renderer_flush(r, 1);
                            if (tex && tex.pixelFormat == MTLPixelFormatBGRA8Unorm) {
                                NSUInteger tw = tex.width, th = tex.height;
                                id<MTLBuffer> buf = [layer.device newBufferWithLength:tw * th * 4 options:MTLResourceStorageModeShared];
                                id<MTLCommandQueue> q = [layer.device newCommandQueue]; id<MTLCommandBuffer> cbs = [q commandBuffer];
                                id<MTLBlitCommandEncoder> bl = [cbs blitCommandEncoder];
                                [bl copyFromTexture:tex sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(tw, th, 1)
                                           toBuffer:buf destinationOffset:0 destinationBytesPerRow:tw * 4 destinationBytesPerImage:tw * th * 4];
                                [bl endEncoding]; [cbs commit]; [cbs waitUntilCompleted];
                                uint8_t *px = malloc(tw * th * 4); memcpy(px, buf.contents, tw * th * 4);
                                CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
                                CGContextRef cg = CGBitmapContextCreate(px, tw, th, 8, tw * 4, cs, kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little);
                                CGImageRef img = CGBitmapContextCreateImage(cg);
                                NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithCGImage:img];
                                [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:[NSString stringWithUTF8String:shot_path] atomically:YES];
                                CGImageRelease(img); CGContextRelease(cg); CGColorSpaceRelease(cs); free(px);
                                fprintf(stderr, "DungeonSiegeNative: frame %u saved to %s\n", fno, shot_path);
                            } else if (tex) fprintf(stderr, "DungeonSiegeNative: screenshot: unexpected pixel format %lu\n", (unsigned long)tex.pixelFormat);
                        }
                    }
                    extern volatile uint64_t w32_hitch_drawable, w32_hitch_drawing; extern uint64_t w32_hitch_now(void); static uint64_t shown;
                    uint64_t h0 = w32_hitch_on ? w32_hitch_now() : 0; if (h0 && shown && h0 - shown > w32_hitch_drawing) w32_hitch_drawing = h0 - shown;
                    id<CAMetalDrawable> d = [layer nextDrawable];
                    if (h0) { uint64_t h1 = w32_hitch_now(); if (h1 - h0 > w32_hitch_drawable) w32_hitch_drawable = h1 - h0; shown = h1; }
                    id<MTLCommandBuffer> cb = d ? dsr_renderer_present_to(r, d.texture) : nil;
                    if (cb) {
                        [cb presentDrawable:d]; w32_crash_heartbeat(3);
                        { double sent = h0 ? CACurrentMediaTime() : 0, drew = began ? sent - began : 0;
                        [cb addCompletedHandler:^(id<MTLCommandBuffer> c) { __atomic_store_n(&H->frames_done, fno, __ATOMIC_RELEASE);
                            if (sent) { double now = CACurrentMediaTime(); if (now - sent + drew > 0.030) fprintf(stderr, "SLOWFRAME %u: drawing %.1f ms, until the GPU starts %.1f ms, GPU %.1f ms, notice %.1f ms\n", fno,
                                drew * 1000, (c.GPUStartTime - sent) * 1000, (c.GPUEndTime - c.GPUStartTime) * 1000, (now - c.GPUEndTime) * 1000); } }]; began = 0; }
                        dsr_renderer_flush(r, 0);
                    } else { dsr_renderer_flush(r, 0); __atomic_store_n(&H->frames_done, fno, __ATOMIC_RELEASE); }
                }
            }
        }
    }
    return 0;
}

// ---------------------------------------------------------------- test scripting (DS_SCRIPT, test mode only)
// DS_SCRIPT="1900:click:400,150;2100:shot:/tmp/a.png;2200:key:13" : at a presented frame, act through the same message
// path as real input. Coordinates are in the game's current display mode.
typedef struct { uint32_t frame; double at; char kind[8]; int x, y; char path[512]; } Act;   // at > 0: seconds from start
static Act acts[256]; static int nacts;
static double vcur_x, vcur_y;          // virtual cursor in game (display mode) pixels
static void post(uint32_t msg, uint32_t wp, uint32_t lp);
static void rel_motion(double gx, double gy);   /* relative motion in game pixels, the real-input path */
static uint32_t pos_lp(void);
static void script_pad(const char *kind, int x, int y, uint32_t age);   /* controller.h's scripted controller */
static void script_hud(const char *path);
static void script_hands_off(void);
static void parse_script(void)
{
    const char *e = getenv("DS_SCRIPT"); if (!e) return;
    char *s = strdup(e), *save, *tok = strtok_r(s, ";", &save);
    while (tok && nacts < 256) {
        Act *a = &acts[nacts]; char kind[8] = "", rest[600] = "";
        int ok = tok[0] == '@' ? sscanf(tok + 1, "%lf:%7[a-z]:%599[^\n]", &a->at, kind, rest) : sscanf(tok, "%u:%7[a-z]:%599[^\n]", &a->frame, kind, rest);
        if (tok[0] == '@') a->frame = 0xffffffffu;
        if (ok >= 2) {
            snprintf(a->kind, sizeof a->kind, "%s", kind);
            if (!strcmp(kind, "shot") || !strcmp(kind, "hud") || !strcmp(kind, "type") || !strcmp(kind, "peek")) snprintf(a->path, sizeof a->path, "%s", rest); else sscanf(rest, "%d,%d", &a->x, &a->y);
            nacts++;
        }
        tok = strtok_r(0, ";", &save);
    }
    free(s);
}
/* The game moves its own cursor by the distance of the OS cursor from the window centre each frame (then re-centres
 * it), so a scripted click is mouse motion: pin to the top-left corner, then move by the target offset in steps. */
static int mot_dx, mot_dy, mot_home;
static void motion_tick(void)
{
    uint32_t mw, mh; dsr_mode_size(&mw, &mh); int cx = (int)mw / 2, cy = (int)mh / 2, dx, dy;
    if (mot_home > 0) { mot_home--; dx = -cx; dy = -cy; }
    else if (mot_dx || mot_dy) {
        dx = mot_dx > cx - 1 ? cx - 1 : mot_dx < -(cx - 1) ? -(cx - 1) : mot_dx;
        dy = mot_dy > cy - 1 ? cy - 1 : mot_dy < -(cy - 1) ? -(cy - 1) : mot_dy;
        mot_dx -= dx; mot_dy -= dy;
    } else return;
    vcur_x = cx + dx; vcur_y = cy + dy; w32_set_cursor((int)vcur_x, (int)vcur_y);
    post(0x200, 0, ((uint32_t)(int)vcur_y << 16) | ((uint32_t)(int)vcur_x & 0xffff));
}
/* "type" action: each character as a keyDown/keyUp NSEvent sent to the window; {esc} {enter} {bs} for keys */
static void type_text(NSString *text);
static void slide_event(double x, double y, int first);
/* DS_CMDFILE=<path> (test mode): lines appended to the file while the game runs ("click:400,290", "type:Name",
 * "key:13", "shot:/tmp/a.png", ...) are carried out from the next frame on: for tests driven from outside.
 * "lag:100,20" sets the DP8_LAG simulator; "peek:7a05fc,a8,13" prints game memory: the dword at the first (hex) address, then each further offset added to the
 * previous value and read again (a pointer chain) */
static void cmdfile_poll(uint32_t fno)
{
    static const char *path; static off_t pos; static int init;
    if (!init) { init = 1; path = getenv("DS_CMDFILE"); }
    if (!path || fno % 3) return;
    FILE *f = fopen(path, "r"); if (!f) return;
    fseeko(f, pos, SEEK_SET); char line[700];
    while (nacts < 256 && fgets(line, sizeof line, f)) {
        size_t l = strlen(line); if (!l || line[l - 1] != '\n') break;       /* a line still being written */
        pos += (off_t)l; line[l - 1] = 0;
        Act *a = &acts[nacts]; char kind[8] = "", rest[600] = "";
        if (sscanf(line, "%7[a-z]:%599[^\n]", kind, rest) < 1 || !kind[0]) continue;
        memset(a, 0, sizeof *a); a->frame = fno + 1; snprintf(a->kind, sizeof a->kind, "%s", kind);
        if (!strcmp(kind, "shot") || !strcmp(kind, "hud") || !strcmp(kind, "type") || !strcmp(kind, "peek")) snprintf(a->path, sizeof a->path, "%s", rest); else sscanf(rest, "%d,%d", &a->x, &a->y);
        nacts++; fprintf(stderr, "DungeonSiegeNative: command %s\n", line);
    }
    fclose(f);
}
static const char *script_tick(uint32_t fno)       /* returns a screenshot path if one is due */
{
    const char *shot = 0;
    cmdfile_poll(fno);
    static double t0; double now = CACurrentMediaTime(); if (!t0) t0 = now;
    for (int k = 0; k < nacts; k++) if (acts[k].at > 0 && acts[k].frame == 0xffffffffu && now - t0 >= acts[k].at) acts[k].frame = fno;   /* timed steps start now */
    motion_tick();
    for (int k = 0; k < nacts; k++) {
        Act *a = &acts[k];
        if (!strcmp(a->kind, "click") || !strcmp(a->kind, "rclick")) {
            int r = a->kind[0] == 'r';
            if (fno == a->frame) { mot_home = 8; mot_dx = a->x; mot_dy = a->y; }
            if (fno == a->frame + 20) post(r ? 0x204 : 0x201, r ? 2 : 1, 0);
            if (fno == a->frame + 24) post(r ? 0x205 : 0x202, 0, 0);
        } else if (!strcmp(a->kind, "press")) {           /* press:x,y: the left button pressed and held (until a later click) */
            if (fno == a->frame) { mot_home = 8; mot_dx = a->x; mot_dy = a->y; }
            if (fno == a->frame + 20) post(0x201, 1, 0);
        } else if (!strcmp(a->kind, "move") && fno == a->frame) { mot_home = 8; mot_dx = a->x; mot_dy = a->y; }
        else if (!strcmp(a->kind, "rel") && fno >= a->frame && fno < a->frame + 60) { script_hands_off(); rel_motion(a->x / 60.0, a->y / 60.0); }   /* x,y over 60 frames, like a trackpad swipe */
        else if (!strcmp(a->kind, "key")) {
            if (fno == a->frame) { w32_keys[a->x & 0xff] = 0x80; post(0x100, (uint32_t)a->x, 1); }
            if (fno == a->frame + 3) { w32_keys[a->x & 0xff] = 0; post(0x101, (uint32_t)a->x, 0xc0000001u); }
        } else if (!strcmp(a->kind, "hold")) {            /* hold:vk,frames: a key held down (the modifier of a chord) */
            if (fno == a->frame) { w32_keys[a->x & 0xff] = 0x80; post(0x100, (uint32_t)a->x, 1); }
            if (fno == a->frame + (uint32_t)a->y) { w32_keys[a->x & 0xff] = 0; post(0x101, (uint32_t)a->x, 0xc0000001u); }
        } else if (!strcmp(a->kind, "shot") && fno == a->frame) shot = a->path;
        else if (!strcmp(a->kind, "hud") && fno == a->frame) script_hud(a->path);
        else if (!strncmp(a->kind, "stick", 5) || !strncmp(a->kind, "rstick", 6) || !strncmp(a->kind, "pad", 3) || !strcmp(a->kind, "unplug")) { if (fno >= a->frame) script_pad(a->kind, a->x, a->y, fno - a->frame); }
        else if (!strcmp(a->kind, "lag") && fno == a->frame) { void dp8_set_lag(int, int); dp8_set_lag(a->x, a->y); fprintf(stderr, "DungeonSiegeNative: lag %d ms, jitter %d ms\n", a->x, a->y); }
        else if (!strcmp(a->kind, "peek") && fno == a->frame) {
            extern uint8_t *G_MEM; char *e = a->path; uint32_t at = (uint32_t)strtoul(e, &e, 16), v = 0;
            for (;;) { if (at < 0x10000u) { v = 0; break; } memcpy(&v, G_MEM + at, 4); if (*e != ',') break; at = v + (uint32_t)strtoul(e + 1, &e, 16); }
            fprintf(stderr, "DungeonSiegeNative: peek %s = 0x%08x (byte 0x%02x)\n", a->path, v, v & 0xff);
        }
        else if (!strcmp(a->kind, "wheel") && fno >= a->frame && fno < a->frame + (uint32_t)abs(a->x)) post(0x20a, ((uint32_t)(int16_t)(a->x > 0 ? 120 : -120) << 16), pos_lp());   /* x notches */
        else if (!strcmp(a->kind, "scroll") && fno >= a->frame && fno < a->frame + 60) {   /* scroll:x,y: two fingers slid x points right, y forward over 60 frames, through the window's own handler */
            int first = fno == a->frame; double x = a->x / 60.0, y = a->y / 60.0;
            dispatch_async(dispatch_get_main_queue(), ^{ slide_event(x, y, first); });
        }
        else if (!strcmp(a->kind, "type") && fno == a->frame) {   /* real NSEvents through the window (keyboard path) */
            NSString *text = @(a->path);
            dispatch_async(dispatch_get_main_queue(), ^{ type_text(text); });
        }
    }
    return shot;
}

// ---------------------------------------------------------------- input
#include "../runtime/win32/pad.h"
typedef struct { uint8_t vk, scan, ext; } Key;
static Key keymap[128];
static void init_keymap(void)
{
    static const uint8_t t[][4] = {   // macOS keycode, VK, scan, extended
        {0x00,'A',0x1e,0},{0x01,'S',0x1f,0},{0x02,'D',0x20,0},{0x03,'F',0x21,0},{0x04,'H',0x23,0},{0x05,'G',0x22,0},{0x06,'Z',0x2c,0},
        {0x07,'X',0x2d,0},{0x08,'C',0x2e,0},{0x09,'V',0x2f,0},{0x0b,'B',0x30,0},{0x0c,'Q',0x10,0},{0x0d,'W',0x11,0},{0x0e,'E',0x12,0},
        {0x0f,'R',0x13,0},{0x10,'Y',0x15,0},{0x11,'T',0x14,0},{0x12,'1',0x02,0},{0x13,'2',0x03,0},{0x14,'3',0x04,0},{0x15,'4',0x05,0},
        {0x16,'6',0x07,0},{0x17,'5',0x06,0},{0x18,0xbb,0x0d,0},{0x19,'9',0x0a,0},{0x1a,'7',0x08,0},{0x1b,0xbd,0x0c,0},{0x1c,'8',0x09,0},
        {0x1d,'0',0x0b,0},{0x1e,0xdd,0x1b,0},{0x1f,'O',0x18,0},{0x20,'U',0x16,0},{0x21,0xdb,0x1a,0},{0x22,'I',0x17,0},{0x23,'P',0x19,0},
        {0x24,0x0d,0x1c,0},{0x25,'L',0x26,0},{0x26,'J',0x24,0},{0x27,0xde,0x28,0},{0x28,'K',0x25,0},{0x29,0xba,0x27,0},{0x2a,0xdc,0x2b,0},
        {0x2b,0xbc,0x33,0},{0x2c,0xbf,0x35,0},{0x2d,'N',0x31,0},{0x2e,'M',0x32,0},{0x2f,0xbe,0x34,0},{0x30,0x09,0x0f,0},{0x31,0x20,0x39,0},
        {0x32,0xc0,0x29,0},{0x33,0x08,0x0e,0},{0x35,0x1b,0x01,0},{0x38,0x10,0x2a,0},{0x39,0x14,0x3a,0},{0x3a,0x12,0x38,0},{0x3b,0x11,0x1d,0},
        {0x3c,0x10,0x36,0},{0x3d,0x12,0x38,1},{0x3e,0x11,0x1d,1},{0x7a,0x70,0x3b,0},{0x78,0x71,0x3c,0},{0x63,0x72,0x3d,0},{0x76,0x73,0x3e,0},
        {0x60,0x74,0x3f,0},{0x61,0x75,0x40,0},{0x62,0x76,0x41,0},{0x64,0x77,0x42,0},{0x65,0x78,0x43,0},{0x6d,0x79,0x44,0},{0x67,0x7a,0x57,0},
        {0x6f,0x7b,0x58,0},{0x73,0x24,0x47,1},{0x74,0x21,0x49,1},{0x75,0x2e,0x53,1},{0x77,0x23,0x4f,1},{0x79,0x22,0x51,1},{0x7b,0x25,0x4b,1},
        {0x7c,0x27,0x4d,1},{0x7d,0x28,0x50,1},{0x7e,0x26,0x48,1},{0x52,0x60,0x52,0},{0x53,0x61,0x4f,0},{0x54,0x62,0x50,0},{0x55,0x63,0x51,0},
        {0x56,0x64,0x4b,0},{0x57,0x65,0x4c,0},{0x58,0x66,0x4d,0},{0x59,0x67,0x47,0},{0x5b,0x68,0x48,0},{0x5c,0x69,0x49,0},{0x41,0x6e,0x53,0},
        {0x43,0x6a,0x37,0},{0x45,0x6b,0x4e,0},{0x4e,0x6d,0x4a,0},{0x4b,0x6f,0x35,1},{0x4c,0x0d,0x1c,1}};
    for (size_t k = 0; k < sizeof t / sizeof *t; k++) { keymap[t[k][0]].vk = t[k][1]; keymap[t[k][0]].scan = t[k][2]; keymap[t[k][0]].ext = t[k][3]; }
}
static uint32_t buttons;               // MK_ flags
static void post(uint32_t msg, uint32_t wp, uint32_t lp) { if (game_hwnd) w32_post(w32_window_tid(game_hwnd), game_hwnd, msg, wp, lp); }
static uint32_t mk(void)
{
    NSEventModifierFlags f = NSEvent.modifierFlags;
    return buttons | ((f & NSEventModifierFlagShift) ? 4 : 0) | ((f & NSEventModifierFlagControl) ? 8 : 0);
}
void w32_move_cursor(int dx, int dy, int w, int h, int *ox, int *oy); void w32_get_cursor(int *x, int *y);
void w32_camera_turn(double points);          /* two fingers slid sideways, + to the right (runtime/win32/hooks.c) */
static uint32_t pos_lp(void) { int x, y; w32_get_cursor(&x, &y); return ((uint32_t)y << 16) | ((uint32_t)x & 0xffff); }
static void key_event(uint16_t code, int down, int repeat)
{
    if (code >= 128 || !keymap[code].vk) return;
    Key k = keymap[code]; int alt = (NSEvent.modifierFlags & NSEventModifierFlagOption) != 0;
    uint32_t prev = (w32_keys[k.vk] & 0x80) ? 1 : 0;
    w32_keys[k.vk] = down ? (uint8_t)(0x80 | ((w32_keys[k.vk] & 1) ^ (repeat ? 0 : 1))) : (uint8_t)(w32_keys[k.vk] & 1);
    if (k.vk == 0x10) w32_keys[code == 0x3c ? 0xa1 : 0xa0] = w32_keys[0x10];
    if (k.vk == 0x11) w32_keys[k.ext ? 0xa3 : 0xa2] = w32_keys[0x11];
    if (k.vk == 0x12) w32_keys[k.ext ? 0xa5 : 0xa4] = w32_keys[0x12];
    uint32_t lp = 1u | ((uint32_t)k.scan << 16) | ((uint32_t)k.ext << 24) | (prev << 30) | (down ? 0 : 0x80000000u);
    int sys = alt || k.vk == 0x12;
    post(down ? (sys ? 0x104u : 0x100u) : (sys ? 0x105u : 0x101u), k.vk, lp);
}

/* A borderless window cannot become the key window by default, so it would get no keyboard events (only the mouse,
 * which goes to the window under the pointer). */
/* The full-screen window's frame. AppKit asks a full-screen window for it through these four (private) methods, and
 * the same answer from all of them keeps it across hiding and showing the app too. The launcher's Notch row: around
 * (DS_NOTCH=around) the whole display, the camera housing over the picture's top centre; otherwise the area below it
 * (AppKit would move this borderless window below the notch without making it shorter, its bottom off the screen). */
static int notch_around(void) { static int v = -1; if (v < 0) v = getenv("DS_NOTCH") && !strcmp(getenv("DS_NOTCH"), "around"); return v; }
/* macOS full screen keeps a window below the camera housing whatever it asks for, so around the notch the game is a
 * screen-sized borderless window instead (the Dock and menu bar hidden while it is in front) */
static int borderless(void) { return getenv("DS_BORDERLESS") || notch_around(); }
@interface GameWindow : NSWindow @end
@implementation GameWindow
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
- (NSRect)constrainFrameRect:(NSRect)r toScreen:(NSScreen *)sc { return borderless() ? r : [super constrainFrameRect:r toScreen:sc]; }   /* over the menu bar and notch */
- (NSRect)gameFrame
{
    NSRect f = (self.screen ?: NSScreen.mainScreen).frame;
    if (@available(macOS 12.0, *)) if (!notch_around()) f.size.height -= (self.screen ?: NSScreen.mainScreen).safeAreaInsets.top;
    return f;
}
- (NSRect)_frameForFullScreenMode { return self.gameFrame; }
- (NSRect)_tileFrameForFullScreen { return self.gameFrame; }
- (NSRect)_fullScreenTileFrame { return self.gameFrame; }
- (NSRect)_visibleTileFrameForFullScreen { return self.gameFrame; }
@end
@interface GameView : NSView @end
@implementation GameView
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)wantsUpdateLayer { return YES; }
- (CALayer *)makeBackingLayer { return layer; }
- (void)moved:(NSEvent *)e
{
    /* Relative motion, applied to the game's cursor: the game reads it every frame, moves its own pointer by the
     * distance from the window centre and re-centres it (SetCursorPos). One scale for both axes: the picture is
     * shown aspect-correct (the 800x600 menus with bars at the sides). */
    uint32_t mw, mh; dsr_mode_size(&mw, &mh);
    double s = fmax(mw / self.bounds.size.width, mh / self.bounds.size.height);
    if (fabs(e.deltaX) + fabs(e.deltaY) > 2) pad_state.hands = 0;     /* the mouse is being used, not the controller */
    rel_motion(e.deltaX * s, e.deltaY * s);
}
- (void)mouseMoved:(NSEvent *)e { [self moved:e]; }
@end
static void rel_motion(double gx, double gy)
{
    static double fx, fy; fx += gx; fy += gy;
    int dx = (int)fx, dy = (int)fy; fx -= dx; fy -= dy;
    if (!dx && !dy) return;
    uint32_t mw, mh; dsr_mode_size(&mw, &mh);
    int x, y; w32_move_cursor(dx, dy, (int)mw, (int)mh, &x, &y); vcur_x = x; vcur_y = y;
    post(0x200, mk(), pos_lp());
}
@implementation GameView (Drag)
- (void)mouseDragged:(NSEvent *)e { [self moved:e]; }
- (void)rightMouseDragged:(NSEvent *)e { [self moved:e]; }
- (void)otherMouseDragged:(NSEvent *)e { [self moved:e]; }
- (void)mouseDown:(NSEvent *)e { pad_state.hands = 0; buttons |= 1; w32_keys[1] = 0x80; post(e.clickCount == 2 ? 0x203 : 0x201, mk(), pos_lp()); }
- (void)mouseUp:(NSEvent *)e { buttons &= ~1u; w32_keys[1] = 0; post(0x202, mk(), pos_lp()); }
- (void)rightMouseDown:(NSEvent *)e { pad_state.hands = 0; buttons |= 2; w32_keys[2] = 0x80; post(e.clickCount == 2 ? 0x206 : 0x204, mk(), pos_lp()); }
- (void)rightMouseUp:(NSEvent *)e { buttons &= ~2u; w32_keys[2] = 0; post(0x205, mk(), pos_lp()); }
- (void)otherMouseDown:(NSEvent *)e { buttons |= 0x10; w32_keys[4] = 0x80; post(0x207, mk(), pos_lp()); }
- (void)otherMouseUp:(NSEvent *)e { buttons &= ~0x10u; w32_keys[4] = 0; post(0x208, mk(), pos_lp()); }
- (void)scrollWheel:(NSEvent *)e
{
    double dy = e.scrollingDeltaY;
    if (e.phase != NSEventPhaseNone || e.momentumPhase != NSEventPhaseNone) {   /* fingers on a trackpad or Magic Mouse; a mouse wheel only zooms */
        static TwoFinger slide; double dx = e.directionInvertedFromDevice ? e.scrollingDeltaX : -e.scrollingDeltaX;   /* + = fingers to the right, whatever the scroll direction setting */
        int way = two_finger(&slide, (e.phase & (NSEventPhaseBegan | NSEventPhaseMayBegin)) != 0, &dx, &dy);
        if (way == TF_TURN && e.momentumPhase == NSEventPhaseNone) w32_camera_turn(dx);   /* the turn ends with the fingers */
        if (way != TF_ZOOM) return;
    }
    static double acc; acc += e.hasPreciseScrollingDeltas ? dy / 10.0 : dy;
    while (acc >= 1 || acc <= -1) { int d = acc > 0 ? 1 : -1; acc -= d; post(0x20a, ((uint32_t)(int16_t)(120 * d) << 16) | mk(), pos_lp()); }
}
- (void)keyDown:(NSEvent *)e
{
    if (e.modifierFlags & NSEventModifierFlagCommand) { [super keyDown:e]; return; }
    NSString *s = e.characters;
    if (pad_hud.make.open) {                                              // a character is being made: this is its name
        for (NSUInteger k = 0; k < s.length; k++) {
            uint16_t w = [s characterAtIndex:k]; uint8_t b = 0;
            if (w >= NSUpArrowFunctionKey && w <= NSRightArrowFunctionKey) b = (uint8_t)(w - NSUpArrowFunctionKey + 1); else if (w == 127) b = 8; else if (w == 3 || w == 13) b = 13; else if (w != 27 && w < 32) continue; else if (w32_wide_to_mb(1252, &w, 1, &b, 1) != 1) continue;
            pad_state.typed[pad_state.typed_n % sizeof pad_state.typed] = b; pad_state.typed_n++;
        }
        return;
    }
    key_event(e.keyCode, 1, e.ARepeat);
    for (NSUInteger k = 0; k < s.length; k++) {
        unichar ch = [s characterAtIndex:k]; uint8_t b; uint16_t w = ch;
        if (ch >= 0xf700) continue;                                   // function keys
        if (w32_wide_to_mb(1252, &w, 1, &b, 1) == 1) post(0x102, b, 1);
    }
}
- (void)keyUp:(NSEvent *)e { key_event(e.keyCode, 0, 0); }
- (void)flagsChanged:(NSEvent *)e
{
    static const struct { uint16_t code; NSEventModifierFlags flag; } mods[] = {
        {0x38, NSEventModifierFlagShift}, {0x3c, NSEventModifierFlagShift}, {0x3b, NSEventModifierFlagControl}, {0x3e, NSEventModifierFlagControl},
        {0x3a, NSEventModifierFlagOption}, {0x3d, NSEventModifierFlagOption}, {0x39, NSEventModifierFlagCapsLock}};
    for (size_t k = 0; k < sizeof mods / sizeof *mods; k++) if (mods[k].code == e.keyCode)
        key_event(e.keyCode, (e.modifierFlags & mods[k].flag) != 0, 0);
}
@end

#include "controller.h"
#include "pad_hud.h"
static void script_hands_off(void) { pad_state.hands = 0; }
static void script_hud(const char *path) { NSString *p = @(path); dispatch_async(dispatch_get_main_queue(), ^{ hud_shot(win.contentView, p.UTF8String); }); }
/* stick:x,y and rstick:x,y in percent, held until the next one; pad:buttons,frames; with b, c or d after the word: another controller */
static void script_pad(const char *kind, int x, int y, uint32_t age)
{
    size_t n = strlen(kind); int k = n > 3 && kind[n - 1] >= 'b' && kind[n - 1] <= 'd' && strcmp(kind, "pad") ? kind[n - 1] - 'a' : 0;
    if (!strcmp(kind, "unplug")) { if (!age && x >= 1 && x <= PLAYERS) pad_unplug(x - 1); return; }
    if (!strncmp(kind, "pad", 3)) {
        if (!age) { pad_test(k); test_in[k].pad |= (uint32_t)x; }
        if (age == (uint32_t)(y > 0 ? y : 6)) test_in[k].pad &= ~(uint32_t)x;
    } else if (!age) {
        pad_test(k);
        if (*kind == 'r') { test_in[k].rx = x / 100.0f; test_in[k].ry = y / 100.0f; } else { test_in[k].lx = x / 100.0f; test_in[k].ly = y / 100.0f; }
    }
}

// ---------------------------------------------------------------- window + capture
static void capture(int on)
{
    static int captured;
    if (test_mode) return;
    if (on == captured) return;
    captured = on;
    if (on) { [NSCursor hide]; CGAssociateMouseAndMouseCursorPosition(false); }
    else { CGAssociateMouseAndMouseCursorPosition(true); [NSCursor unhide]; }
}
/* The game runs in macOS full screen (a Space of its own), which is what turns on Game Mode (the CPU and GPU kept for
 * the game, Bluetooth latency halved) for an app that declares itself a game (install.sh: Info.plist). On a Mac with a
 * notch a full-screen window sits below the camera housing, so the screen size given to the game leaves that band out. */
static void enter_fullscreen(void) { if (win && !(win.styleMask & NSWindowStyleMaskFullScreen)) [win toggleFullScreen:nil]; }
static void leave_fullscreen(void) { if (win && (win.styleMask & NSWindowStyleMaskFullScreen)) [win toggleFullScreen:nil]; }
/* The launch window goes once the window server has the game's window on screen (launcher.m says why it stays). */
static int window_shown;                                              /* main thread */
void ds_launcher_dismiss(void);
static int on_screen(void)
{
    if (!win || win.windowNumber <= 0) return 0;
    NSArray *l = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionIncludingWindow, (CGWindowID)win.windowNumber));
    return [[l.firstObject objectForKey:(id)kCGWindowIsOnscreen] boolValue];
}
static void window_check(void)
{
    static int pending;
    if (test_mode || window_shown || pending || !win.visible) return;
    if (!on_screen()) {
        pending = 1;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ pending = 0; window_check(); });
        return;
    }
    window_shown = 1; ds_launcher_dismiss();
    if (NSApp.active) { [win makeKeyWindow]; capture(1); }
    if (!borderless()) enter_fullscreen();
}
static void window_created(uint32_t hwnd, int x, int y, int w, int h, uint32_t style)
{
    (void)x; (void)y; (void)w; (void)h; (void)style;
    if (game_hwnd) return;                                            // the game has one top-level window
    game_hwnd = hwnd;
    dispatch_async(dispatch_get_main_queue(), ^{
        NSRect f = NSScreen.mainScreen.frame;
        NSWindowStyleMask sm = NSWindowStyleMaskBorderless;
        if (test_mode) { f = NSMakeRect(80, 80, 960, 620); sm = NSWindowStyleMaskTitled | NSWindowStyleMaskMiniaturizable; }
        win = [[GameWindow alloc] initWithContentRect:f styleMask:sm backing:NSBackingStoreBuffered defer:NO];
        win.releasedWhenClosed = NO;   /* ARC owns it (AppKit's default releases a closed window once more) */
        win.restorable = NO;
        f.origin = NSZeroPoint;
        win.title = @"Dungeon Siege"; win.backgroundColor = NSColor.blackColor; win.acceptsMouseMovedEvents = YES;
        GameView *v = [[GameView alloc] initWithFrame:f]; v.wantsLayer = YES;
        win.contentView = v; [win makeFirstResponder:v]; if (controller_on()) hud_start(v);
        win.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
        [win setLevel:NSNormalWindowLevel];
    });
}
static void window_changed(uint32_t hwnd, int x, int y, int w, int h, int visible)
{
    (void)x; (void)y; (void)w; (void)h;
    if (hwnd != game_hwnd) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (!win) return;
        if (visible && !win.visible) {
            if (test_mode) [win orderBack:nil];
            else {
                [win makeKeyAndOrderFront:nil]; [NSApp activateIgnoringOtherApps:YES]; window_shown = 0;
                if (borderless()) {   /* a screen-sized window, the Dock and menu bar hidden: around the notch, or DS_BORDERLESS */
                    [NSApp setPresentationOptions:NSApplicationPresentationHideDock | NSApplicationPresentationHideMenuBar];
                    [win setFrame:(win.screen ?: NSScreen.mainScreen).frame display:YES];
                }
                window_check();                                       /* (then full screen, and the mouse) */
            }
        }
        else if (!visible && win.visible) { leave_fullscreen(); [win orderOut:nil]; capture(0); }
    });
}

/* The game's resolution lives in DungeonSiege.ini (width/height at the top, before any [section]). With none set, use
 * this screen's size (in points); DS_RESOLUTION=WxH sets it explicitly. The 800x600 front-end
 * menus are fixed by the game and shown with bars at the sides. */
static void ensure_resolution(const char *drive_c)
{
    char dir[1200], path[1300];
    const char *exp = getenv("DS_EXPANSION");      /* Legends of Aranna has its own settings and saves (runtime/win32/core.c) */
    snprintf(dir, sizeof dir, "%s/Users/player/Documents/Dungeon Siege%s", drive_c, exp && *exp ? " LOA" : "");
    if (exp && *exp) {                             /* this port's earlier place for the expansion's folder: moved once */
        char old[1300]; snprintf(old, sizeof old, "%s/Users/player/Documents/Legends of Aranna/Dungeon Siege", drive_c);
        struct stat st; if (!stat(old, &st) && stat(dir, &st)) { rename(old, dir); *strrchr(old, '/') = 0; rmdir(old); }
    }
    snprintf(path, sizeof path, "%s/DungeonSiege.ini", dir);
    int w = w32_screen_w, h = w32_screen_h, force = 0;
    const char *r = getenv("DS_RESOLUTION");
    if (r && sscanf(r, "%dx%d", &w, &h) == 2 && w >= 640 && h >= 480) force = 1; else { w = w32_screen_w; h = w32_screen_h; }
    NSString *text = [NSString stringWithContentsOfFile:@(path) encoding:NSISOLatin1StringEncoding error:nil] ?: @"";
    NSMutableArray<NSString *> *lines = [[text componentsSeparatedByString:@"\n"] mutableCopy];
    if (lines.count && [lines.lastObject isEqualToString:@""]) [lines removeLastObject];
    int has_w = 0, has_h = 0, has_bpp = 0, top = 1;
    for (NSUInteger k = 0; k < lines.count; k++) {
        NSString *t = [lines[k] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        if ([t hasPrefix:@"["]) top = 0;
        if (!top) continue;
        NSString *key = [[t componentsSeparatedByString:@"="].firstObject stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet].lowercaseString;
        if ([key isEqualToString:@"width"]) { has_w = 1; if (force) lines[k] = [NSString stringWithFormat:@"width = %d", w]; }
        if ([key isEqualToString:@"height"]) { has_h = 1; if (force) lines[k] = [NSString stringWithFormat:@"height = %d", h]; }
        if ([key isEqualToString:@"bpp"]) has_bpp = 1;
    }
    if (has_w && has_h && !force) return;
    NSMutableArray<NSString *> *add = [NSMutableArray array];
    if (!has_w) [add addObject:[NSString stringWithFormat:@"width = %d", w]];
    if (!has_h) [add addObject:[NSString stringWithFormat:@"height = %d", h]];
    if (!has_bpp) [add addObject:@"bpp = 32"];
    [lines insertObjects:add atIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, add.count)]];
    [[NSFileManager defaultManager] createDirectoryAtPath:@(dir) withIntermediateDirectories:YES attributes:nil error:nil];
    [[[lines componentsJoinedByString:@"\n"] stringByAppendingString:@"\n"] writeToFile:@(path) atomically:YES encoding:NSISOLatin1StringEncoding error:nil];
    fprintf(stderr, "DungeonSiegeNative: resolution %dx%d (%s)\n", w, h, path);
}

/* "scroll" action: one step of a two-finger slide as the trackpad reports it, handed to the game's view (nowhere else) */
static void slide_event(double x, double y, int first)
{
    static double fx, fy; if (first) fx = fy = 0;
    fx += x; fy += y; int dx = (int)fx, dy = (int)fy; fx -= dx; fy -= dy;
    for (int flip = 0; flip < 2; flip++) {
        CGEventRef g = CGEventCreateScrollWheelEvent(NULL, kCGScrollEventUnitPixel, 2, dy, flip ? -dx : dx); if (!g) return;
        CGEventSetIntegerValueField(g, kCGScrollWheelEventIsContinuous, 1);
        CGEventSetIntegerValueField(g, kCGScrollWheelEventScrollPhase, first ? kCGScrollPhaseBegan : kCGScrollPhaseChanged);
        NSEvent *e = [NSEvent eventWithCGEvent:g]; CFRelease(g);
        if (e.directionInvertedFromDevice != !flip) continue;          /* x is where the fingers go: turned round without "natural" scrolling */
        [win.contentView scrollWheel:e]; return;
    }
}
static void type_text(NSString *text)
{
    static const struct { unichar ch; uint16_t code; } letters[] = {{'a',0},{'s',1},{'d',2},{'f',3},{'h',4},{'g',5},{'z',6},{'x',7},{'c',8},{'v',9},
        {'b',11},{'q',12},{'w',13},{'e',14},{'r',15},{'y',16},{'t',17},{'1',18},{'2',19},{'3',20},{'4',21},{'6',22},{'5',23},{'9',25},{'7',26},
        {'8',28},{'0',29},{'o',31},{'u',32},{'i',34},{'p',35},{'l',37},{'j',38},{'k',40},{'n',45},{'m',46},{' ',49},
        {'.',47},{',',43},{'-',27},{'=',24},{'/',44},{';',41},{'\'',39}};
    void (^send)(NSString *, uint16_t) = ^(NSString *chars, uint16_t code) {
        for (int up = 0; up < 2; up++) {
            NSEvent *ev = [NSEvent keyEventWithType:up ? NSEventTypeKeyUp : NSEventTypeKeyDown location:NSZeroPoint modifierFlags:0 timestamp:0
                                       windowNumber:win.windowNumber context:nil characters:chars charactersIgnoringModifiers:chars isARepeat:NO keyCode:code];
            [win sendEvent:ev];
        }
    };
    for (NSUInteger k = 0; k < text.length; k++) {
        if ([[text substringFromIndex:k] hasPrefix:@"{esc}"]) { send(@"\x1b", 0x35); k += 4; continue; }
        if ([[text substringFromIndex:k] hasPrefix:@"{enter}"]) { send(@"\r", 0x24); k += 6; continue; }
        if ([[text substringFromIndex:k] hasPrefix:@"{bs}"]) { send(@"\x7f", 0x33); k += 3; continue; }
        unichar ch = [text characterAtIndex:k], lo = (unichar)tolower(ch); uint16_t code = 0xffff;
        for (size_t j = 0; j < sizeof letters / sizeof *letters; j++) if (letters[j].ch == lo) code = letters[j].code;
        if (code != 0xffff) send([NSString stringWithCharacters:&ch length:1], code);
    }
}

@interface AppDelegate : NSObject <NSApplicationDelegate> @end
@implementation AppDelegate
- (void)applicationDidBecomeActive:(NSNotification *)n { (void)n; if (test_mode) return; if (window_shown && win.visible) capture(1); post(0x1c, 1, 0); }
- (void)applicationDidResignActive:(NSNotification *)n { (void)n; if (test_mode) return; capture(0); post(0x1c, 0, 0); }
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)s { (void)s; return NSTerminateNow; }
@end

/* A message box of the game's (runtime/win32/user32.c), on the main thread while the game's thread waits. `flags` are
 * Windows' MB_*; the answer is the button's ID. A failed check offers Abort, Retry (a debugger) and Ignore there: here
 * Continue and Quit. */
static uint32_t message_box(const uint16_t *title, const uint16_t *text, uint32_t flags)
{
    static const struct { NSString *__unsafe_unretained name[3]; uint8_t id[3]; } kinds[6] = {
        {{@"OK"}, {1}}, {{@"OK", @"Cancel"}, {1, 2}}, {{@"Continue", @"Quit Dungeon Siege"}, {5, 3}},
        {{@"Yes", @"No", @"Cancel"}, {6, 7, 2}}, {{@"Yes", @"No"}, {6, 7}}, {{@"Try Again", @"Cancel"}, {4, 2}}};
    uint32_t kind = (flags & 15) < 6 ? flags & 15 : 0; __block uint32_t answer = 0;
    NSString *(^str)(const uint16_t *) = ^NSString *(const uint16_t *w) { size_t n = 0; while (w[n]) n++; return [NSString stringWithCharacters:w length:n] ?: @""; };
    NSString *t = str(title), *m = str(text);
    if (kind == 2) m = [NSString stringWithFormat:@"One of the game's own checks failed. You can go on playing; save under a new name to be safe.\n\n%@", m];
    if (test_mode) {                               /* never on screen in a test: DS_BOX_ANSWER=<button, from 1> picks one */
        const char *e = getenv("DS_BOX_ANSWER"); int k = e ? atoi(e) - 1 : 0;
        fprintf(stderr, "DungeonSiegeNative: box \"%s\" [%s | %s]: %s\n", t.UTF8String, kinds[kind].name[0].UTF8String, kinds[kind].name[1].UTF8String ?: "", m.UTF8String);
        return kinds[kind].id[k >= 0 && k < 3 && kinds[kind].id[k] ? k : 0];
    }
    dispatch_sync(dispatch_get_main_queue(), ^{
        int was = win.keyWindow && NSApp.active; capture(0);
        NSAlert *al = [NSAlert new]; al.messageText = t.length ? t : @"Dungeon Siege"; al.informativeText = m;
        al.alertStyle = (flags & 0xf0) == 0x10 ? NSAlertStyleCritical : (flags & 0xf0) == 0x40 ? NSAlertStyleInformational : NSAlertStyleWarning;
        for (int k = 0; k < 3 && kinds[kind].id[k]; k++) [al addButtonWithTitle:kinds[kind].name[k]];
        [NSApp activateIgnoringOtherApps:YES];
        NSInteger r = [al runModal] - NSAlertFirstButtonReturn;
        answer = kinds[kind].id[r >= 0 && r < 3 && kinds[kind].id[r] ? r : 0];
        if (win.visible) { [win makeKeyWindow]; if (was) capture(1); }
    });
    return answer;
}

/* After a crash: say so, and offer the report (not in test mode). */
static void show_report_alert_plain(NSString *title, NSString *path)
{
    NSAlert *al = [NSAlert new]; al.alertStyle = NSAlertStyleWarning; al.messageText = title;
    al.informativeText = [NSString stringWithFormat:@"A report was saved:\n%@\n\nIt says what the game was doing, so the problem can be found and fixed.", path];
    [al addButtonWithTitle:@"Show Report"]; [al addButtonWithTitle:@"OK"];
    [NSApp activateIgnoringOtherApps:YES];
    if ([al runModal] == NSAlertFirstButtonReturn) [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[[NSURL fileURLWithPath:path]]];
}
#define CRASHLOG_GAME @"Dungeon Siege"
#define CRASHLOG_REPO @"Joshspeakman/dungeon-siege-macos"
#define CRASHLOG_ID @"dungeon-siege"
#define CRASHLOG_RELAY @""   /* the report service's address (recomp/crash-relay/README.md); empty: Send report opens the GitHub page */
#define CRASHLOG_OPTIONS @[@"resolution", @"interfaceSize", @"frameRate", @"notch"]
#include "crash_log.m"   /* the crash log (launcher option "Keep a crash log"): show_report_alert */
/* The Dungeon Siege Benchmark (the launch window's Game: Benchmark, DS_BENCHMARK=1): the game writes each frame's time to
 * Logs/fps.log; after the run it is kept in <data>/Benchmarks with a summary (average, median, 1% low, worst frame) and
 * the settings it ran with. */
static char bench_data[1024];
static NSString *bench_log(void) { return [NSString stringWithFormat:@"%s/drive_c/Users/player/Documents/Dungeon Siege/Logs/fps.log", bench_data]; }
static NSString *bench_finish(NSString **summary)
{
    NSString *log = [NSString stringWithContentsOfFile:bench_log() encoding:NSISOLatin1StringEncoding error:nil];
    if (!log) { *summary = @"The benchmark didn't finish, so there are no results (Escape ends a run early)."; return nil; }
    NSMutableArray<NSNumber *> *dt = [NSMutableArray array]; int rules = 0;
    for (NSString *line in [log componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet]) {
        NSString *t = [line stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        if ([t hasPrefix:@"-----------"]) { rules++; continue; }
        if (rules >= 2 && t.length && t.doubleValue > 0) [dt addObject:@(t.doubleValue)];
    }
    if (dt.count < 100) { *summary = @"The benchmark didn't finish, so there are no results (Escape ends a run early)."; return nil; }
    double total = 0, worst = 0; for (NSNumber *n in dt) { total += n.doubleValue; if (n.doubleValue > worst) worst = n.doubleValue; }
    NSArray<NSNumber *> *s = [dt sortedArrayUsingSelector:@selector(compare:)];
    double median = s[s.count / 2].doubleValue, p99 = s[(NSUInteger)((double)s.count * 0.99)].doubleValue;
    const char *res = getenv("DS_RESOLUTION"), *dist = getenv("DS_DRAW_DISTANCE"), *shd = getenv("DS_SHADOW_RESOLUTION"), *edg = getenv("DSR_SHADOW_FILTER");
    NSString *gpu = MTLCreateSystemDefaultDevice().name ?: @"?";
    *summary = [NSString stringWithFormat:@"Average %.1f fps, median %.1f fps, 1%% low %.1f fps, worst frame %.1f ms\n%lu frames in %.1f s",
                dt.count / total, 1 / median, 1 / p99, worst * 1000, (unsigned long)dt.count, total];
    NSString *settings = [NSString stringWithFormat:@"GPU %@; resolution %s; view distance %s%%; shadow detail %s, edges %s; no frame cap or vertical sync; build %s",
                          gpu, res ? res : "default", dist ? dist : "100", shd ? shd : "original", edg ? edg : "original", DS_BUILD];
    NSString *dir = [NSString stringWithFormat:@"%s/Benchmarks", bench_data];
    [NSFileManager.defaultManager createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
    NSDateFormatter *f = [NSDateFormatter new]; f.dateFormat = @"yyyy-MM-dd HH.mm.ss";
    NSString *path = [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"Benchmark %@.txt", [f stringFromDate:NSDate.date]]];
    [[NSString stringWithFormat:@"Dungeon Siege Benchmark\n%@\n%@\n\n%@", *summary, settings, log] writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:nil];
    [NSFileManager.defaultManager removeItemAtPath:bench_log() error:nil];   /* the game appends: the next run starts clean */
    return path;
}
static void game_ended(const char *msg, uint32_t code)
{
    fprintf(stderr, "DungeonSiegeNative: game ended: %s\n", msg);
    game_running = 0;
    const char *rp = !strncmp(msg, "fault", 5) ? w32_crash_last_path() : crashlog_unreported(msg);
    NSString *path = rp ? @(rp) : nil, *bsum = nil, *bpath = nil;
    if (bench_data[0] && !path) { NSString *s = nil; bpath = bench_finish(&s); bsum = s; fprintf(stderr, "DungeonSiegeNative: benchmark: %s%s%s\n", bsum.UTF8String, bpath ? "\n  saved to " : "", bpath ? bpath.UTF8String : ""); }
    dispatch_async(dispatch_get_main_queue(), ^{
        capture(0);
        if (path && !test_mode) {
            leave_fullscreen(); [win orderOut:nil]; [NSApp setPresentationOptions:NSApplicationPresentationDefault];
            show_report_alert(@"Dungeon Siege stopped unexpectedly.", path);
        }
        if (bsum && !test_mode) {
            leave_fullscreen(); [win orderOut:nil]; [NSApp setPresentationOptions:NSApplicationPresentationDefault];
            NSAlert *al = [NSAlert new]; al.messageText = bpath ? @"Benchmark finished" : @"Benchmark not completed"; al.informativeText = bsum;
            if (bpath) [al addButtonWithTitle:@"Show Results"];
            [al addButtonWithTitle:@"OK"]; [NSApp activateIgnoringOtherApps:YES];
            if ([al runModal] == NSAlertFirstButtonReturn && bpath) [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[[NSURL fileURLWithPath:bpath]]];
        }
        exit((int)code);
    });
}
static void *game_thread(void *arg)
{
    (void)arg; char msg[256];
    uint32_t code = w32_run(msg, sizeof msg);
    game_ended(msg, code);
    return 0;
}
/* The game's code failed on one of its threads (user32.c, "Exception Detected!"): it ends here, with its report. */
static void game_over(uint32_t code)
{
    w32_crash_modal(1);
    char msg[64]; snprintf(msg, sizeof msg, "exit %u", code); game_ended(msg, code);
}
/* A report from the last session that nobody has seen yet (a crash, or a hang the user had to force-quit). */
static void report_from_last_session(const char *data)
{
    NSString *dir = [NSString stringWithFormat:@"%s/CrashReports", data], *newest = nil;   /* (this build's, not yet shown: crash_log.m) */
    for (NSString *f in [[NSFileManager defaultManager] contentsOfDirectoryAtPath:dir error:nil])
        if (([f hasPrefix:@"crash-"] || ([f hasPrefix:@"hang-"] && ![f hasPrefix:@"hang-recovered-"])) && (!newest || [f compare:newest] == NSOrderedDescending) &&
            !crashlog_shown(dir, f) && crashlog_ours([dir stringByAppendingPathComponent:f], @(DS_BUILD))) newest = f;
    if (!newest) return;
    crashlog_mark_shown(dir, newest);
    show_report_alert([newest hasPrefix:@"hang-"] ? @"Last time, Dungeon Siege stopped responding." : @"Last time, Dungeon Siege stopped unexpectedly.",
                      [dir stringByAppendingPathComponent:newest]);
}
static void on_objc_exception(NSException *e)
{
    char r[400]; snprintf(r, sizeof r, "The macOS side of the program raised an Objective-C exception: %s: %s.", e.name.UTF8String, e.reason.UTF8String ?: "");
    w32_crash_report("crash", r, 0, 0);
}

/* Opened from Finder (no arguments): the app's own settings, written by install.sh in Contents/Resources/launch.plist
 * (game folder, data folder, log name, updater), do what the generated launcher script does. The executable has to be
 * this binary, not a script: macOS only recognises a game, and so only turns on Game Mode, for a bundle whose
 * executable is the program itself. DS_GAME_DIR and DS_NATIVE_DATA still override the folders. */
static int bundle_launch(const char *argv0, const char **exe, const char **game, const char **data)
{
    NSString *bin = [@(argv0) stringByDeletingLastPathComponent], *res = [bin stringByAppendingPathComponent:@"../Resources"].stringByStandardizingPath;
    NSDictionary *cfg = [NSDictionary dictionaryWithContentsOfFile:[res stringByAppendingPathComponent:@"launch.plist"]];
    if (!cfg[@"game"] || !cfg[@"data"]) return 0;
    NSString *g = getenv("DS_GAME_DIR") ? @(getenv("DS_GAME_DIR")) : cfg[@"game"], *d = getenv("DS_NATIVE_DATA") ? @(getenv("DS_NATIVE_DATA")) : cfg[@"data"];
    NSFileManager *fm = NSFileManager.defaultManager;
    [fm createDirectoryAtPath:[d stringByAppendingPathComponent:@"drive_c/Users/player/Documents"] withIntermediateDirectories:YES attributes:nil error:nil];
    NSString *log = [d stringByAppendingPathComponent:[cfg[@"log"] ?: @"DungeonSiegeNative" stringByAppendingString:@".log"]];
    if ([[fm attributesOfItemAtPath:log error:nil] fileSize] > 5000000) {                        /* keep the log small: previous one as .old */
        NSString *old = [[log stringByDeletingPathExtension] stringByAppendingString:@".old.log"];
        [fm removeItemAtPath:old error:nil]; [fm moveItemAtPath:log toPath:old error:nil];
    }
    freopen(log.fileSystemRepresentation, "a", stderr); setvbuf(stderr, NULL, _IOLBF, 0);   /* a reopened stderr is fully buffered: a crash or a kill lost the end of the log */
    setenv("DS_LOG_FILE", log.fileSystemRepresentation, 1);                                      /* crash reports attach this log */
    NSString *upd = [bin stringByAppendingPathComponent:@"update"];
    if ([fm isExecutableFileAtPath:upd] && cfg[@"branch"]) {                                       /* the launcher's Updates row */
        setenv("DS_UPDATER", upd.fileSystemRepresentation, 1); setenv("DS_UPDATE_BRANCH", [cfg[@"branch"] UTF8String], 1);
        setenv("DS_BUILT_COMMIT", [cfg[@"built"] ?: @"" UTF8String], 1);
    }
    *exe = strdup([res stringByAppendingPathComponent:cfg[@"exe"] ?: @"DungeonSiege.exe"].fileSystemRepresentation);
    *game = strdup(g.fileSystemRepresentation); *data = strdup(d.fileSystemRepresentation);
    return 1;
}

/* Quick exit from a controller (with Command-Q and the game's own Quit menu): View + Menu held for 1.5 s quits, from
 * any controller, in any game or menu. DS_QA_QUIT=hold (development) holds it 3 s after start. */
static void quick_exit_watch(void)
{
    static dispatch_source_t t; static double since; static int qa = -1;
    if (t) return;
    if (qa < 0) qa = getenv("DS_QA_QUIT") && !strcmp(getenv("DS_QA_QUIT"), "hold");
    double start = CACurrentMediaTime();
    t = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
    dispatch_source_set_timer(t, DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC, 10 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(t, ^{
        int held = qa && CACurrentMediaTime() - start >= 3;
        for (GCController *c in GCController.controllers) {
            GCExtendedGamepad *g = c.extendedGamepad;
            if (g && g.buttonMenu.pressed && g.buttonOptions.pressed) held = 1;
        }
        if ((test_in[0].pad & (PAD_VIEW | PAD_MENU)) == (PAD_VIEW | PAD_MENU)) held = 1;                  /* a scripted controller */
        if (!held) { since = 0; return; }
        if (!since) since = CACurrentMediaTime();
        else if (CACurrentMediaTime() - since >= 1.5) { fprintf(stderr, "host: quick exit (View + Menu held)\n"); [NSApp terminate:nil]; }
    });
    dispatch_resume(t);
}

/* One copy at a time on a data folder: the Native and Nightly apps share one, and two copies writing the same saves,
 * settings and mods would each overwrite what the other wrote. The lock is on <data>/.lock and is held while this
 * process lives: the system lets it go when the process ends, a crash included, and it is closed on exec, so nothing
 * this process starts keeps it. A copy that is just ending (an update restarting the app) is waited for a few seconds. */
static int data_lock(const char *data)
{
    [NSFileManager.defaultManager createDirectoryAtPath:@(data) withIntermediateDirectories:YES attributes:nil error:nil];
    char p[1100]; snprintf(p, sizeof p, "%s/.lock", data);
    int fd = open(p, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) { fprintf(stderr, "DungeonSiegeNative: no lock on the data folder (%s: %s)\n", p, strerror(errno)); return 1; }
    for (int k = 0; k < 40; k++) {                                   /* up to 4 seconds */
        if (!flock(fd, LOCK_EX | LOCK_NB)) return 1;                     /* (fd stays open: the lock lasts as long as the process) */
        if (errno != EWOULDBLOCK && errno != EINTR) {                    /* (a file system without locks) */
            fprintf(stderr, "DungeonSiegeNative: no lock on the data folder (%s: %s)\n", p, strerror(errno)); close(fd); return 1;
        }
        usleep(100000);
    }
    close(fd); fprintf(stderr, "DungeonSiegeNative: another copy of Dungeon Siege is using %s, so this one ends\n", data);
    return 0;
}
static void already_running(const char *data)
{
    [NSApplication sharedApplication]; [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    NSAlert *al = [NSAlert new]; al.alertStyle = NSAlertStyleWarning; al.messageText = @"Dungeon Siege is already running";
    al.informativeText = [NSString stringWithFormat:@"Another copy of Dungeon Siege is open and using the same saves, settings and mods (%s). "
                          "The Native and Nightly apps share them, so only one can run at a time: quit the other copy, then open this one again.", data];
    [al addButtonWithTitle:@"OK"]; [NSApp activateIgnoringOtherApps:YES]; [al runModal];
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        /* No window restoring: with state saved from an earlier session, macOS holds an app's new windows back until it has
         * reopened the old ones, and after the launch window's modal session it never does so by itself. The game then ran
         * unseen until a click on its Dock icon (which sends the reopen event). Read before NSApplication is made. */
        [NSUserDefaults.standardUserDefaults registerDefaults:@{@"ApplePersistenceIgnoreState": @YES, @"ApplePersistenceIgnoreStateQuietly": @YES}];
        const char *exe = 0, *game = 0, *data = 0;
        for (int k = 1; k + 1 < argc; k += 2) {
            if (!strcmp(argv[k], "--exe")) exe = argv[k + 1];
            else if (!strcmp(argv[k], "--game")) game = argv[k + 1];
            else if (!strcmp(argv[k], "--data")) data = argv[k + 1];
        }
#ifdef DS_EASY_INSTALL
        int ds_easy_install(const char **, const char **, const char **);   /* setup/setup_ui.m: returns only when the game is ready */
        if (!exe && !game && !data) { if (ds_easy_install(&exe, &game, &data) < 0) bundle_launch(argv[0], &exe, &game, &data); }
#else
        if (!exe && !game && !data) bundle_launch(argv[0], &exe, &game, &data);
#endif
        if (!exe || !game || !data) { fprintf(stderr, "usage: DungeonSiegeNative --exe <DungeonSiege.exe> --game <game folder> --data <data folder>\n"); return 1; }
        if (!data_lock(data)) { if (!(getenv("DS_TEST") && atoi(getenv("DS_TEST")))) already_running(data); return 1; }
        NSString *bin = [[NSString stringWithUTF8String:argv[0]] stringByDeletingLastPathComponent];
        snprintf(dsr_snapshot_path, sizeof dsr_snapshot_path, "%s/dsr_snapshot.bin", bin.UTF8String);
        char drive_c[1024], overlay[1024];
        snprintf(drive_c, sizeof drive_c, "%s/drive_c", data); snprintf(overlay, sizeof overlay, "%s/game", data);
        snprintf(pad_game, sizeof pad_game, "%s", game);
        mkdir(data, 0755); mkdir(drive_c, 0755); mkdir(overlay, 0755);
        NSRect sf = NSScreen.mainScreen.frame; w32_screen_w = (int)sf.size.width; w32_screen_h = (int)sf.size.height;
        w32_screen_scale = NSScreen.mainScreen.backingScaleFactor;
        init_keymap();
        {   /* the launch window (resolution, view distance, frame rate) unless in test mode */
            int ds_launcher_run(const char *game_dir, const char *data_dir);
            if (!getenv("DS_TEST") || getenv("DS_LAUNCHER_SHOT") || getenv("DS_LAUNCHER_PLAY")) {   /* (DS_LAUNCHER_PLAY: tests of its Play) */
                [NSApplication sharedApplication]; [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
                if (!ds_launcher_run(game, data)) return 0;
            }
            void ds_mods_sync(const char *data_dir); ds_mods_sync(data);   /* the ticked mods into the game's folders */
        }
        if (@available(macOS 12.0, *)) if (!borderless()) w32_screen_h -= (int)NSScreen.mainScreen.safeAreaInsets.top;   /* full screen below a notch (the launcher's Notch row) */
        if (getenv("DS_BENCHMARK") && atoi(getenv("DS_BENCHMARK"))) {   /* a benchmark run: results kept after it (bench_finish) */
            snprintf(bench_data, sizeof bench_data, "%s", data);
            [NSFileManager.defaultManager removeItemAtPath:bench_log() error:nil];
        }
        {   /* draw distance in percent of the original (the launch window sets it); hides an installed SeeFar mod */
            extern float w32_draw_distance; extern int w32_hide_seefar; const char *dd = getenv("DS_DRAW_DISTANCE");
            if (dd && atof(dd) > 100.5) { w32_draw_distance = (float)(atof(dd) / 100.0); w32_hide_seefar = 1;
                fprintf(stderr, "DungeonSiegeNative: draw distance %.0f%% (an installed SeeFar mod is ignored)\n", atof(dd)); }
        }
        { void view_init(const char *); view_init(data); }   // the camera's distance of last time
        w32_crash_init(data, DS_BUILD); crashlog_init(data); w32_crash_thread("macOS UI thread");
        NSSetUncaughtExceptionHandler(on_objc_exception);
        ensure_resolution(drive_c);
        test_mode = getenv("DS_TEST") && atoi(getenv("DS_TEST"));
        if (test_mode) parse_script();

        [NSApplication sharedApplication]; [NSApp setActivationPolicy:test_mode ? NSApplicationActivationPolicyAccessory : NSApplicationActivationPolicyRegular]; quick_exit_watch(); controller_start(drive_c);
        AppDelegate *del = [AppDelegate new]; NSApp.delegate = del;
        NSMenu *bar = [NSMenu new], *appm = [NSMenu new]; NSMenuItem *it = [NSMenuItem new]; it.submenu = appm; [bar addItem:it];
        [appm addItemWithTitle:@"Quit Dungeon Siege" action:@selector(terminate:) keyEquivalent:@"q"]; NSApp.mainMenu = bar;

        layer = [CAMetalLayer layer]; layer.device = MTLCreateSystemDefaultDevice(); layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        layer.framebufferOnly = YES; layer.opaque = YES; layer.contentsGravity = kCAGravityResizeAspect; layer.maximumDrawableCount = 3;
        layer.displaySyncEnabled = getenv("DSR_VSYNC") ? atoi(getenv("DSR_VSYNC")) != 0 : YES;
        layer.backgroundColor = CGColorGetConstantColor(kCGColorBlack);

        void *m = mmap(0, DSR_SHM_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        H = m; ring = (uint8_t *)m + DSR_HEADER_SIZE; H->magic = DSR_SHM_MAGIC; H->version = 1;
        dsr_attach_consumer(H);
        w32_host_window_created = window_created; w32_host_window_changed = window_changed;
        w32_host_message_box = message_box; w32_host_game_over = game_over;
        if (w32_prepare(exe, game, drive_c, overlay)) { fprintf(stderr, "DungeonSiegeNative: cannot load %s\n", exe); return 1; }
        if (!test_mode) report_from_last_session(data);
        [NSRunLoop.mainRunLoop addTimer:[NSTimer timerWithTimeInterval:0.5 repeats:YES block:^(NSTimer *tm) { (void)tm; w32_crash_heartbeat(2); }] forMode:NSRunLoopCommonModes];   /* UI thread alive, under an alert too */
        if (test_mode && getenv("DS_CRASHTEST") && !strncmp(getenv("DS_CRASHTEST"), "uihang", 6))
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(atof(getenv("DS_CRASHTEST") + 7) * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{ sleep(14); });

        pthread_attr_t a; pthread_t t;
        pthread_attr_init(&a); pthread_attr_set_qos_class_np(&a, QOS_CLASS_USER_INTERACTIVE, 0);
        pthread_create(&t, &a, render_thread, 0);
        pthread_attr_setstacksize(&a, 256u << 20);
        pthread_create(&t, &a, game_thread, 0);
        [NSApp run];
    }
    return 0;
}
