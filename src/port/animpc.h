/* The bridge between the game's character animations (.ani/.bsa through InstAnimDataLoad and NuHGobjEval…) and
   the PC animation clips (.ANP, src/port/nuanimpc). The only file that sees both is animpc.c.

   A clip rides on the game's own animation: when the game loads CHARS\…\WALK.ANI and a WALK.ANP lies beside it
   (loose, in the data folder or an overlay), the clip is attached to what the game loaded. The game goes on
   holding its own pointer; when it asks for the pose or the weights, the clip answers. A clip whose .ani or .bsa
   the disc does not have stands on its own: the game is handed an animation that only says how long it lasts.

   NUWORLD_ANIMPC=on        the clips drive the characters
   NUWORLD_ANIMPC=compare   the game's own animation drives them, and each pose and weight is also worked out
                            from the clip and compared: nw_animpc_report() says how far apart they were
   unset                    nothing is attached */
#ifndef NW_PORT_ANIMPC_H
#define NW_PORT_ANIMPC_H

#include <stdbool.h>

typedef struct NwAnimPCReport {
    unsigned clips;           /* attached now */
    unsigned long poses, weights; /* evaluations answered or compared */
    unsigned long blends, offsets; /* of the poses: between two clips, with joint offsets the game asked */
    unsigned long fallbacks;  /* evaluations left to the game: a clip that does not bind to its model */
    /* compare: the largest difference, relative to the value or absolute below 1 */
    double worst_pose;           /* the clip as it is */
    double worst_pose_as_retail; /* the clip sampled where the game samples, its angles in the game's steps */
    double worst_weight;
    char worst_pose_at[160];     /* the clip, the joint and the time of worst_pose */
    char worst_pose_as_retail_at[160];
} NwAnimPCReport;

bool nw_animpc_enabled(void);

struct animlist;
/* Asked by the game where it picks a character's animation table (LoadCharacterModels, through a patch): the table
   made from the character's .TXT for the level being loaded, or the game's own when the character has none.
   folder is what the game puts before a clip's file (chars, the character's folder and a backslash), level_path
   the level's folder. */
struct animlist *nw_animpc_table(int character, const char *folder, const char *level_path, struct animlist *table);
void nw_animpc_report(NwAnimPCReport *out);
void nw_animpc_log_report(void); /* a line in the log, when anything was attached */

#endif /* NW_PORT_ANIMPC_H */
