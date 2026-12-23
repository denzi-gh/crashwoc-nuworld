#ifndef NUWORLD_PLATFORM_UPDATE_H
#define NUWORLD_PLATFORM_UPDATE_H

#include <stdbool.h>
#include <stddef.h>

#include <SDL3/SDL.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NW_UPDATE_REPO "denzi-gh/crashwoc-nuworld"
#define NW_UPDATE_STAGE ".update"
#define NW_UPDATE_JOURNAL "replaced.txt"
#define NW_UPDATE_OLD ".old"
#ifdef _WIN32
#define NW_UPDATE_UPDATER "NuWorldUpdater.exe"
#elif defined(__APPLE__)
#define NW_UPDATE_UPDATER "Contents/MacOS/NuWorldUpdater"
#else
#define NW_UPDATE_UPDATER "NuWorldUpdater"
#endif

/* Main thread. The first on starts the check against version, the build's x.y.z; off hides what it found. */
void nw_update_enable(bool on, const char *version);
/* Any thread. */
bool nw_update_available(void);
/* Any thread: the release's page opens in the browser on the next nw_update_poll. */
void nw_update_open(void);
/* Main thread: opens a requested page and minimizes a fullscreen window for it. */
bool nw_update_poll(SDL_Window *window);

void nw_update_args(int argc, char **argv);
bool nw_update_installs(void);
/* macOS runs an app outside Applications from a read-only copy, which cannot be updated. */
bool nw_update_needs_move(void);
void nw_update_install(void);
void nw_update_cleanup(const char *home);

/* What an update replaces: the .app on macOS, else the program's folder. Ends with a separator, SDL_free it. */
char *nw_update_home(void);
bool nw_update_is_app(const char *home);
/* "<x>.app/" of <x>.app/Contents/MacOS/<program>, NULL for a program outside an .app. */
char *nw_update_app_of(const char *program);
/* Where an update is unpacked, on home's volume: in it, but beside an .app, whose signature covers every file. */
char *nw_update_stage(const char *home);

bool nw_update_tag(const char *json, char *out, size_t cap);
/* Each 1 to 3 dotted numbers after an optional v; *order <0, 0 or >0 as a is older, the same or newer. */
bool nw_update_compare(const char *a, const char *b, int *order);

#ifdef __cplusplus
}
#endif

#endif
