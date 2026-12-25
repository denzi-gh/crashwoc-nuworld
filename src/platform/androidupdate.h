#ifndef NUWORLD_PLATFORM_ANDROIDUPDATE_H
#define NUWORLD_PLATFORM_ANDROIDUPDATE_H

#include <stdbool.h>

#include <SDL3/SDL.h>

#if defined(SDL_PLATFORM_ANDROID) && defined(NW_WITH_GAME)
void nw_android_update_enable(bool on);
bool nw_android_update_frame(bool moment, void (*keep)(void *user), void *user);
#else
static inline void nw_android_update_enable(bool on)
{
    (void)on;
}

static inline bool nw_android_update_frame(bool moment, void (*keep)(void *user), void *user)
{
    (void)moment, (void)keep, (void)user;
    return false;
}
#endif

#endif
