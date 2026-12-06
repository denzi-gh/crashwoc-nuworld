#include "port/capture.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "audio/spu2.h"
#include "platform/log.h"
#include "port/objpc.h"
#include "port/trace.h"

#define NW_CAPTURE_MAX 512
#define NW_CAPTURE_WAIT_MS 10000

extern volatile int nuvideo_global_vbcnt;

static struct {
    int vblanks[NW_CAPTURE_MAX];
    int count;
    SDL_Mutex *lock;
    SDL_Condition *saved;
    uint64_t seq; /* under lock: the packet waited on */
    int vblank;
    SDL_AtomicInt finished;
    SDL_AtomicInt failed;
    SDL_ThreadID renderer; /* who draws the packets: nw_capture_start's caller */
    void (*stuck)(uint64_t thread, const char *what);
} nw_cap;

static struct {
    SDL_Mutex *lock;
    SDL_IOStream *file;
    uint64_t frames;
    bool failed;
} nw_cap_audio;

static void nw_capture_audio_mix(void *unused, const int16_t *samples, unsigned frames)
{
    (void)unused;
    SDL_LockMutex(nw_cap_audio.lock);
    if (nw_cap_audio.file && !nw_cap_audio.failed) {
#if SDL_BYTEORDER == SDL_LIL_ENDIAN
        size_t bytes = frames * 2 * sizeof(*samples);
        nw_cap_audio.failed = SDL_WriteIO(nw_cap_audio.file, samples, bytes) != bytes;
#else
        for (size_t i = 0; i < frames * 2 && !nw_cap_audio.failed; i++) {
            nw_cap_audio.failed = !SDL_WriteU16LE(nw_cap_audio.file, (uint16_t)samples[i]);
        }
#endif
        nw_cap_audio.frames += frames;
    }
    SDL_UnlockMutex(nw_cap_audio.lock);
}

static bool nw_capture_obj_effect(int object, bool sound, int resource, int count,
                                  const struct nuvec_s *position)
{
    int vblank;
    if (sound && nw_trace_vblank(nuvideo_global_vbcnt, &vblank)) {
        SDL_LockMutex(nw_cap_audio.lock);
        printf("capture-obj-sound tick=%d pcm=%llu record=%d id=%d active=%d\n",
               vblank, (unsigned long long)nw_cap_audio.frames, object + 1, resource, nw_objpc_configured(object));
        SDL_UnlockMutex(nw_cap_audio.lock);
    }
    (void)count;
    (void)position;
    return true;
}

bool nw_capture_audio_start(const char *path)
{
    nw_cap_audio.lock = SDL_CreateMutex();
    if (!nw_cap_audio.lock) {
        return false;
    }
    nw_cap_audio.file = SDL_IOFromFile(path, "wb");
    if (!nw_cap_audio.file) {
        SDL_DestroyMutex(nw_cap_audio.lock);
        nw_cap_audio.lock = NULL;
        return false;
    }
    nw_spu2_set_output(nw_capture_audio_mix, NULL);
    nw_objpc_effect_observer(nw_capture_obj_effect);
    return true;
}

bool nw_capture_audio_stop(void)
{
    if (!nw_cap_audio.lock) {
        return true;
    }
    SDL_LockMutex(nw_cap_audio.lock);
    bool ok = nw_cap_audio.file && SDL_CloseIO(nw_cap_audio.file) && !nw_cap_audio.failed;
    nw_cap_audio.file = NULL;
    SDL_UnlockMutex(nw_cap_audio.lock);
    return ok;
}

static int nw_capture_cmp(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

void nw_capture_on_stuck(void (*fn)(uint64_t thread, const char *what))
{
    nw_cap.stuck = fn;
}

bool nw_capture_start(const char *list)
{
    size_t size = 0;
    char *text = SDL_LoadFile(list, &size);
    nw_cap.renderer = SDL_GetCurrentThreadID();
    const char *s = text ? text : list;
    while (*s && nw_cap.count < NW_CAPTURE_MAX) {
        char *end;
        if (text && SDL_strncmp(s, "frame ", 6) != 0) {
            s += strcspn(s, "\n");
            s += *s == '\n';
            continue;
        }
        long v = SDL_strtol(text ? s + 6 : s, &end, 10);
        if (end == (text ? s + 6 : s)) {
            break;
        }
        nw_cap.vblanks[nw_cap.count++] = (int)v;
        s = text ? end + strcspn(end, "\n") : end + (*end == ',');
    }
    SDL_free(text);
    if (!nw_cap.count) {
        return false;
    }
    qsort(nw_cap.vblanks, (size_t)nw_cap.count, sizeof(int), nw_capture_cmp);
    nw_cap.lock = SDL_CreateMutex();
    nw_cap.saved = SDL_CreateCondition();
    return nw_cap.lock && nw_cap.saved;
}

static bool nw_capture_near(int vblank)
{
    for (int i = 0; i < nw_cap.count; i++) {
        if (vblank >= nw_cap.vblanks[i] - NW_CAPTURE_BEFORE && vblank <= nw_cap.vblanks[i] + NW_CAPTURE_AFTER) {
            return true;
        }
    }
    return false;
}

void nw_capture_vblank(void)
{
    int vblank;
    if (!nw_cap.count || !nw_trace_vblank(nuvideo_global_vbcnt, &vblank)) {
        return;
    }
    for (int i = 0; i < nw_cap.count; i++) {
        if (nw_cap.vblanks[i] == vblank && (i == 0 || nw_cap.vblanks[i - 1] != vblank)) {
            nw_trace_frame(vblank);
        }
    }
    if (vblank > nw_cap.vblanks[nw_cap.count - 1] + NW_CAPTURE_AFTER) {
        SDL_SetAtomicInt(&nw_cap.finished, 1);
    }
}

void nw_capture_published(uint64_t seq, int vbcnt)
{
    int vblank;
    if (!nw_cap.count || nw_capture_finished() || nw_capture_failed()) {
        return;
    }
    bool save = nw_trace_vblank(vbcnt, &vblank) && nw_capture_near(vblank);
    SDL_LockMutex(nw_cap.lock);
    nw_cap.seq = seq;
    /* The render target persists between packets, including frames outside the saved windows. */
    nw_cap.vblank = save ? vblank : -1;
    uint64_t start = SDL_GetTicks();
    while (nw_cap.seq == seq && SDL_GetTicks() - start < NW_CAPTURE_WAIT_MS) {
        SDL_WaitConditionTimeout(nw_cap.saved, nw_cap.lock, 100);
    }
    if (nw_cap.seq == seq) {
        nw_log_error(NW_LOG_APP, "capture: render packet %llu (vblank %d) was not drawn in %d ms",
                     (unsigned long long)seq, vbcnt, NW_CAPTURE_WAIT_MS);
        if (nw_cap.stuck) {
            nw_cap.stuck((uint64_t)nw_cap.renderer, "the renderer left a capture waiting");
        }
        nw_cap.seq = 0;
        SDL_SetAtomicInt(&nw_cap.failed, 1);
    }
    SDL_UnlockMutex(nw_cap.lock);
}

uint64_t nw_capture_wanted(int *vblank)
{
    if (!nw_cap.count) {
        return 0;
    }
    SDL_LockMutex(nw_cap.lock);
    uint64_t seq = nw_cap.seq;
    *vblank = nw_cap.vblank;
    SDL_UnlockMutex(nw_cap.lock);
    return seq;
}

void nw_capture_release(void)
{
    SDL_LockMutex(nw_cap.lock);
    nw_cap.seq = 0;
    SDL_SignalCondition(nw_cap.saved);
    SDL_UnlockMutex(nw_cap.lock);
}

bool nw_capture_finished(void)
{
    return SDL_GetAtomicInt(&nw_cap.finished) != 0;
}

bool nw_capture_failed(void)
{
    return SDL_GetAtomicInt(&nw_cap.failed) != 0;
}
