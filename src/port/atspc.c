/* Where the PC texture effects are kept (port/atspc.h). */
#include "port/atspc.h"

#include <SDL3/SDL.h>

#include "shim/shim.h"
#include "vfs/vfs.h"

/* The effects the port ships (assets/ats), by their place under ATS/. */
struct nw_embed_file {
    const char *name;
    const unsigned char *data;
    size_t size;
};
extern const struct nw_embed_file nw_ats_assets[];
extern const size_t nw_ats_assets_count;

bool nw_atspc_enabled(void)
{
    const char *env = SDL_getenv("NUWORLD_ATSPC");
    return env && !SDL_strcasecmp(env, "on");
}

/* A copy of the shipped effect with that disc key, or NULL. */
static char *built_in(const char *key, size_t *size)
{
    static const char folder[] = "ATS/";
    if (SDL_strncasecmp(key, folder, sizeof(folder) - 1) != 0) {
        return NULL;
    }
    for (size_t i = 0; i < nw_ats_assets_count; i++) {
        if (!SDL_strcasecmp(key + sizeof(folder) - 1, nw_ats_assets[i].name)) {
            char *copy = SDL_malloc(nw_ats_assets[i].size + 1);
            if (copy) {
                SDL_memcpy(copy, nw_ats_assets[i].data, nw_ats_assets[i].size);
                copy[nw_ats_assets[i].size] = 0;
                *size = nw_ats_assets[i].size;
            }
            return copy;
        }
    }
    return NULL;
}

/* Whether a text is ATS V2: its first row with words starts with "ats". */
static bool is_v2(const char *text, size_t size)
{
    for (size_t i = 0; i < size;) {
        while (i < size && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n')) i++;
        if (i < size && text[i] == ';') {
            while (i < size && text[i] != '\n') i++;
            continue;
        }
        return size - i > 4 && !SDL_strncasecmp(text + i, "ats", 3) && (text[i + 3] == ' ' || text[i + 3] == '\t');
    }
    return false;
}

char *nw_atspc_read(const char *path, size_t *size)
{
    char key[NW_VFS_PATH_MAX];
    NwVfsDevice device;
    const NwVfs *vfs = nw_shim_file_vfs();
    if (!path || !vfs || !nw_vfs_map(path, &device, key) || device != NW_VFS_CDROM) {
        return NULL;
    }
    char *file = nw_vfs_resolve(vfs, key);
    char *text = file ? SDL_LoadFile(file, size) : NULL;
    SDL_free(file);
    if (text && !is_v2(text, *size)) { /* a loose copy of the original script: the game's to read */
        SDL_free(text);
        return NULL;
    }
    return text ? text : built_in(key, size);
}
