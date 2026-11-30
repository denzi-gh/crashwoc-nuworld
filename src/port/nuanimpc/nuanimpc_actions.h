/* The .TXT beside a character's model (docs/anp-spec.md, paragraph 11): which clips the character has and how each
   is used. It takes the place of the game's animlist tables. Read once into NUANIMPCACTIONS_s; the game asks it
   which clip an action plays in a level. */
#ifndef NUANIMPC_ACTIONS_H
#define NUANIMPC_ACTIONS_H

#include "port/nuanimpc/nuanimpc.h"

/* Something that happens at a frame of a clip: a footstep, a sound. */
typedef struct NUANIMPCEVENT_s {
    const char *name;
    float frame;
} NUANIMPCEVENT_s;

/* A clip of the character: an "anim" block. */
typedef struct NUANIMPCACTION_s {
    const char *file;  /* from the character's folder, without extension: "a\walk" */
    int32_t action;    /* the game's action the clip animates */
    float speed;       /* 1 when the file does not say */
    float blend_in, blend_out; /* sixtieths of a second, 0 when the file does not say */
    bool cycle, idle, speed_by_distance, joints_only;
    const char **levels; /* the levels the words levels or except_levels name */
    uint32_t level_count;
    bool except_levels;  /* the names are the levels the clip is not loaded in */
    NUANIMPCEVENT_s *events;
    uint32_t event_count;
    bool has_file, has_action, has_levels; /* which words the block gave */
} NUANIMPCACTION_s;

typedef struct NUANIMPCACTIONS_s {
    NUANIMPCACTION_s *actions; /* in the file's order */
    uint32_t count;
    struct NUCOREPCARENA_s *arena; /* where all of the above lives */
} NUANIMPCACTIONS_s;

/* The text of a .TXT (size bytes, not kept), or NULL with the reason in error: where names the file in it. */
NUANIMPCACTIONS_s *NuAnimPCActionsRead(const char *text, size_t size, const char *where, NUCOREPCERROR_s *error);
void NuAnimPCActionsFree(NUANIMPCACTIONS_s *actions);

/* Whether a clip is loaded in a level, named as its folder; letters' case does not count. */
bool NuAnimPCActionLoadedIn(const NUANIMPCACTION_s *action, const char *level);
/* The clip an action plays in a level: the first of the file that is loaded there, NULL when there is none. */
const NUANIMPCACTION_s *NuAnimPCActionsFind(const NUANIMPCACTIONS_s *actions, int32_t action, const char *level);

#endif /* NUANIMPC_ACTIONS_H */
