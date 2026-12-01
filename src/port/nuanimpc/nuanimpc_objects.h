/* A level's animated objects as text: NAME.AMT (docs/anm-spec.md), in place of the game's NAME.ANM. For each
   object of the scene that moves: what starts its animation, the particles and sounds that go with it, how a
   platform springs. The curves are in the scene. Read once into NUANIMPCOBJECTS_s. */
#ifndef NUANIMPC_OBJECTS_H
#define NUANIMPC_OBJECTS_H

#include "port/nuanimpc/nuanimpc.h"

/* What starts an object's animation, in the order of the game's own numbers. */
typedef enum NuAnimPCTrigger {
    NUANIMPC_TRIGGER_NONE,
    NUANIMPC_TRIGGER_SWITCH, NUANIMPC_TRIGGER_SWITCH_ONCE, NUANIMPC_TRIGGER_SWITCH_LOOP,
    NUANIMPC_TRIGGER_PROXIMITY, NUANIMPC_TRIGGER_PROXIMITY_ONCE, NUANIMPC_TRIGGER_PROXIMITY_LOOP,
    NUANIMPC_TRIGGER_TERRAIN, NUANIMPC_TRIGGER_TERRAIN_ONCE, NUANIMPC_TRIGGER_TERRAIN_LOOP,
    NUANIMPC_TRIGGER_NO_ANIM, NUANIMPC_TRIGGER_PLAY, NUANIMPC_TRIGGER_PLAY_LOOP,
    NUANIMPC_TRIGGERS,
} NuAnimPCTrigger;

#define NUANIMPC_NO_SWITCH (-1)

typedef struct NUANIMPCPARTICLE_s {
    const char *name;
    int32_t rate;       /* above 0: so many a frame; below: one every so many frames */
    bool only_moving;   /* only while the object's animation plays */
    float pos[3];
    float rot_y, rot_z; /* degrees */
} NUANIMPCPARTICLE_s;

typedef struct NUANIMPCSOUND_s {
    const char *name;
    bool repeats;       /* every: so many frames apart; else at: once, when the animation passes that frame */
    float timing;
    float pos[3];
    bool has_every, has_at; /* which of the two words the block gave */
    int32_t direction, clock; /* OBT: forward/both, path/level */
} NUANIMPCSOUND_s;

typedef struct NUANIMPCOBJECT_s {
    const char *name;   /* the scene's special */
    int32_t trigger;    /* NuAnimPCTrigger */
    int32_t switch_number; /* NUANIMPC_NO_SWITCH when the file does not say */
    float distance, delay;
    NUANIMPCPARTICLE_s *particles;
    uint32_t particle_count;
    NUANIMPCSOUND_s *sounds;
    uint32_t sound_count;
    float bounce[3];    /* player gravity, tension, damping */
    const char *scene, *path, *instance, *collision;
    int32_t legacy_record;
    bool has_motion, has_origin, repeats, oscillates;
    float origin[3], speed, start_offset, pause, contact_hold, initial_contact_hold;
} NUANIMPCOBJECT_s;

typedef struct NUANIMPCOBJECTS_s {
    NUANIMPCOBJECT_s *objects; /* in the file's order */
    uint32_t count;
    int32_t version, source_hz;
    struct NUCOREPCARENA_s *arena; /* where all of the above lives */
} NUANIMPCOBJECTS_s;

/* The text of a .AMT (size bytes, not kept), or NULL with the reason in error: where names the file in it. */
NUANIMPCOBJECTS_s *NuAnimPCObjectsRead(const char *text, size_t size, const char *where, NUCOREPCERROR_s *error);
NUANIMPCOBJECTS_s *NuAnimPCObjectsReadOBT(const char *text, size_t size, const char *where, NUCOREPCERROR_s *error);
void NuAnimPCObjectsFree(NUANIMPCOBJECTS_s *objects);

#endif /* NUANIMPC_OBJECTS_H */
