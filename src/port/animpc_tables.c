/* A character's .TXT (docs/anp-spec.md, paragraph 11) in place of the game's animation tables.

   The game picks a character's table in LoadCharacterModels (game/creature.c) and loads each of its entries. A
   patch there asks nw_animpc_table first: when the character has a .TXT beside its model, the table handed back
   is made from it, with the clips the .TXT loads in the level being loaded, in its order. The game then goes on
   as it always did, and what it loads are those clips (animpc.c). */
#include <SDL3/SDL.h>

#include "game/creature.h"
#include "platform/log.h"
#include "port/animpc.h"
#include "port/animpc_internal.h"
#include "port/nuanimpc/nuanimpc_actions.h"

#define PATH_MAX_CHARS 256
#define ALL_LEVELS 0xFFFFFFFFFFFFFFFFULL
#define GAME_ACTIONS 118 /* the actions a model has room for (struct CharacterModel) */
#define TXT_EXTENSION ".txt"
#define CLIP_EXTENSION ".anp"

/* struct animlist.flags (game/creature.c). */
enum { TABLE_CYCLE = 0x01, TABLE_JOINTS = 0x02, TABLE_SHAPES = 0x04, TABLE_IDLE = 0x08, TABLE_SPEED_BY_DISTANCE = 0x10 };

extern int nw_hz; /* the game's ticks a second: 50 or 60 (src/port/hz.c) */

/* A blend's length in the game's ticks. A .TXT gives it in sixtieths of a second; the game's own tables hold
   ticks, and at 50 a second they hold the whole ticks that fit (20 sixtieths are 16 ticks). */
static u8 blend_ticks(float sixtieths)
{
    float ticks = nw_hz == 60 ? SDL_roundf(sixtieths) : SDL_floorf(sixtieths * 50.0f / 60.0f);
    return (u8)SDL_clamp(ticks, 0.0f, 255.0f);
}

/* A table made from a .TXT, and the .TXT its strings live in. */
typedef struct MadeTable {
    struct animlist *entries;
    NUANIMPCACTIONS_s *actions;
} MadeTable;

static MadeTable *tables;
static unsigned table_count;

void nw_animpc_tables_free(void)
{
    for (unsigned i = 0; i < table_count; i++) {
        SDL_free(tables[i].entries);
        NuAnimPCActionsFree(tables[i].actions);
    }
    SDL_free(tables);
    tables = NULL;
    table_count = 0;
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

/* The character's .TXT: beside its model, with the model's name. */
static NUANIMPCACTIONS_s *read_actions(const struct CharacterData *character, char *path, size_t path_size)
{
    SDL_snprintf(path, path_size, "chars\\%s\\%s" TXT_EXTENSION, character->path, character->file);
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

/* One entry of the game's table for a clip; false when the clip cannot be loaded (said in the log). */
static bool table_entry(const NUANIMPCACTION_s *action, const char *folder, const char *txt, struct animlist *out)
{
    const char *file = file_in_folder(action->file, folder);
    char clip[PATH_MAX_CHARS];
    bool joints = false, shapes = false;
    if (file) {
        SDL_snprintf(clip, sizeof(clip), "%s%s" CLIP_EXTENSION, folder, file);
    }
    if (!file || !nw_animpc_clip_parts(clip, &joints, &shapes)) {
        nw_log_warn(NW_LOG_LOAD, "animpc: %s: no clip for %s", txt, action->file);
        return false;
    }
    shapes = shapes && !action->joints_only;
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
static struct animlist *make_entries(const NUANIMPCACTIONS_s *actions, const char *folder, const char *level,
                                     const char *txt, unsigned *count)
{
    struct animlist *entries = SDL_calloc(actions->count + 1, sizeof(*entries));
    *count = 0;
    for (uint32_t i = 0; entries && i < actions->count; i++) {
        const NUANIMPCACTION_s *action = &actions->actions[i];
        if (action->action < GAME_ACTIONS && NuAnimPCActionLoadedIn(action, level) &&
            table_entry(action, folder, txt, &entries[*count])) {
            (*count)++;
        }
    }
    return entries;
}

static bool keep_table(struct animlist *entries, NUANIMPCACTIONS_s *actions)
{
    MadeTable *more = SDL_realloc(tables, (table_count + 1) * sizeof(*more));
    if (more) {
        tables = more;
        tables[table_count++] = (MadeTable){ entries, actions };
    }
    return more != NULL;
}

struct animlist *nw_animpc_table(int character, const char *folder, const char *level_path, struct animlist *table)
{
    if (!nw_animpc_enabled() || character < 0 || character >= (int)SDL_arraysize(CData)) {
        return table;
    }
    char txt[PATH_MAX_CHARS];
    NUANIMPCACTIONS_s *actions = read_actions(&CData[character], txt, sizeof(txt));
    if (!actions) {
        return table;
    }
    unsigned count;
    struct animlist *entries = make_entries(actions, folder, last_part(level_path), txt, &count);
    if (!entries || !keep_table(entries, actions)) {
        SDL_free(entries);
        NuAnimPCActionsFree(actions);
        return table;
    }
    nw_log_info(NW_LOG_LOAD, "animpc: %s gives %s its %u clips", txt, CData[character].name, count);
    return entries;
}
