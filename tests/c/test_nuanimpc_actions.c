/* The reader of a character's .TXT (src/port/nuanimpc/actions.c) against docs/anp-spec.md, paragraph 11: the same
   text and values as crashWoCEditor/tests/test_char_txt.py, and the same refusals.

     nuworld_test_nuanimpc_actions                  the checks below
     nuworld_test_nuanimpc_actions --dump FILE...   each file's clips, a line a clip, for a comparison with
                                                    crashWoCEditor's char_txt.py */
#include <fenv.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port/nuanimpc/nuanimpc_actions.h"

static int failures;

#define CHECK(x)                                                                                                     \
    do {                                                                                                             \
        if (!(x)) {                                                                                                  \
            fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #x);                                                 \
            failures++;                                                                                              \
        }                                                                                                            \
    } while (0)

static const char CRASH[] =
    "; Crash Bandicoot\n"
    "anim {\n"
    "    file        a\\walk\n"
    "    action      116\n"
    "    speed       1.2\n"
    "    blend_in    5\n"
    "    blend_out   2.5\n"
    "    cycle\n"
    "    speed_by_distance\n"
    "    joints_only\n"
    "    event       step_left   6\n"
    "    event       \"step right\" 22.5\n"
    "}\r\n"
    "anim {\n"
    "    file        c\\glide\n"
    "    action      30\n"
    "    idle\n"
    "    levels      weath_a Weath_B\n"
    "}\n"
    "anim {\n"
    "    file        a\\fall\n"
    "    action      30\n"
    "    except_levels   space\n"
    "}\n";

static NUANIMPCACTIONS_s *read_text(const char *text, NUCOREPCERROR_s *error)
{
    return NuAnimPCActionsRead(text, strlen(text), "CRASH.TXT", error);
}

static void test_words(void)
{
    NUCOREPCERROR_s error;
    NUANIMPCACTIONS_s *actions = read_text(CRASH, &error);
    CHECK(actions != NULL);
    if (!actions) {
        fprintf(stderr, "  %s\n", error.text);
        return;
    }
    CHECK(actions->count == 3);
    const NUANIMPCACTION_s *walk = &actions->actions[0], *glide = &actions->actions[1];
    CHECK(strcmp(walk->file, "a\\walk") == 0 && walk->action == 116);
    CHECK(walk->speed == 1.2f && walk->blend_in == 5 && walk->blend_out == 2.5f);
    CHECK(walk->cycle && walk->speed_by_distance && walk->joints_only && !walk->idle);
    CHECK(walk->event_count == 2 && strcmp(walk->events[0].name, "step_left") == 0 && walk->events[0].frame == 6);
    CHECK(strcmp(walk->events[1].name, "step right") == 0 && walk->events[1].frame == 22.5f);
    CHECK(!walk->has_levels && walk->level_count == 0);
    CHECK(glide->speed == 1 && glide->blend_in == 0 && glide->blend_out == 0); /* what the file does not say */
    CHECK(glide->idle && !glide->cycle && glide->event_count == 0);
    CHECK(glide->level_count == 2 && !glide->except_levels && strcmp(glide->levels[1], "Weath_B") == 0);
    NuAnimPCActionsFree(actions);
    NuAnimPCActionsFree(NULL);
}

static void test_levels(void)
{
    NUANIMPCACTIONS_s *actions = read_text(CRASH, NULL);
    CHECK(actions != NULL);
    if (!actions) {
        return;
    }
    const NUANIMPCACTION_s *walk = &actions->actions[0], *glide = &actions->actions[1], *fall = &actions->actions[2];
    CHECK(NuAnimPCActionLoadedIn(walk, "anywhere"));
    CHECK(NuAnimPCActionLoadedIn(glide, "weath_b") && NuAnimPCActionLoadedIn(glide, "WEATH_A"));
    CHECK(!NuAnimPCActionLoadedIn(glide, "weath") && !NuAnimPCActionLoadedIn(glide, "weath_ab"));
    CHECK(NuAnimPCActionLoadedIn(fall, "weath_a") && !NuAnimPCActionLoadedIn(fall, "Space"));
    /* Two clips for action 30: the first that is loaded in the level. */
    CHECK(NuAnimPCActionsFind(actions, 30, "weath_a") == glide);
    CHECK(NuAnimPCActionsFind(actions, 30, "cold_a") == fall);
    CHECK(NuAnimPCActionsFind(actions, 30, "space") == NULL);
    CHECK(NuAnimPCActionsFind(actions, 116, "space") == walk);
    CHECK(NuAnimPCActionsFind(actions, 7, "space") == NULL);
    NuAnimPCActionsFree(actions);
}

static void test_empty(void)
{
    NUANIMPCACTIONS_s *actions = read_text("; a character without animations\n", NULL);
    CHECK(actions != NULL && actions->count == 0);
    NuAnimPCActionsFree(actions);
}

/* The game's thread rounds towards zero, as the PS2 does: a number of a .TXT must read the same there. */
static void test_numbers_whatever_the_rounding(void)
{
    fesetround(FE_TOWARDZERO);
    NUANIMPCACTIONS_s *actions = read_text("anim {\n file walk\n action 1\n speed 1.6\n blend_in 0.1\n}\n", NULL);
    CHECK(fegetround() == FE_TOWARDZERO);
    fesetround(FE_TONEAREST);
    CHECK(actions != NULL);
    if (actions) {
        CHECK(actions->actions[0].speed == 1.6f && actions->actions[0].blend_in == 0.1f);
    }
    NuAnimPCActionsFree(actions);
}

static void refused(const char *text, const char *reason)
{
    NUCOREPCERROR_s error;
    NUANIMPCACTIONS_s *actions = read_text(text, &error);
    if (actions || !strstr(error.text, reason) || !strstr(error.text, "CRASH.TXT")) {
        fprintf(stderr, "refused \"%s\": %s\n", reason, actions ? "was read" : error.text);
        failures++;
    }
    NuAnimPCActionsFree(actions);
}

static void test_refused(void)
{
    refused("anim {\n action 3\n}\n", "anim 1: no file");
    refused("anim {\n file a\\walk\n action 1\n}\nanim {\n file a\\run\n}\n", "anim 2 (a\\run): no action");
    refused("anim {\n file a\\walk\n action -1\n}\n", "action -1");
    refused("anim {\n file a\\walk\n action 1\n levels a\n except_levels b\n}\n", "levels and except_levels");
    refused("anim {\n file a\\walk\n action 1\n levels\n}\n", "levels");
    refused("anim {\n file a\\walk\n action 1\n blend_in -2\n}\n", "blend");
    refused("anim {\n file a\\walk\n action 1\n cycle_off\n}\n", "unknown word 'cycle_off'");
    refused("anim {\n file a\\walk\n action 1\n speed fast\n}\n", "fast");
    refused("anim {\n file a\\walk\n action 1\n cycle yes\n}\n", "unexpected 'yes'");
    refused("anim {\n file a\\walk\n file a\\run\n action 1\n}\n", "file twice");
    refused("anim a\\walk {\n action 1\n}\n", "anim opens a block");
    refused("anim {\n file a\\walk\n action 1\n", "not closed");
    refused("speed 2\n", "unknown word 'speed'");
}

/* For the comparison with the editor. */

static char *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *data = malloc(n > 0 ? (size_t)n : 1);
    *size = data ? fread(data, 1, (size_t)n, f) : 0;
    fclose(f);
    return data;
}

static void dump_action(const NUANIMPCACTION_s *a)
{
    printf("%s|%d|%.9g|%.9g|%.9g|%d%d%d%d|%s", a->file, a->action, a->speed, a->blend_in, a->blend_out, a->cycle,
           a->idle, a->speed_by_distance, a->joints_only, !a->has_levels ? "all" : a->except_levels ? "except" : "in");
    for (uint32_t i = 0; i < a->level_count; i++) {
        printf(" %s", a->levels[i]);
    }
    printf("|");
    for (uint32_t i = 0; i < a->event_count; i++) {
        printf("%s%s@%.9g", i ? " " : "", a->events[i].name, a->events[i].frame);
    }
    printf("\n");
}

static int dump(const char *path)
{
    size_t size;
    char *text = read_file(path, &size);
    NUCOREPCERROR_s error = { "" };
    NUANIMPCACTIONS_s *actions = text ? NuAnimPCActionsRead(text, size, path, &error) : NULL;
    free(text);
    if (!actions) {
        fprintf(stderr, "%s\n", error.text[0] ? error.text : path);
        return 1;
    }
    printf("# %s\n", path);
    for (uint32_t i = 0; i < actions->count; i++) {
        dump_action(&actions->actions[i]);
    }
    NuAnimPCActionsFree(actions);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "--dump") == 0) {
        int wrong = 0;
        for (int i = 2; i < argc; i++) {
            wrong += dump(argv[i]);
        }
        return wrong != 0;
    }
    test_words();
    test_levels();
    test_empty();
    test_numbers_whatever_the_rounding();
    test_refused();
    if (failures) {
        fprintf(stderr, "nuanimpc-actions: %d checks failed\n", failures);
        return 1;
    }
    printf("nuanimpc-actions: all checks passed\n");
    return 0;
}
