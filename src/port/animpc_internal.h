/* What the two files of the animation bridge share: animpc.c (clips for the game's animations) and
   animpc_tables.c (a character's .TXT for the game's animation tables). */
#ifndef NW_PORT_ANIMPC_INTERNAL_H
#define NW_PORT_ANIMPC_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>

/* Whether the game's own data drives it and the PC data is only compared (NUWORLD_ANIMPC=compare). */
bool nw_animpc_comparing(void);

/* A loose file of the data folder or of an overlay, by its game path ("chars\a\crash\crash.txt"): its bytes, to
   be given back with SDL_free, or NULL when there is none. */
void *nw_animpc_read(const char *path, size_t *size);

/* Whether the clip at that path (with its extension) is there, and which parts it has. It stays attached. */
bool nw_animpc_clip_parts(const char *path, bool *joints, bool *shapes);

/* animpc_tables.c: the tables made from .TXT files, given back when the game closes its animations. */
void nw_animpc_tables_free(void);

#endif /* NW_PORT_ANIMPC_INTERNAL_H */
