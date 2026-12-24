/* The device's request for sound while the game is inside a DirectSound call: the mixer waits for the call to end. It
 * gave up before and left that slice silent, a gap of some hundredths of a second. One thread makes calls without a
 * pause, the other renders a playing buffer of a constant sound and looks for slices without it. */
#include "../runtime/win32/dsound.c"
#include <assert.h>
uint8_t *G_MEM;
void w32_audio_out(const float *p, uint32_t n, int rate, int source) { (void)p; (void)n; (void)rate; (void)source; }
static _Atomic int stop; static _Atomic uint32_t calls;
enum { OBJ = 4096, STACK = 8192, MEM = 16384, SLICES = 20000, FRAMES = 64 };
static void *game(void *u)
{
    (void)u; Ctx c = {0}; c.esp = STACK; rt_w32(G_MEM, STACK + 4, OBJ); rt_w32(G_MEM, STACK + 8, 0);
    while (!stop) { c.esp = STACK; b_SetVolume(&c); assert(c.eax == DS_OK); calls++; }
    return 0;
}
int main(void)
{
    unsetenv("W32_AUDIO_MUTE"); G_MEM = calloc(1, 1 << 20); assert(G_MEM); primary_playing = 1;
    Buf *b = &bufs[0]; b->used = b->playing = b->looping = 1; b->obj = OBJ; b->mem = MEM; b->size = 4096; b->ch = 2; b->bits = 16; b->align = 4; b->rate = 44100;
    set_gain(b); rt_w32(G_MEM, OBJ + 4, 0);
    for (uint32_t k = 0; k < b->size; k += 2) rt_w16(G_MEM, MEM + k, 16384);
    pthread_t t; assert(!pthread_create(&t, 0, game, 0)); while (calls < 1000) {}
    float out[2 * FRAMES]; int gaps = 0;
    AudioBufferList io = {.mNumberBuffers = 1, .mBuffers = {{.mNumberChannels = 2, .mDataByteSize = sizeof out, .mData = out}}};
    for (int k = 0; k < SLICES; k++) { assert(render(0, 0, 0, 0, FRAMES, &io) == noErr); if (out[0] < 0.4f || out[2 * FRAMES - 1] < 0.4f) gaps++; }
    stop = 1; pthread_join(t, 0);
    printf("audio_lock: %d of %d slices silent beside %u calls\n", gaps, SLICES, calls);
    free(G_MEM); return gaps != 0;
}
