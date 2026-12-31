/* The opening's settings: opening.txt, one "key value..." line each, no scripting. The built-in file comes first;
   OPENING/OPENING.TXT (or NUWORLD_OPENING_TXT) overrides it; NUWORLD_OPENING=key=value,... overrides both.
   NUWORLD_OPENING_LIVE names a folder shaped as the disc (opening/, levels/) whose files stand in for the disc's
   and reload when saved. */
#include "port/gcutpc/nugcutpc_player.h"
#include "port/opening/internal.h"
#include <float.h>
#include "port/nucorepc/nucorepc_txt.h"
#include "port/nutexanm.h"
#include "port/signals.h"
#include "shim/shim.h"
#include "vfs/vfs.h"

struct nw_embed_file { const char *name; const unsigned char *data; size_t size; };
extern const struct nw_embed_file nw_opening_assets[], nw_level_assets[];
extern const size_t nw_opening_assets_count, nw_level_assets_count;

NwOpeningParams nw_opening;
NwOpeningLists nw_lists;
bool nw_new_game_dissolve;
bool nw_assets_only;

/* ---- Files: the live folder, then the disc (and its overlays), then the built-in assets/opening ---- */

/* The live folder (NUWORLD_OPENING_LIVE) and the newest of its files' times, to see a save. NULL: off. */
static char *live_dir;
static SDL_Time live_stamp;

/* A relative disc path from the live folder, if it has the file. */
static bool live_read(const char *path, NwTexAnimFile *file)
{
    char *host = NULL;
    if (!live_dir || SDL_asprintf(&host, "%s/%s", live_dir, path) < 0) return false;
    for (char *c = host; *c; c++) if (*c == '\\') *c = '/';
    file->owner = SDL_LoadFile(host, &file->size);
    SDL_free(host);
    file->bytes = file->owner;
    return file->owner != NULL;
}

/* The built-in files by their disc folder: assets/opening as OPENING/, assets/levels as LEVELS/. */
static const struct nw_embed_file *embedded(const char *path)
{
    static const struct { const char *prefix; const struct nw_embed_file *files; const size_t *count; } bundles[] = {
        {"OPENING/", nw_opening_assets, &nw_opening_assets_count},
        {"LEVELS/", nw_level_assets, &nw_level_assets_count},
    };
    char key[NW_VFS_PATH_MAX];
    NwVfsDevice device;
    if (!nw_vfs_map(path, &device, key) || device != NW_VFS_CDROM) return NULL;
    for (size_t b = 0; b < SDL_arraysize(bundles); b++) {
        size_t n = SDL_strlen(bundles[b].prefix);
        for (size_t i = 0; !SDL_strncmp(key, bundles[b].prefix, n) && i < *bundles[b].count; i++)
            if (!SDL_strcasecmp(key + n, bundles[b].files[i].name)) return &bundles[b].files[i];
    }
    return NULL;
}

static bool file_read(void *context, const char *path, NwTexAnimFile *file)
{
    (void)context;
    *file = (NwTexAnimFile){0};
    if (live_read(path, file)) return true;
    char key[NW_VFS_PATH_MAX];
    NwVfsDevice device;
    if (!nw_vfs_map(path, &device, key) || device != NW_VFS_CDROM) return SDL_SetError("expected a relative disc path: %s", path);
    const NwVfs *vfs = nw_shim_file_vfs();
    char *disc = vfs ? nw_vfs_resolve(vfs, key) : NULL;
    if (disc) {
        file->owner = SDL_LoadFile(disc, &file->size);
        SDL_free(disc);
        file->bytes = file->owner;
        return file->owner != NULL;
    }
    const struct nw_embed_file *base = embedded(path);
    if (!base) return SDL_SetError("file not found: %s", path);
    file->bytes = (const char *)base->data;
    file->size = base->size;
    return true;
}

static void file_release(void *context, NwTexAnimFile *file)
{
    (void)context;
    SDL_free(file->owner);
    *file = (NwTexAnimFile){0};
}

const NwTexAnimIO nw_opening_io = {.read = file_read, .release = file_release};

/* The opening's files for the PC movie player (port/gcutpc/nugcutpc_player.h). */
static bool movie_read(void *context, const char *path, const void **bytes, size_t *size, void **owner)
{
    (void)context;
    NwTexAnimFile *file = SDL_malloc(sizeof(*file));
    if (!file || !nw_opening_io.read(nw_opening_io.context, path, file)) {
        SDL_free(file);
        return false;
    }
    *bytes = file->bytes;
    *size = file->size;
    *owner = file;
    return true;
}

static void movie_release(void *context, void *owner)
{
    (void)context;
    nw_opening_io.release(nw_opening_io.context, owner);
    SDL_free(owner);
}

const NUGCUTPCFILES_s nw_opening_movie_files = { NULL, movie_read, movie_release };

/* ---- Parameters: the names of params.def ---- */

typedef struct { const char *name; float *v; int count; } Param;
static const Param params[] = {
#define SCALAR(f) { #f, &nw_opening.f, 1 },
#define VECTOR(f, n) { #f, nw_opening.f, n },
#include "port/opening/params.def"
#undef VECTOR
#undef SCALAR
};

static bool valid_value(const Param *p, const float *values)
{
    float v = values[0];
    if (p->v == nw_opening.cloud_r) return v > 0 && values[1] > v;
    if (p->v == nw_opening.text_arc) return values[1] > 0 && values[3] != 0;
    if (p->v == nw_opening.text_y) return values[1] != 0;
    if (p->v == &nw_opening.earth_r || p->v == &nw_opening.film_r || p->v == &nw_opening.flyer_pass ||
        p->v == &nw_opening.meteor_secs || p->v == &nw_opening.meteor_trail) return v > 0;
    if (p->v == nw_opening.meteor_every) return v > 0 && values[1] >= v;
    if (p->v == nw_opening.ox_frames) return values[1] > v;
    if (p->v == &nw_opening.ox_shots || p->v == &nw_opening.go_text ||
        p->v == &nw_opening.go_wait || p->v == &nw_opening.go_frames)
        return v >= 0 && v < (double)INT32_MAX / 4;
    return true;
}

/* The line's next word, NULL at its end. The lines are NuCorePC's (port/nucorepc/nucorepc_txt.h). */
static const char *next(NUCOREPCTXT_s *txt)
{
    return NuCorePCTxtMore(txt) ? txt->words[txt->next++] : NULL;
}

/* Numbers separated by spaces or ':', converted as the former reader did (strtod, then float). */
static bool numbers(NUCOREPCTXT_s *txt, float *out, int count)
{
    const char *at = "";
    for (int i = 0; i < count; i++) {
        char *end;
        if (!*at && !(at = next(txt))) return false;
        double v = strtod(at, &end);
        if (end == at || !(v >= -FLT_MAX && v <= FLT_MAX) || (*end && *end != ':')) return false;
        out[i] = (float)v;
        at = *end ? end + 1 : end;
    }
    return !*at;
}

static bool read_param(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    const Param *p = params;
    while (SDL_strcmp(p->name, txt->words[0])) p++; /* a word of the vocabulary: always one of them */
    float v[4];
    if (!numbers(txt, v, p->count) || !valid_value(p, v))
        return NuCorePCTxtFail(txt, "%s: expected %d finite value(s) in range", p->name, p->count);
    SDL_memcpy(p->v, v, sizeof(float) * (size_t)p->count);
    return true;
}

/* ---- Commands: the lines that are not parameters ---- */

static bool presentation(NUCOREPCTXT_s *txt, void *target)
{
    static const char *const modes[] = {"enhanced", "authored"};
    int32_t mode;
    (void)target;
    if (!NuCorePCTxtChoice(txt, modes, 2, &mode)) return false;
    nw_assets_only = mode;
    return true;
}

/* The opening replaces disc files by source path; the built-in list applies only to the enhanced presentation. */
typedef struct { char source[NW_VFS_PATH_MAX], target[128]; bool embedded; } Asset;
static Asset *assets;
static size_t asset_count;
static bool reading_builtin;

static bool replace_asset(NUCOREPCTXT_s *txt, void *unused)
{
    (void)unused;
    const char *source = next(txt), *target = next(txt);
    char key[NW_VFS_PATH_MAX], dest[NW_VFS_PATH_MAX];
    NwVfsDevice device;
    if (!source || !target || !nw_vfs_map(source, &device, key) || device != NW_VFS_CDROM ||
        !nw_vfs_map(target, &device, dest) || device != NW_VFS_CDROM || SDL_strchr(target, ':') ||
        SDL_strlen(target) >= sizeof(assets[0].target))
        return NuCorePCTxtFail(txt, "expected replace DISC_FILE RELATIVE_FILE (destination up to 127 bytes)");
    const char *ext = SDL_strrchr(key, '.'), *to_ext = SDL_strrchr(dest, '.');
    if (!ext || !to_ext || SDL_strcmp(ext, to_ext) ||
        (SDL_strcmp(ext, ".CUT") && SDL_strcmp(ext, ".PTL") && SDL_strcmp(ext, ".GSC") && SDL_strcmp(ext, ".GHG")))
        return NuCorePCTxtFail(txt, "replace requires matching CUT, PTL, GSC or GHG files");
    size_t i = 0;
    while (i < asset_count && SDL_strcmp(assets[i].source, key)) i++;
    if (i == asset_count) {
        Asset *more = SDL_realloc(assets, (i + 1) * sizeof(*more));
        if (!more) return NuCorePCTxtFail(txt, "out of memory");
        assets = more;
        SDL_strlcpy(assets[i].source, key, sizeof(assets[i].source));
        asset_count++;
    }
    SDL_strlcpy(assets[i].target, target, sizeof(assets[i].target));
    assets[i].embedded = reading_builtin;
    return true;
}

const char *nw_opening_model(const char *path)
{
    char key[NW_VFS_PATH_MAX];
    NwVfsDevice device;
    if (!nw_vfs_map(path, &device, key) || device != NW_VFS_CDROM) return path;
    for (size_t i = 0; i < asset_count; i++)
        if ((!assets[i].embedded || !nw_assets_only) && !SDL_strcmp(assets[i].source, key)) return assets[i].target;
    return path;
}

char *nw_opening_data(char *path)
{
    char key[NW_VFS_PATH_MAX];
    NwVfsDevice device;
    if (!path || !nw_opening_enabled() || !nw_vfs_map(path, &device, key) || device != NW_VFS_CDROM) return path;
    for (size_t i = 0; i < asset_count; i++) {
        bool applicable = assets[i].embedded ? !nw_assets_only : (cutmovie == 0 || cutmovie == 1);
        if (!applicable || SDL_strcmp(assets[i].source, key)) continue;
        if (NuFileSize(assets[i].target) > 0) {
            if (!assets[i].embedded) SDL_Log("opening: %s -> %s", key, assets[i].target);
            return assets[i].target;
        }
        if (!assets[i].embedded) SDL_Log("opening: %s missing, using %s", assets[i].target, key);
        return path;
    }
    return path;
}

/* A movie of MOVIES.TXT whole, each shot's NXG CUT and TXT, for the caller to free; NULL (logged) when it is not there. */
NUGCUTPCMOVIEDEF_s *nw_opening_movie(int number)
{
    const char *index = "levels/b/movies.txt";
    NwTexAnimFile file;
    NUGCUTPCERROR_s error = {0};
    if (!file_read(NULL, index, &file)) return SDL_Log("opening: no %s", index), NULL;
    NUGCUTPCMOVIES_s *movies = NuGCutPCMoviesRead(file.bytes, file.size, index, &error);
    file_release(NULL, &file);
    NUGCUTPCMOVIEDEF_s *movie = movies ? NuGCutPCMovieOpen(movies, number, &nw_opening_movie_files, &error) : NULL;
    NuGCutPCMoviesFree(movies);
    if (!movie) SDL_Log("opening: movie %d: %s", number, error.text);
    return movie;
}

/* The PC movies the enhanced presentation plays: the titles (0) and the intro (1). Without them the opening is the
   game's own. */
static bool movies_there(void)
{
    for (int number = 0; number <= 1; number++) {
        NUGCUTPCMOVIEDEF_s *movie = nw_opening_movie(number);
        if (!movie) return false;
        NuGCutPCMovieFree(movie);
    }
    return true;
}

static bool on_event(NUCOREPCTXT_s *txt, void *target)
{
    static const char *const events[] = {"new_game"}, *const actions[] = {"intro.fade", "intro.dissolve"};
    int32_t event, action;
    (void)target;
    if (!NuCorePCTxtChoice(txt, events, 1, &event) || !NuCorePCTxtChoice(txt, actions, 2, &action)) return false;
    nw_new_game_dissolve = action;
    return true;
}

/* A new entry of a list, its index; -1 when full. A file's first line of a list replaces what an earlier file gave. */
static int reading_file, list_file[4];

static int list_add(NUCOREPCTXT_s *txt, int list, int *count, int max)
{
    if (list_file[list] != reading_file) *count = 0;
    list_file[list] = reading_file;
    if (*count == max) NuCorePCTxtFail(txt, "at most %d of these", max);
    return *count == max ? -1 : (*count)++;
}

/* A path of the line into to (size bytes); false when there is none or it is too long. */
static bool take_path(NUCOREPCTXT_s *txt, char *to, size_t size)
{
    const char *path = next(txt);
    return path && SDL_strlcpy(to, path, size) < size;
}

/* flyer_model PATH [anim] */
static bool flyer_model(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    int i = list_add(txt, 0, &nw_lists.models, 8);
    if (i < 0) return false;
    if (!take_path(txt, nw_lists.model[i].path, sizeof(nw_lists.model[0].path)))
        return NuCorePCTxtFail(txt, "expected flyer_model PATH [anim]");
    nw_lists.model[i].anim = NuCorePCTxtOption(txt, "anim");
    return true;
}

static bool flyer_anim(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    return take_path(txt, nw_lists.anim, sizeof(nw_lists.anim)) || NuCorePCTxtFail(txt, "expected flyer_anim PATH");
}

/* flyer_way FROMx FROMy FROMdepth TOx TOy TOdepth */
static bool flyer_way(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    int i = list_add(txt, 1, &nw_lists.ways, 8);
    return i >= 0 && (numbers(txt, &nw_lists.way[i].x0, 6) ||
                      NuCorePCTxtFail(txt, "expected flyer_way x y depth x y depth"));
}

/* passer comet|star|saucer FROMx FROMy TOx TOy DEPTH SIZE SECONDS EVERY FIRST */
static bool passer(NUCOREPCTXT_s *txt, void *target)
{
    static const char *const kinds[] = {"comet", "star", "saucer"};
    int32_t kind;
    (void)target;
    if (!NuCorePCTxtChoice(txt, kinds, 3, &kind)) return false;
    int i = list_add(txt, 2, &nw_lists.passers, 4);
    if (i < 0) return false;
    nw_lists.passer[i].kind = kind + 1;
    return numbers(txt, &nw_lists.passer[i].x0, 9) ||
           NuCorePCTxtFail(txt, "expected passer comet|star|saucer x y x y depth size seconds every first");
}

/* meteor_way FROMx FROMy FROMdepth TOx TOy TOdepth */
static bool meteor_way(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    int i = list_add(txt, 3, &nw_lists.meteor_ways, 8);
    return i >= 0 && (numbers(txt, &nw_lists.meteor_way[i].x0, 6) ||
                      NuCorePCTxtFail(txt, "expected meteor_way x y depth x y depth"));
}

/* The settings files' words; a later line of the same word replaces or adds to the one before. */
static const NUCOREPCWORD_s words[] = {
#define SCALAR(f) {.name = #f, .read = read_param, .repeat = true},
#define VECTOR(f, n) SCALAR(f)
#include "port/opening/params.def"
#undef VECTOR
#undef SCALAR
#define COMMAND(name, function) {name, function, NULL, NULL, true}
    COMMAND("presentation", presentation), COMMAND("replace", replace_asset), COMMAND("on", on_event),
    COMMAND("flyer_model", flyer_model), COMMAND("flyer_anim", flyer_anim), COMMAND("flyer_way", flyer_way),
    COMMAND("passer", passer), COMMAND("meteor_way", meteor_way),
#undef COMMAND
};
static const NUCOREPCVOCABULARY_s vocabulary = {words, SDL_arraysize(words)};

/* Reads one settings file; ';' starts a comment. An error names the line and stops the file. */
static bool read_settings(const char *path, const char *text, size_t size)
{
    NUCOREPCERROR_s error = {0};
    NUCOREPCTXT_s txt = {.text = text, .size = size, .where = path, .error = &error};
    reading_file++;
    return NuCorePCTxtRead(&txt, &vocabulary, NULL) || (SDL_Log("%s", error.text), false);
}

static bool read_file(const char *path, bool builtin)
{
    NwTexAnimFile file;
    if (!file_read(NULL, path, &file)) { SDL_Log("opening: %s", SDL_GetError()); return false; }
    reading_builtin = builtin;
    bool ok = read_settings(path, file.bytes, file.size);
    reading_builtin = false;
    file_release(NULL, &file);
    return ok;
}

/* A mod's settings: a host file named by NUWORLD_OPENING_TXT, else an overlay's OPENING/OPENING.TXT. */
static bool read_mod(const char *host_path, bool overlay)
{
    if (!host_path) return !overlay || read_file("opening/opening.txt", false);
    size_t size;
    char *text = SDL_LoadFile(host_path, &size);
    if (!text) { SDL_Log("opening: %s: %s", host_path, SDL_GetError()); return false; }
    bool ok = read_settings(host_path, text, size);
    SDL_free(text);
    return ok;
}

static SDL_EnumerationResult SDLCALL live_newest(void *newest, const char *dir, const char *name)
{
    char *path = NULL;
    SDL_PathInfo info;
    if (SDL_asprintf(&path, "%s%s", dir, name) >= 0 && SDL_GetPathInfo(path, &info)) {
        if (info.type == SDL_PATHTYPE_DIRECTORY) SDL_EnumerateDirectory(path, live_newest, newest);
        else if (info.modify_time > *(SDL_Time *)newest) *(SDL_Time *)newest = info.modify_time;
    }
    SDL_free(path);
    return SDL_ENUM_CONTINUE;
}

static SDL_Time live_time(void)
{
    SDL_Time newest = 0;
    if (live_dir) SDL_EnumerateDirectory(live_dir, live_newest, &newest);
    return newest;
}

/* Once a second of the sky: a saved file in the live folder reloads the scene's ATS effects, the direction's and
   the looks; a file that fails keeps what was in use. */
void nw_opening_live_check(void)
{
    if (!live_dir || nw_op.sky_frames % 60) return;
    SDL_Time newest = live_time();
    if (newest == live_stamp) return;
    live_stamp = newest;
    SDL_Log("opening: %s changed, reloading its ATS and .looks files", live_dir);
    nw_texanim_scene_reload();
    nw_opening_letters_follow();
    if (!nw_opening_looks_load()) SDL_Log("opening reload: %s", SDL_GetError());
}

/* The settings as signals, under their names (port/signals.h): what .looks drives read, as elec and wobble. */
static bool bind_params(void)
{
    for (size_t i = 0; i < SDL_arraysize(params); i++)
        if (params[i].count == 1 && !nw_signal_bind(params[i].name, params[i].v)) return false;
    return true;
}

/* The signals the listed effects' param tracks write, made before a .looks file reads them. */
static void make_signal(void *context, const char *effect, const NwCurve *curve)
{
    (void)context;
    char name[96];
    SDL_snprintf(name, sizeof(name), "%s.%s", effect, curve->name);
    nw_signal(name);
}

void nw_opening_read(void)
{
    const char *env = SDL_getenv("NUWORLD_OPENING"), *host_path = SDL_getenv("NUWORLD_OPENING_TXT");
    nw_texanim_scene_list(NULL, (NwTexAnimIO){0});
    nw_op.on = false;
    asset_count = 0;
    SDL_zero(nw_lists);
    const char *live = SDL_getenv("NUWORLD_OPENING_LIVE");
    SDL_free(live_dir);
    live_dir = live && *live ? SDL_strdup(live) : NULL;
    live_stamp = live_time();
    const NwVfs *vfs = nw_shim_file_vfs();
    char *mounted = vfs ? nw_vfs_resolve(vfs, "OPENING/OPENING.TXT") : NULL;
    bool overlay = mounted != NULL;
    SDL_free(mounted);
    if (!env && !host_path && !overlay && !live_dir) return;
    const struct nw_embed_file *builtin = embedded("opening/opening.txt");
    reading_builtin = true;
    bool ok = builtin && read_settings("built-in opening.txt", (const char *)builtin->data, builtin->size);
    reading_builtin = false;
    if (!ok || !read_mod(host_path, overlay)) return;
    char buf[512], *rest = NULL;
    SDL_strlcpy(buf, env ? env : "", sizeof(buf));
    for (char *s = SDL_strtok_r(buf, ",", &rest); s; s = SDL_strtok_r(NULL, ",", &rest)) {
        char *eq = SDL_strchr(s, '=');
        if (!eq) continue;
        *eq = ' ';
        read_settings("NUWORLD_OPENING", s, SDL_strlen(s));
    }
    if (!bind_params() || !nw_opening_direction_load()) { SDL_Log("opening: %s", SDL_GetError()); return; }
    /* The scene's own ATS V2 effects, loaded and played by TexAnim; their signals first, for the looks. */
    nw_texanim_scene_curves("opening/ats.txt", nw_opening_io, make_signal, NULL);
    if (!nw_opening_looks_load()) { SDL_Log("opening: %s", SDL_GetError()); return; }
    nw_texanim_scene_list("opening/ats.txt", nw_opening_io);
    if (!nw_assets_only && !movies_there()) { SDL_Log("opening: the game's own opening"); return; }
    nw_op.on = true;
    SDL_Log("opening: presentation %s", nw_assets_only ? "authored" : "enhanced");
    if (live_dir) SDL_Log("opening: live files from %s", live_dir);
}
