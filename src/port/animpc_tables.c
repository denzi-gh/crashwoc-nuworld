/* A character's .TXT (docs/anp-spec.md, paragraph 11) in place of the game's animation tables.

   The game picks a character's table in LoadCharacterModels (game/creature.c) and loads each of its entries. A
   patch there asks nw_animpc_table first: when the character has a .TXT beside its model, the table handed back
   is made from it, with the clips the .TXT loads in the level being loaded, in its order. The game then goes on
   as it always did. A clip of the table is the game's own .ani and .bsa, a .ANP beside them, or a .ANP alone
   (animpc.c). The events a .TXT gives a clip happen as the game moves the clip on (UpdateAnimPacket). */
#include <SDL3/SDL.h>

#include "game/creature.h"
#include "platform/log.h"
#include "port/animpc.h"
#include "port/animpc_internal.h"
#include "port/nuanimpc/nuanimpc_actions.h"
#include "port/rev.h"
#include "port/signals.h"

#define PATH_MAX_CHARS 256
#define ALL_LEVELS 0xFFFFFFFFFFFFFFFFULL
#define GAME_ACTIONS 118 /* the actions a model has room for (struct CharacterModel) */
#define TXT_EXTENSION ".txt"
#define CLIP_EXTENSION ".anp"
#define JOINTS_EXTENSION ".ani"
#define SHAPES_EXTENSION ".bsa"

/* struct animlist.flags (game/creature.c). */
enum { TABLE_CYCLE = 0x01, TABLE_JOINTS = 0x02, TABLE_SHAPES = 0x04, TABLE_IDLE = 0x08, TABLE_SPEED_BY_DISTANCE = 0x10 };

extern int nw_hz; /* the game's ticks a second: 50 or 60 (src/port/hz.c) */
int NuFileSize(char *fname); /* nucore/nufile.c: -1 for a file the open archive and the disc do not have */
void UpdateAnimPacket__retail(struct CharacterModel *mod, AnimPacket *anim, float dt, float xz_distance);

/* A table made from a .TXT: its entries, each from the clip of the .TXT at the same place in clips. */
typedef struct MadeTable {
    struct animlist *entries;
    const NUANIMPCACTION_s **clips;
    unsigned count;
    NUANIMPCACTIONS_s *actions; /* the .TXT, where the strings live */
} MadeTable;

static MadeTable *tables;
static unsigned table_count;

void nw_animpc_tables_free(void)
{
    for (unsigned i = 0; i < table_count; i++) {
        SDL_free(tables[i].entries);
        SDL_free(tables[i].clips);
        NuAnimPCActionsFree(tables[i].actions);
    }
    SDL_free(tables);
    tables = NULL;
    table_count = 0;
}

/* A blend's length in the game's ticks. A .TXT gives it in sixtieths of a second; the game's own tables hold
   ticks, and at 50 a second they hold the whole ticks that fit (20 sixtieths are 16 ticks). */
static u8 blend_ticks(float sixtieths)
{
    float ticks = nw_hz == 60 ? SDL_roundf(sixtieths) : SDL_floorf(sixtieths * 50.0f / 60.0f);
    return (u8)SDL_clamp(ticks, 0.0f, 255.0f);
}

/* The last part of a path: a level is named as its folder. */
static const char *last_part(const char *path)
{
    const char *part = path;
    for (const char *p = path; *p; p++) {
        if (*p == '\\' || *p == '/') {
            part = p + 1;
        }
    }
    return part;
}

static NUANIMPCACTIONS_s *read_txt(const char *path)
{
    size_t size;
    char *text = nw_animpc_read(path, &size);
    if (!text) {
        return NULL;
    }
    NUCOREPCERROR_s error;
    NUANIMPCACTIONS_s *actions = NuAnimPCActionsRead(text, size, path, &error);
    SDL_free(text);
    if (!actions) {
        nw_log_warn(NW_LOG_LOAD, "animpc: %s", error.text);
    }
    return actions;
}

/* The character's .TXT: beside its model, with the model's name. One named for the game's revision being played
   (CRASH.1.03.TXT) comes first: the revisions differ in a few clips. */
static NUANIMPCACTIONS_s *read_actions(const struct CharacterData *character, char *path, size_t path_size)
{
    SDL_snprintf(path, path_size, "chars\\%s\\%s.%s" TXT_EXTENSION, character->path, character->file, nw_rev_name());
    NUANIMPCACTIONS_s *actions = read_txt(path);
    if (!actions) {
        SDL_snprintf(path, path_size, "chars\\%s\\%s" TXT_EXTENSION, character->path, character->file);
        actions = read_txt(path);
    }
    return actions;
}

/* The clip's file as the game will ask for it: after the folder it prepends. A file from CHARS (it starts with a
   backslash) must be inside that folder; NULL when it is not. */
static const char *file_in_folder(const char *file, const char *folder)
{
    if (file[0] != '\\') {
        return file;
    }
    char full[PATH_MAX_CHARS];
    SDL_snprintf(full, sizeof(full), "chars%s", file);
    size_t length = SDL_strlen(folder);
    return SDL_strncasecmp(full, folder, length) == 0 ? file + (length - SDL_strlen("chars")) : NULL;
}

static bool game_has(const char *folder, const char *file, const char *extension)
{
    char path[PATH_MAX_CHARS];
    SDL_snprintf(path, sizeof(path), "%s%s%s", folder, file, extension);
    return NuFileSize(path) >= 0;
}

/* Which parts of a clip there are to load: those of its .ANP, and those the game has a file of. */
static void clip_parts(const char *folder, const char *file, bool *joints, bool *shapes)
{
    char clip[PATH_MAX_CHARS];
    bool clip_joints = false, clip_shapes = false;
    SDL_snprintf(clip, sizeof(clip), "%s%s" CLIP_EXTENSION, folder, file);
    nw_animpc_clip_parts(clip, &clip_joints, &clip_shapes);
    *joints = clip_joints || game_has(folder, file, JOINTS_EXTENSION);
    *shapes = clip_shapes || game_has(folder, file, SHAPES_EXTENSION);
}

/* One entry of the game's table for a clip; false when there is nothing to load for it (said in the log). */
static bool table_entry(const NUANIMPCACTION_s *action, const char *folder, const char *txt, struct animlist *out)
{
    const char *file = file_in_folder(action->file, folder);
    bool joints = false, shapes = false;
    if (file) {
        clip_parts(folder, file, &joints, &shapes);
    }
    shapes = shapes && !action->joints_only;
    if (!joints && !shapes) {
        nw_log_warn(NW_LOG_LOAD, "animpc: %s: no clip for %s", txt, action->file);
        return false;
    }
    *out = (struct animlist){
        .file = (char *)file,
        .action = (short)action->action,
        .blend_in_frames = blend_ticks(action->blend_in),
        .blend_out_frames = blend_ticks(action->blend_out),
        .speed = action->speed,
        .flags = (u16)((action->cycle ? TABLE_CYCLE : 0) | (joints ? TABLE_JOINTS : 0) | (shapes ? TABLE_SHAPES : 0) |
                       (action->idle ? TABLE_IDLE : 0) | (action->speed_by_distance ? TABLE_SPEED_BY_DISTANCE : 0)),
        .pad1 = -1,
        .pad2 = -1,
        .levbits = ALL_LEVELS,
    };
    return true;
}

/* The table for the level: the .TXT's clips that load there, in its order, closed by an entry without a file. */
static bool make_table(MadeTable *table, const char *folder, const char *level, const char *txt)
{
    const NUANIMPCACTIONS_s *actions = table->actions;
    table->entries = SDL_calloc(actions->count + 1, sizeof(*table->entries));
    table->clips = SDL_calloc(actions->count + 1, sizeof(*table->clips));
    for (uint32_t i = 0; table->entries && table->clips && i < actions->count; i++) {
        const NUANIMPCACTION_s *action = &actions->actions[i];
        if (action->action < GAME_ACTIONS && NuAnimPCActionLoadedIn(action, level) &&
            table_entry(action, folder, txt, &table->entries[table->count])) {
            table->clips[table->count++] = action;
        }
    }
    return table->entries && table->clips;
}

static bool keep_table(const MadeTable *table)
{
    MadeTable *more = SDL_realloc(tables, (table_count + 1) * sizeof(*more));
    if (more) {
        tables = more;
        tables[table_count++] = *table;
    }
    return more != NULL;
}

struct animlist *nw_animpc_table(int character, const char *folder, const char *level_path, struct animlist *table)
{
    if (!nw_animpc_enabled() || character < 0 || character >= (int)SDL_arraysize(CData)) {
        return table;
    }
    char txt[PATH_MAX_CHARS];
    MadeTable made = { .actions = read_actions(&CData[character], txt, sizeof(txt)) };
    if (!made.actions) {
        return table;
    }
    if (!make_table(&made, folder, last_part(level_path), txt) || !keep_table(&made)) {
        SDL_free(made.entries);
        SDL_free(made.clips);
        NuAnimPCActionsFree(made.actions);
        return table;
    }
    nw_log_info(NW_LOG_LOAD, "animpc: %s gives %s its %u clips", txt, CData[character].name, made.count);
    return made.entries;
}

/* Events. */

/* The clip of the .TXT an entry of the game's table was made from; NULL for an entry of the game's own tables. */
static const NUANIMPCACTION_s *clip_of(const struct animlist *entry)
{
    for (unsigned i = 0; entry && i < table_count; i++) {
        if (entry >= tables[i].entries && entry < tables[i].entries + tables[i].count) {
            return tables[i].clips[entry - tables[i].entries];
        }
    }
    return NULL;
}

/* Whether a clip that went from one time to another passed a frame; a clip that started again passed the frames
   after the first time and those up to the second. */
static bool passed(float from, float to, float frame)
{
    return from <= to ? frame > from && frame <= to : frame > from || frame <= to;
}

/* An event happens: the signal of its name counts it (port/signals.h), for whatever watches that signal. */
static void happen(const NUANIMPCEVENT_s *event)
{
    float *count = nw_signal(event->name);
    if (count) {
        *count += 1;
    }
}

void UpdateAnimPacket(struct CharacterModel *mod, AnimPacket *anim, float dt, float xz_distance)
{
    bool playing = mod && anim && !anim->blend && anim->action >= 0 && anim->action < GAME_ACTIONS;
    short action = playing ? anim->action : -1;
    float before = playing ? anim->anim_time : 0;
    UpdateAnimPacket__retail(mod, anim, dt, xz_distance);
    if (!table_count || !playing || anim->blend || anim->action != action) {
        return;
    }
    const NUANIMPCACTION_s *clip = clip_of(mod->animlist[action]);
    for (uint32_t i = 0; clip && anim->anim_time != before && i < clip->event_count; i++) {
        if (passed(before, anim->anim_time, clip->events[i].frame)) {
            happen(&clip->events[i]);
        }
    }
}
