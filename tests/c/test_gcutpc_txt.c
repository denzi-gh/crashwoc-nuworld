/* The .TXT and MOVIES.TXT readers (src/port/gcutpc/config.c, movies.c) against docs/formats/cut-nxg.md: the same text and
   values as crashWoCEditor/tests/test_csp_txt.py, the same refusals, and the files the port ships.

     nuworld_test_gcutpc_txt <assets/levels> */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port/gcutpc/nugcutpc_config.h"

static int failures;

#define CHECK(x)                                                                                                     \
    do {                                                                                                             \
        if (!(x)) {                                                                                                  \
            fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #x);                                                 \
            failures++;                                                                                              \
        }                                                                                                            \
    } while (0)

static const char STATION[] =
    ";; a comment\n"
    "fpsec           30\n"
    "scene           main    levels\\b\\intro\\spacer.gsc\n"
    "play_beside     levels\\b\\intro2\\stationt    looping\n"
    "sfx             173     per_language\n"
    "sfx             12\n"
    "holdaudio\n"
    "light           0   dir -.5 -1 -.5   colour .4 .8 .4\n"
    "settings {\r\n"
    "    frame   690\n"
    "    nearclip    2\n"
    "}\n"
    "subtitle {\n"
    "    text        \"Hello; world\"\n"
    "    start_time  10\n"
    "    end_time    40.5\n"
    "    align       bottom\n"
    "}\n"
    "event           station.arrive  40\n"
    "next_cut_scene  levels\\b\\intro2\\corridor\n"
    "on_end          next\n";

static NUGCUTPCCONFIG_s *configure(const char *text, NUGCUTPCERROR_s *error)
{
    return NuGCutPCConfigure(text, strlen(text), "STATION.TXT", error);
}

static void test_read(void)
{
    NUGCUTPCERROR_s error;
    NUGCUTPCCONFIG_s *c = configure(STATION, &error);
    CHECK(c != NULL);
    if (!c) {
        fprintf(stderr, "  %s\n", error.text);
        return;
    }
    CHECK(c->fpsec == 30);
    CHECK(c->scene_count == 1 && strcmp(c->scenes[0].name, "main") == 0 &&
          strcmp(c->scenes[0].path, "levels\\b\\intro\\spacer.gsc") == 0);
    CHECK(c->beside_count == 1 && c->beside[0].looping);
    CHECK(c->sfx_count == 2);
    CHECK(c->sfx[0].id == 173 && c->sfx[0].per_language);
    CHECK(c->sfx[1].id == 12 && !c->sfx[1].per_language);
    CHECK(c->holdaudio && !c->looping);
    CHECK(c->light_count == 1 && c->lights[0].dir[0] == -0.5f && c->lights[0].colour[1] == 0.8f);
    CHECK(c->settings_count == 1 && c->settings[0].frame == 690 && c->settings[0].nearclip == 2);
    CHECK(isnan(c->settings[0].farclip));
    CHECK(c->subtitle_count == 1 && strcmp(c->subtitles[0].text, "Hello; world") == 0);
    CHECK(c->subtitles[0].end_time == 40.5f && c->subtitles[0].align == NUGCUTPC_ALIGN_BOTTOM);
    CHECK(c->subtitles[0].text_id == NUGCUTPC_NOT_GIVEN && c->subtitles[0].colour == NUGCUTPC_NOT_GIVEN);
    CHECK(c->event_count == 1 && strcmp(c->events[0].name, "station.arrive") == 0 && c->events[0].frame == 40);
    CHECK(strcmp(c->next_cut_scene, "levels\\b\\intro2\\corridor") == 0 && c->on_end == NUGCUTPC_END_NEXT);
    /* not given */
    CHECK(c->music == NUGCUTPC_NOT_GIVEN && c->render_group == NUGCUTPC_NOT_GIVEN && isnan(c->farclip));
    CHECK(!c->skip_given && isnan(c->ambient[0]));
    NuGCutPCConfigFree(c);
}

static void test_defaults(void)
{
    NUGCUTPCCONFIG_s *c = configure("", NULL);
    CHECK(c && c->fpsec == 30 && c->scene_count == 0 && c->on_end == NUGCUTPC_END_NOT_GIVEN);
    NuGCutPCConfigFree(c);
    c = configure("skip on to 800 hint 4\nats a.ats b.ats\ntex_anim 2 on\ntex_anim 4 off\n", NULL);
    CHECK(c && c->skip_given && c->skip_on && c->skip_to == 800 && c->skip_hint == 4);
    CHECK(c && c->ats_count == 2 && strcmp(c->ats[1], "b.ats") == 0);
    CHECK(c && c->tex_anim_count == 2 && c->tex_anim[0].on && !c->tex_anim[1].on && c->tex_anim[1].bit == 4);
    CHECK(c && c->wide_hold_count == 0 && c->storm == NUGCUTPC_STORM_NONE && !c->silhouette);
    NuGCutPCConfigFree(c);
    /* the port's own */
    c = configure("wide_hold CS_Tiny_group 784 872 783\nwide_hold CS_Dingo_group 1934 1975 1933\nstorm close\n"
                  "silhouette\n", NULL);
    CHECK(c && c->wide_hold_count == 2 && strcmp(c->wide_holds[1].character, "CS_Dingo_group") == 0);
    CHECK(c && c->wide_holds[0].from == 784 && c->wide_holds[0].to == 872 && c->wide_holds[0].at == 783);
    CHECK(c && c->storm == NUGCUTPC_STORM_CLOSE && c->silhouette);
    NuGCutPCConfigFree(c);
    c = configure("wide_lead nitros 330 410 locators 2 3 4\nwide_lead other 1 2\n", NULL);
    CHECK(c && c->wide_lead_count == 2 && strcmp(c->wide_leads[0].rigid, "nitros") == 0);
    CHECK(c && c->wide_leads[0].from == 330 && c->wide_leads[0].at == 410 && c->wide_leads[0].locator_count == 3);
    CHECK(c && c->wide_leads[0].locators[2] == 4 && c->wide_leads[1].locator_count == 0);
    NuGCutPCConfigFree(c);
    c = configure("widen fadePlane* 1.1\nwiden card 2\nroot_scale TTChar\n", NULL);
    CHECK(c && c->widen_count == 2 && strcmp(c->widens[0].rigid, "fadePlane*") == 0 && c->widens[1].factor == 2);
    CHECK(c && c->root_scale_count == 1 && strcmp(c->root_scales[0], "TTChar") == 0);
    NuGCutPCConfigFree(c);
    c = configure("widen card 0\n", NULL);
    CHECK(!c);
}

static void test_many(void)
{
    char text[64 * 40] = "";
    for (int i = 0; i < 64; i++) {
        char line[40];
        snprintf(line, sizeof(line), "character model%d.ghg name%d\n", i, i);
        strcat(text, line);
    }
    NUGCUTPCCONFIG_s *c = configure(text, NULL);
    CHECK(c && c->character_count == 64 && strcmp(c->characters[63].name, "name63") == 0);
    CHECK(c && strcmp(c->characters[0].path, "model0.ghg") == 0);
    NuGCutPCConfigFree(c);
}

/* The same refusals as test_csp_txt.py: the reason names the file and the line. */
static void test_refused(void)
{
    static const struct {
        const char *text, *reason;
    } cases[] = {
        { "fpsec", "STATION.TXT:1: fpsec needs" },
        { "fpsec fast", "not a number" },
        { "colour 1 2 3", "unknown word 'colour'" },
        { "on_end later", "not one of its choices" },
        { "music 1\nmusic 2", ":2: music twice" },
        { "sfx 1 loud", "unexpected 'loud'" },
        { "settings {\nframe 1", "not closed" },
        { "}", "without a block" },
        { "subtitle {\nalign middle\n}", "not one of its choices" },
        /* gone from the format: words the game had nothing to do with */
        { "top_backr 30", "unknown word 'top_backr'" },
        { "ptl a.ptl", "unknown word 'ptl'" },
        { "super_widescreen", "unknown word 'super_widescreen'" },
        { "sfx 1 frame 4", "unexpected 'frame'" },
        { "settings {\nfogr 49\n}", "unknown word 'fogr'" },
        { "subtitle {\nfade_time 1\n}", "unknown word 'fade_time'" },
        { "next_cut_scene \"open", "not closed" },
        { "settings", "opens a block" },
        { "storm rain", "not one of its choices" },
        { "wide_lead nitros 410 330", "from before at" },
        { "wide_hold CS_Tiny_group 784 872", "wide_hold needs" },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        NUGCUTPCERROR_s error;
        NUGCUTPCCONFIG_s *c = configure(cases[i].text, &error);
        if (c || !strstr(error.text, cases[i].reason)) {
            fprintf(stderr, "test_refused: \"%s\": %s (expected \"%s\")\n", cases[i].text, c ? "read" : error.text,
                    cases[i].reason);
            failures++;
        }
        NuGCutPCConfigFree(c);
    }
}

static void test_movies(void)
{
    const char *text = "movie 0 levels\\b\\logos\\logosr\nmovie 1 levels\\b\\intro2\\stationr\n";
    NUGCUTPCERROR_s error;
    NUGCUTPCMOVIES_s *m = NuGCutPCMoviesRead(text, strlen(text), NULL, &error);
    CHECK(m && m->count == 2 && strcmp(NuGCutPCMovieCut(m, 1), "levels\\b\\intro2\\stationr") == 0);
    CHECK(m && NuGCutPCMovieCut(m, 3) == NULL);
    NuGCutPCMoviesFree(m);
    const char *twice = "movie 0 a\nmovie 0 b\n";
    CHECK(!NuGCutPCMoviesRead(twice, strlen(twice), NULL, &error) && strstr(error.text, "movie 0 twice"));
}

/* The files the port ships. */

static char *read_text(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *text = malloc((size_t)(n > 0 ? n : 0) + 1);
    *size = text ? fread(text, 1, (size_t)n, f) : 0;
    fclose(f);
    if (text) {
        text[*size] = '\0';
    }
    return text;
}

static void test_shipped(const char *levels)
{
    static const char *const configs[] = { "b/logos/logosr.txt", "b/logos/logos2r.txt", "b/intro2/stationt.txt",
                                           "b/intro2/stationr.txt", "b/intro/inchambr.txt", "b/intro2/sunny.txt",
                                           "b/intro2/storm.txt", "b/intro2/control.txt" };
    char path[1024];
    size_t size;
    for (size_t i = 0; i < sizeof(configs) / sizeof(*configs); i++) {
        snprintf(path, sizeof(path), "%s/%s", levels, configs[i]);
        char *text = read_text(path, &size);
        NUGCUTPCERROR_s error = { "no file" };
        NUGCUTPCCONFIG_s *c = text ? NuGCutPCConfigure(text, size, configs[i], &error) : NULL;
        if (!c) {
            fprintf(stderr, "test_shipped: %s: %s\n", configs[i], error.text);
            failures++;
        }
        CHECK(!c || (c->fpsec == 30 && c->scene_count == 1));
        NuGCutPCConfigFree(c);
        free(text);
    }
    snprintf(path, sizeof(path), "%s/b/movies.txt", levels);
    char *text = read_text(path, &size);
    NUGCUTPCMOVIES_s *m = text ? NuGCutPCMoviesRead(text, size, "movies.txt", NULL) : NULL;
    CHECK(m && strcmp(NuGCutPCMovieCut(m, 0), "levels\\b\\logos\\logosr") == 0);
    NuGCutPCMoviesFree(m);
    free(text);
}

int main(int argc, char **argv)
{
    test_read();
    test_defaults();
    test_many();
    test_refused();
    test_movies();
    if (argc > 1) {
        test_shipped(argv[1]);
    }
    if (failures) {
        fprintf(stderr, "gcutpc-txt: %d checks failed\n", failures);
        return 1;
    }
    printf("gcutpc-txt: all checks passed\n");
    return 0;
}
