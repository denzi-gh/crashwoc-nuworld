/* The reader of a level's NAME.AMT (src/port/nuanimpc/objects.c) against docs/anm-spec.md: the same text,
   values and refusals as crashWoCEditor/tests/test_anm_txt.py.

     nuworld_test_nuanimpc_objects [FILE...]    the checks below; then each file must read */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port/nuanimpc/nuanimpc_objects.h"

static int failures;

#define CHECK(x)                                                                                                     \
    do {                                                                                                             \
        if (!(x)) {                                                                                                  \
            fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #x);                                                 \
            failures++;                                                                                              \
        }                                                                                                            \
    } while (0)

static const char LEVEL[] =
    "; a level\n"
    "object {\n"
    "    name        lift_platform_with_a_long_name\n"
    "    trigger     proximity_once\n"
    "    switch      3\n"
    "    distance    5\n"
    "    delay       0.5\n"
    "    particle {\n"
    "        name    smoke\n"
    "        rate    2\n"
    "        only_moving\n"
    "        pos     0 1 -2\n"
    "        rot_y   90\n"
    "    }\n"
    "    particle {\n"
    "        name    sparks\n"
    "        rate    -4\n"
    "    }\n"
    "    sound {\n"
    "        name    clank\n"
    "        every   50\n"
    "    }\n"
    "    sound {\n"
    "        name    thud\n"
    "        at      12.5\n"
    "        pos     1 0 0\n"
    "    }\n"
    "    bounce      1.5 0.25 0.125\n"
    "}\r\n"
    "object {\n"
    "    name        door\n"
    "}\n";

static NUANIMPCOBJECTS_s *read_text(const char *text, NUCOREPCERROR_s *error)
{
    return NuAnimPCObjectsRead(text, strlen(text), "LEVEL.AMT", error);
}

static void test_words(void)
{
    NUCOREPCERROR_s error;
    NUANIMPCOBJECTS_s *objects = read_text(LEVEL, &error);
    CHECK(objects != NULL);
    if (!objects) {
        fprintf(stderr, "  %s\n", error.text);
        return;
    }
    CHECK(objects->count == 2);
    const NUANIMPCOBJECT_s *lift = &objects->objects[0], *door = &objects->objects[1];
    CHECK(strcmp(lift->name, "lift_platform_with_a_long_name") == 0);
    CHECK(lift->trigger == NUANIMPC_TRIGGER_PROXIMITY_ONCE && lift->switch_number == 3);
    CHECK(lift->distance == 5 && lift->delay == 0.5f);
    CHECK(lift->particle_count == 2 && lift->sound_count == 2);
    const NUANIMPCPARTICLE_s *smoke = &lift->particles[0], *sparks = &lift->particles[1];
    CHECK(strcmp(smoke->name, "smoke") == 0 && smoke->rate == 2 && smoke->only_moving);
    CHECK(smoke->pos[0] == 0 && smoke->pos[1] == 1 && smoke->pos[2] == -2 && smoke->rot_y == 90 && smoke->rot_z == 0);
    CHECK(sparks->rate == -4 && !sparks->only_moving && sparks->pos[1] == 0);
    CHECK(lift->sounds[0].repeats && lift->sounds[0].timing == 50);
    CHECK(!lift->sounds[1].repeats && lift->sounds[1].timing == 12.5f && lift->sounds[1].pos[0] == 1);
    CHECK(lift->bounce[0] == 1.5f && lift->bounce[1] == 0.25f && lift->bounce[2] == 0.125f);
    /* What the file does not say. */
    CHECK(door->trigger == NUANIMPC_TRIGGER_NONE && door->switch_number == NUANIMPC_NO_SWITCH);
    CHECK(door->particle_count == 0 && door->sound_count == 0 && door->bounce[0] == 0);
    NuAnimPCObjectsFree(objects);
    NuAnimPCObjectsFree(NULL);
    objects = read_text("; a level with nothing that moves\n", NULL);
    CHECK(objects != NULL && objects->count == 0);
    NuAnimPCObjectsFree(objects);
}

static void refused(const char *text, const char *reason)
{
    NUCOREPCERROR_s error;
    NUANIMPCOBJECTS_s *objects = read_text(text, &error);
    if (objects || !strstr(error.text, reason) || !strstr(error.text, "LEVEL.AMT")) {
        fprintf(stderr, "refused \"%s\": %s\n", reason, objects ? "was read" : error.text);
        failures++;
    }
    NuAnimPCObjectsFree(objects);
}

static void test_refused(void)
{
    refused("object {\n trigger play\n}\n", "object 1 (no name): no name");
    refused("object {\n name a\n trigger sometimes\n}\n", "sometimes");
    refused("object {\n name a\n particle {\n  rate 1\n }\n}\n", "particle 1 has no name");
    refused("object {\n name a\n sound {\n  name s\n }\n}\n", "needs one of every and at");
    refused("object {\n name a\n sound {\n  name s\n  every 5\n  at 2\n }\n}\n", "needs one of every and at");
    refused("object {\n name a\n sound {\n  name s\n  every .5\n }\n}\n", "at least one frame");
    refused("object {\n name a\n sound {\n  name s\n  every 2147483648\n }\n}\n", "below 2^31 frames");
    refused("object {\n name a\n sound {\n  name s\n  every nan\n }\n}\n", "at least one frame");
    refused("object {\n name a\n speed 2\n}\n", "unknown word 'speed'");
    refused("object {\n name a\n bounce 1 2\n}\n", "bounce");
    refused("object {\n name a\n", "not closed");
}

static void test_obt(void)
{
    const char text[] =
        "obj 1\nsource_hz 50\nobject {\n scene main\n legacy_record 1\n legacy_special lift\n"
        " motion path path_1\n origin 1 2 3\n trigger terrain_once\n delay .1\n"
        " playback ping_pong once\n speed  .2\n start_offset -.02\n pause .4\n bounce -.1 .2 .3\n"
        " particle {\n  name dust\n  rate -2\n  only_moving\n }\n"
        " sound {\n  name clank\n  at .125\n  direction both\n }\n"
        " sound {\n  name pulse\n  every .5\n  clock level\n }\n}\n";
    NUCOREPCERROR_s error;
    NUANIMPCOBJECTS_s *objects = NuAnimPCObjectsReadOBT(text, sizeof(text) - 1, "LEVEL.OBT", &error);
    CHECK(objects && objects->source_hz == 50 && objects->count == 1);
    if (objects) {
        const NUANIMPCOBJECT_s *o = &objects->objects[0];
        CHECK(o->legacy_record == 1 && strcmp(o->path, "path_1") == 0 && o->origin[2] == 3);
        CHECK(o->trigger == NUANIMPC_TRIGGER_TERRAIN_ONCE && o->delay == .1f && o->pause == .4f);
        CHECK(o->oscillates && !o->repeats && o->start_offset == -.02f && o->bounce[1] == .2f);
        CHECK(o->particle_count == 1 && o->particles[0].rate == -2 && o->particles[0].only_moving);
        CHECK(o->sound_count == 2 && o->sounds[0].timing == .125f && o->sounds[0].direction == 1);
        CHECK(o->sounds[1].repeats && o->sounds[1].timing == .5f && o->sounds[1].clock == 1);
    }
    NuAnimPCObjectsFree(objects);
    char bad[sizeof(text)];
    memcpy(bad, text, sizeof(text));
    memcpy(strstr(bad, "speed  .2") + 6, "nan", 3);
    objects = NuAnimPCObjectsReadOBT(bad, sizeof(bad) - 1, "LEVEL.OBT", &error);
    CHECK(!objects && strstr(error.text, "OBT object"));
    NuAnimPCObjectsFree(objects);
}

static int read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    char *text = f ? malloc(1 << 20) : NULL;
    size_t size = text ? fread(text, 1, 1 << 20, f) : 0;
    if (f) {
        fclose(f);
    }
    NUCOREPCERROR_s error = { "" };
    NUANIMPCOBJECTS_s *objects = text ? NuAnimPCObjectsRead(text, size, path, &error) : NULL;
    free(text);
    if (!objects) {
        fprintf(stderr, "%s\n", error.text[0] ? error.text : path);
        return 1;
    }
    printf("%s: %u objects\n", path, objects->count);
    NuAnimPCObjectsFree(objects);
    return 0;
}

int main(int argc, char **argv)
{
    test_words();
    test_refused();
    test_obt();
    for (int i = 1; i < argc; i++) {
        failures += read_file(argv[i]);
    }
    if (failures) {
        fprintf(stderr, "nuanimpc-objects: %d checks failed\n", failures);
        return 1;
    }
    printf("nuanimpc-objects: all checks passed\n");
    return 0;
}
