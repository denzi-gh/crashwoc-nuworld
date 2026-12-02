/* The game's files of a revision as the port serves them, written to a folder: what an offline converter must read
   (a converter that reads the raw disc can make data of another revision; docs/formats/README.md).

       nuworld_vfs_export <data folder> <1.03 | late> <out folder> <EXT>...

   Every file of the disc's manifest, and every file the late revision adds, whose extension is one of EXT ("GSC",
   "VIS"...), is written under <out folder> with its key as the path (LEVELS/A/CASTLE/CASTLE.GSC), after its SHA-256 is
   checked against the one the revision promises. */
#include <SDL3/SDL.h>
#include <stdio.h>

#include "vfs/canon.h"
#include "vfs/sha256.h"
#include "vfs/vfs.h"

static bool wanted(const char *path, char **exts, int count)
{
    const char *dot = SDL_strrchr(path, '.');
    for (int i = 0; dot && i < count; i++) {
        if (!SDL_strcasecmp(dot + 1, exts[i])) {
            return true;
        }
    }
    return false;
}

/* Creates the folders of path under root. */
static bool make_folders(const char *root, const char *path)
{
    char dir[1024];
    SDL_snprintf(dir, sizeof(dir), "%s/%s", root, path);
    for (char *c = dir + SDL_strlen(root) + 1; *c; c++) {
        if (*c == '/') {
            *c = 0;
            if (!SDL_CreateDirectory(dir)) {
                return false;
            }
            *c = '/';
        }
    }
    return true;
}

static bool export_file(const NwVfs *vfs, const char *path, const char *out, unsigned *written)
{
    NwVfsFile *file = nw_vfs_open(vfs, path, NW_VFS_READ);
    int64_t n = file ? nw_vfs_size(file) : -1;
    void *bytes = n >= 0 && n <= UINT32_MAX ? SDL_malloc(n ? (size_t)n : 1) : NULL;
    bool ok = bytes && nw_vfs_read(file, bytes, (size_t)n) == n;
    nw_vfs_close(file);
    const NwCanonFile *canon = vfs->canon ? nw_canon_find(vfs->canon, vfs->manifest, path) : NULL;
    if (ok && canon) {
        uint8_t digest[NW_SHA256_SIZE];
        char hash[NW_SHA256_HEX];
        nw_sha256(bytes, (size_t)n, digest);
        nw_sha256_hex(digest, hash);
        ok = SDL_strcmp(hash, canon->result) == 0;
    }
    char target[1024];
    SDL_snprintf(target, sizeof(target), "%s/%s", out, path);
    if (!ok) {
        fprintf(stderr, "%s: could not read the selected revision through the VFS\n", path);
    } else if (!make_folders(out, path) || !SDL_SaveFile(target, bytes, (size_t)n)) {
        fprintf(stderr, "%s: %s\n", target, SDL_GetError());
        ok = false;
    } else {
        (*written)++;
    }
    SDL_free(bytes);
    return ok;
}

int main(int argc, char **argv)
{
    if (argc < 5) {
        fprintf(stderr, "usage: %s <data folder> <1.03 | late> <out folder> <EXT>...\n", argv[0]);
        return 2;
    }
    bool late = SDL_strcmp(argv[2], "late") == 0;
    if (!late && SDL_strcmp(argv[2], "1.03") != 0) {
        fprintf(stderr, "revision: 1.03 or late\n");
        return 2;
    }
    NwVfs vfs;
    if (!nw_vfs_init(&vfs, argv[1])) {
        fprintf(stderr, "VFS: %s\n", SDL_GetError());
        return 1;
    }
    if (!vfs.manifest || (!late && vfs.manifest != &nw_disc_manifest)) {
        fprintf(stderr, "the selected revision needs a supported imported disc\n");
        nw_vfs_shutdown(&vfs);
        return 1;
    }
    vfs.canon = late ? &nw_canon_table : NULL;
    unsigned written = 0;
    bool ok = SDL_CreateDirectory(argv[3]);
    char **exts = argv + 4;
    int count = argc - 4;
    for (size_t i = 0; ok && i < vfs.manifest->count; i++) {
        const char *path = vfs.manifest->entries[i].path;
        if (wanted(path, exts, count)) {
            ok = export_file(&vfs, path, argv[3], &written);
        }
    }
    for (size_t i = 0; ok && vfs.canon && i < vfs.canon->count; i++) {
        const NwCanonFile *file = &vfs.canon->files[i];
        if (file->disc == vfs.manifest && !file->sha256 && wanted(file->path, exts, count) &&
            !nw_manifest_find(vfs.manifest, file->path)) {
            ok = export_file(&vfs, file->path, argv[3], &written);
        }
    }
    nw_vfs_shutdown(&vfs);
    printf("%u files of revision %s written to %s\n", written, argv[2], argv[3]);
    return ok ? 0 : 1;
}
