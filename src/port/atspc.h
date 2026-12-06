/* The bridge between the game's texture scripts (the .ats files of ATS.DAT, which game/main.c loads level by level)
   and the PC effects that take their place (ATS V2, docs/ats-format.md). The only file that knows where the PC
   effects are kept is atspc.c; the only one that asks is nutexanm.c, where the game reads a script.

   When the game asks for ATS\CRASH\RIGHTEYE.ATS, the PC effect at that same path is read instead: a loose file of
   the data folder or of an overlay, else the one the port ships (assets/ats). A path without a PC effect, or with
   one that does not read, is left to the game's own script.

   NUWORLD_ATSPC=on   the PC effects play in place of the scripts
   unset              the game's scripts, as on the disc */
#ifndef NW_PORT_ATSPC_H
#define NW_PORT_ATSPC_H

#include <stdbool.h>
#include <stddef.h>

bool nw_atspc_enabled(void);
/* The text of the PC effect that takes the place of the script at that path (SDL_free it); NULL when there is
   none. A file that is not ATS V2 is not one. */
char *nw_atspc_read(const char *path, size_t *size);

#endif
