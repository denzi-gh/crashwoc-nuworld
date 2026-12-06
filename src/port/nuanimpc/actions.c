/* The .TXT beside a character's model (docs/anp-spec.md, paragraph 11), read into NUANIMPCACTIONS_s: the
   vocabulary, a small function a word, in the order of the spec's table. The words, their values and their order
   are the same as crashWoCEditor/char_txt.py's VOCABULARY. */
#include "port/nuanimpc/nuanimpc_actions.h"
#include "port/nucorepc/nucorepc_txt.h"

#define DEFAULT_SPEED 1.0f

#define ACTIONS(target) ((NUANIMPCACTIONS_s *)(target))
#define ACTION(target) ((NUANIMPCACTION_s *)(target))

/* Words of one value or none, into a field of the clip being read. */
#define FLAG(word)                                                                                                   \
    static bool word_##word(NUCOREPCTXT_s *txt, void *t)                                                             \
    {                                                                                                                \
        (void)txt;                                                                                                   \
        ACTION(t)->word = true;                                                                                      \
        return true;                                                                                                 \
    }
#define VALUE(word, reader)                                                                                          \
    static bool word_##word(NUCOREPCTXT_s *txt, void *t)                                                             \
    {                                                                                                                \
        return reader(txt, &ACTION(t)->word);                                                                        \
    }

static bool word_file(NUCOREPCTXT_s *txt, void *t)
{
    ACTION(t)->has_file = true;
    return NuCorePCTxtString(txt, &ACTION(t)->file);
}

static bool word_action(NUCOREPCTXT_s *txt, void *t)
{
    NUANIMPCACTION_s *action = ACTION(t);
    action->has_action = true;
    if (!NuCorePCTxtInt(txt, &action->action)) {
        return false;
    }
    return action->action >= 0 || NuCorePCTxtFail(txt, "action %d", action->action);
}

VALUE(speed, NuCorePCTxtFloat)

static bool read_blend(NUCOREPCTXT_s *txt, float *frames)
{
    if (!NuCorePCTxtFloat(txt, frames)) {
        return false;
    }
    return *frames >= 0 || NuCorePCTxtFail(txt, "a blend of less than no frames");
}

static bool word_blend_in(NUCOREPCTXT_s *txt, void *t)
{
    return read_blend(txt, &ACTION(t)->blend_in);
}

static bool word_blend_out(NUCOREPCTXT_s *txt, void *t)
{
    return read_blend(txt, &ACTION(t)->blend_out);
}

FLAG(cycle)
FLAG(idle)
FLAG(speed_by_distance)
FLAG(joints_only)

/* The names that follow on the line, at least one. levels and except_levels fill the same list. */
static bool read_levels(NUCOREPCTXT_s *txt, NUANIMPCACTION_s *action, bool except)
{
    if (action->has_levels) {
        return NuCorePCTxtFail(txt, "levels and except_levels together");
    }
    action->has_levels = true;
    action->except_levels = except;
    do {
        const char **name = NUCOREPC_PUSH(txt, action->levels, action->level_count);
        if (!name || !NuCorePCTxtString(txt, name)) {
            return false;
        }
    } while (NuCorePCTxtMore(txt));
    return true;
}

static bool word_levels(NUCOREPCTXT_s *txt, void *t)
{
    return read_levels(txt, ACTION(t), false);
}

static bool word_except_levels(NUCOREPCTXT_s *txt, void *t)
{
    return read_levels(txt, ACTION(t), true);
}

static bool word_event(NUCOREPCTXT_s *txt, void *t)
{
    NUANIMPCACTION_s *action = ACTION(t);
    NUANIMPCEVENT_s *event = NUCOREPC_PUSH(txt, action->events, action->event_count);
    return event && NuCorePCTxtString(txt, &event->name) && NuCorePCTxtFloat(txt, &event->frame);
}

#define WORD(word) { .name = #word, .read = word_##word }
#define REPEATED(word) { .name = #word, .read = word_##word, .repeat = true }
#define VOCABULARY(words) { words, sizeof(words) / sizeof(*(words)) }

static const NUCOREPCWORD_s anim_words[] = {
    WORD(file), WORD(action), WORD(speed), WORD(blend_in), WORD(blend_out),
    WORD(cycle), WORD(idle), WORD(speed_by_distance), WORD(joints_only),
    WORD(levels), WORD(except_levels), REPEATED(event),
};
static const NUCOREPCVOCABULARY_s anim_vocabulary = VOCABULARY(anim_words);

static void *open_anim(NUCOREPCTXT_s *txt, void *t)
{
    NUANIMPCACTIONS_s *actions = ACTIONS(t);
    NUANIMPCACTION_s *action = NUCOREPC_PUSH(txt, actions->actions, actions->count);
    if (action) {
        action->speed = DEFAULT_SPEED;
    }
    return action;
}

static const NUCOREPCWORD_s file_words[] = {
    { .name = "anim", .open = open_anim, .block = &anim_vocabulary, .repeat = true },
};
static const NUCOREPCVOCABULARY_s file_vocabulary = VOCABULARY(file_words);

/* What a clip must have, checked when the whole file is read: the reason names the clip, not a line. */
static bool check_actions(const NUANIMPCACTIONS_s *actions, const char *where, NUCOREPCERROR_s *error)
{
    for (uint32_t i = 0; i < actions->count; i++) {
        const NUANIMPCACTION_s *action = &actions->actions[i];
        if (!action->has_file) {
            return NuCorePCFail(error, "%s: anim %u: no file", where, i + 1);
        }
        if (!action->has_action) {
            return NuCorePCFail(error, "%s: anim %u (%s): no action", where, i + 1, action->file);
        }
    }
    return true;
}

NUANIMPCACTIONS_s *NuAnimPCActionsRead(const char *text, size_t size, const char *where, NUCOREPCERROR_s *error)
{
    NUCOREPCERROR_s ignored;
    error = error ? error : &ignored;
    error->text[0] = '\0';
    where = where ? where : "<txt>";
    NUCOREPCARENA_s *arena = NuCorePCArenaCreate();
    NUANIMPCACTIONS_s *actions = arena ? NuCorePCArenaAlloc(arena, 1, sizeof(*actions)) : NULL;
    if (!actions) {
        NuCorePCArenaDestroy(arena);
        NuCorePCFail(error, "out of memory");
        return NULL;
    }
    actions->arena = arena;
    NUCOREPCTXT_s txt = { .text = text, .size = size, .where = where, .arena = arena, .error = error };
    if (!NuCorePCTxtRead(&txt, &file_vocabulary, actions) || !check_actions(actions, where, error)) {
        NuCorePCArenaDestroy(arena);
        return NULL;
    }
    return actions;
}

void NuAnimPCActionsFree(NUANIMPCACTIONS_s *actions)
{
    if (actions) {
        NuCorePCArenaDestroy(actions->arena); /* the list lives in its own arena */
    }
}

/* Two names the same but for their ASCII letters' case. */
static bool same_name(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a;
        char y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
        if (x != y) {
            return false;
        }
    }
    return *a == *b;
}

bool NuAnimPCActionLoadedIn(const NUANIMPCACTION_s *action, const char *level)
{
    bool named = false;
    for (uint32_t i = 0; i < action->level_count && !named; i++) {
        named = same_name(action->levels[i], level);
    }
    return action->has_levels ? named != action->except_levels : true;
}

const NUANIMPCACTION_s *NuAnimPCActionsFind(const NUANIMPCACTIONS_s *actions, int32_t action, const char *level)
{
    for (uint32_t i = 0; i < actions->count; i++) {
        const NUANIMPCACTION_s *candidate = &actions->actions[i];
        if (candidate->action == action && NuAnimPCActionLoadedIn(candidate, level)) {
            return candidate;
        }
    }
    return NULL;
}
