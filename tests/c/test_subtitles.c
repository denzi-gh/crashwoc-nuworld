#include <math.h>
#include <stdio.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "audio/spu2.h"
#include "gameplay/gameplay.h"
#include "port/subtitles.h"
#include "port/gcutpc/nugcutpc_config.h"

int RemapAccentedCharacter(char *c);

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%d: %s\n", __LINE__, #c); failures++; } } while (0)

static void catalog(void)
{
    nw_subtitles_load(); /* the built-in assets/subtitles */
    for (int language = 0; language < NW_SUBTITLE_LANGUAGES; language++)
    for (size_t i = 0; i < nw_subtitles_track_count(language); i++) {
        const NwSubtitleTrack *track = nw_subtitles_track(language, i);
        CHECK(track->language == language);
        CHECK(track->count);
        int questions = 0, exclamations = 0;
        for (size_t k = 0; k < i; k++) {
            CHECK(strcmp(track->voice, nw_subtitles_track(language, k)->voice));
        }
        for (size_t j = 0; j < track->count; j++) {
            const NwSubtitleCue *cue = &track->cues[j];
            CHECK(cue->end > cue->start && cue->end <= track->duration);
            CHECK(!j || cue->start >= track->cues[j - 1].end);
            CHECK(cue->text[0] && strlen(cue->text) < 512);
            const char *dialogue = strchr(cue->text, ':');
            CHECK(dialogue && !strchr(dialogue + 1, ':'));
            CHECK(dialogue && dialogue[1] == ' ' && dialogue[2]);
            CHECK(!strchr(cue->text, '"'));
            NwSubtitleLayout layout;
            CHECK(nw_subtitles_layout(cue->text, &layout));
            CHECK(layout.count > 0 && layout.count <= NW_SUBTITLE_LINES);
            const char *colon = strchr(layout.line[0], ':');
            CHECK(colon && layout.speaker_length == colon - layout.line[0] + 1);
            CHECK(layout.scale > 0.25f && layout.scale <= 0.34f);
            size_t expected = 0, drawn = 0;
            const char *p = cue->text;
            while (*p) {
                Uint32 c = SDL_StepUTF8(&p, NULL);
                CHECK(c != 0xfffd);
                if (track->language == NW_SUBTITLE_ES) {
                    questions += c == 0xbf ? 1 : c == '?' ? -1 : 0;
                    exclamations += c == 0xa1 ? 1 : c == '!' ? -1 : 0;
                    CHECK(questions >= 0 && exclamations >= 0);
                }
                expected += c == ' ' ? 0 : c == 0xdf ? 2 : 1;
            }
            for (int line = 0; line < layout.count; line++) {
                for (char *s = layout.line[line]; *s; s++) {
                    CHECK(*s < 'a' || *s > 'z'); /* plain letters cannot become button models */
                    drawn += *s != ' ';
                    if ((unsigned char)*s >= 0x80 && *s != (char)0xa8 && *s != (char)0xad) {
                        char c = *s;
                        CHECK(RemapAccentedCharacter(&c) >= 0);
                    }
                }
            }
            CHECK(drawn == expected); /* wrapping and case conversion never discard text */
            const char *first = nw_subtitles_at(track->voice, track->language, cue->start);
            const char *last = nw_subtitles_at(track->voice, track->language, cue->end - 1);
            CHECK(first && last && !strcmp(first, cue->text) && !strcmp(last, cue->text));
            if (j + 1 == track->count || track->cues[j + 1].start > cue->end) {
                CHECK(!nw_subtitles_at(track->voice, track->language, cue->end));
            }
        }
        /* A sentence may continue in the next cue, but its Spanish signs must close. */
        CHECK(questions == 0 && exclamations == 0);
    }
    for (int i = NW_SUBTITLE_EN; i < NW_SUBTITLE_LANGUAGES; i++) {
        CHECK(nw_subtitles_track_count(i) == 54);
    }
    CHECK(!nw_subtitles_track(NW_SUBTITLE_EN, 54) && !nw_subtitles_track_count(-1));
    CHECK(!nw_subtitles_at(NULL, NW_SUBTITLE_EN, 10000));
    CHECK(!nw_subtitles_at("MUSIC.VAG", NW_SUBTITLE_EN, 10000));
    CHECK(!nw_subtitles_at("INTRO1.VAG", -1, 10000));
    CHECK(!nw_subtitles_at("INTRO1.VAG", 999, 10000));
    CHECK(!nw_subtitles_at("INTRO1.VAG", NW_SUBTITLE_EN, 0));
    CHECK(!nw_subtitles_at("INTRO1.VAG", NW_SUBTITLE_EN, UINT32_MAX));
    CHECK(nw_subtitles_at("intro1.vag", NW_SUBTITLE_EN, 10000));
    CHECK(!nw_subtitles_at("FRINTRO1.VAG", NW_SUBTITLE_EN, 10000));
}

/* The .SUB reader: what a file may say, what it refuses, and a refused file leaving the language as it was. */
static void files(void)
{
    static const char good[] =
        "\xEF\xBB\xBF;; a comment\r\n"
        "voice ONE.VAG 5000\r\n"
        "   0  1000  \"Crash: \"Whoa\"!\"\r\n"
        "\t1000 2500 \"Coco: Second line\"   \n"
        "\n"
        "voice TWO.VAG\n"
        "500 900 \"Aku Aku: No length given\"\n"
        "text 7 \"Cortex: By number\"\n";
    char error[160] = "";
    CHECK(nw_subtitles_read(NW_SUBTITLE_NL, good, sizeof(good) - 1, error, sizeof(error)));
    CHECK(nw_subtitles_track_count(NW_SUBTITLE_NL) == 2);
    const char *line = nw_subtitles_at("one.vag", NW_SUBTITLE_NL, 999);
    CHECK(line && !strcmp(line, "Crash: \"Whoa\"!"));
    line = nw_subtitles_at("ONE.VAG", NW_SUBTITLE_NL, 1000);
    CHECK(line && !strcmp(line, "Coco: Second line"));
    CHECK(!nw_subtitles_at("ONE.VAG", NW_SUBTITLE_NL, 2500) && !nw_subtitles_at("ONE.VAG", NW_SUBTITLE_NL, 4999));
    CHECK(nw_subtitles_track(NW_SUBTITLE_NL, 1)->duration == 900);
    CHECK(!nw_subtitles_at("TWO.VAG", NW_SUBTITLE_NL, 499) && nw_subtitles_at("TWO.VAG", NW_SUBTITLE_NL, 899));
    CHECK(!nw_subtitles_at("ONE.VAG", NW_SUBTITLE_EN, 999)); /* another language's file */
    line = nw_subtitles_text(NW_SUBTITLE_NL, 7);
    CHECK(line && !strcmp(line, "Cortex: By number"));
    CHECK(!nw_subtitles_text(NW_SUBTITLE_NL, 8) && !nw_subtitles_text(NW_SUBTITLE_EN, 7) && !nw_subtitles_text(99, 7));
    static const struct { const char *text, *reason; } refused[] = {
        { "0 1000 \"Crash: early\"", "line 1: a line before any voice" },
        { "voice A.VAG\n0 1000 Crash", "line 2: expected" },
        { "voice A.VAG\n0 1000 \"\"", "line 2: expected" },
        { "voice A.VAG\n0 1000 \"x\" y", "line 2: expected" },
        { "voice A.VAG\n1000 1000 \"x\"", "line 2: a line ends before it starts" },
        { "voice A.VAG\n0 1000 \"x\"\n900 2000 \"y\"", "line 3: a line ends before it starts" },
        { "voice A.VAG 500\n0 1000 \"x\"\nvoice B.VAG\n0 1 \"y\"", "line 3: the voice before is shorter" },
        { "voice A.VAG\nvoice B.VAG\n0 1 \"y\"", "line 2: the voice before has no lines" },
        { "voice A.VAG\n0 1 \"x\"\nvoice a.vag\n0 1 \"y\"", "line 3: this voice is already" },
        { "voice A.VAG long\n0 1 \"x\"", "line 1: expected: voice" },
        { "voice A.VAG\n0 1 \"x\"\nvoice B.VAG", "line 3: the voice before has no lines" },
        { "text 1 \"a\"\ntext 1 \"b\"", "line 2: this text number is already" },
        { "text one \"a\"", "line 1: expected: text" },
        { "0 99999999999 \"x\"", "line 1: expected" },
    };
    for (size_t i = 0; i < SDL_arraysize(refused); i++) {
        error[0] = 0;
        bool read = nw_subtitles_read(NW_SUBTITLE_NL, refused[i].text, strlen(refused[i].text), error, sizeof(error));
        if (read || strncmp(error, refused[i].reason, strlen(refused[i].reason))) {
            fprintf(stderr, "files: \"%s\": %s (expected \"%s\")\n", refused[i].text, read ? "read" : error,
                    refused[i].reason);
            failures++;
        }
        CHECK(nw_subtitles_track_count(NW_SUBTITLE_NL) == 2 && nw_subtitles_text(NW_SUBTITLE_NL, 7));
    }
    CHECK(!nw_subtitles_read(NW_SUBTITLE_LANGUAGES, good, sizeof(good) - 1, error, sizeof(error)));
    CHECK(!nw_subtitles_read(NW_SUBTITLE_NL, "voice A.VAG\0", 12, error, sizeof(error)));
    CHECK(nw_subtitles_read(NW_SUBTITLE_NL, "", 0, NULL, 0) && !nw_subtitles_track_count(NW_SUBTITLE_NL));
}

/* The style: a block's fields over the default file's over the game's look, and where the lines go. */
static void styles(void)
{
    static const char file[] = "subtitle {\n colour gold\n scale 1.5\n align top_left\n}\n";
    static const char shot[] = "subtitle {\n text \"x\"\n speaker_colour green\n scale 2\n pos .25 -.5\n"
                               " align bottom_right\n}\n";
    NUGCUTPCERROR_s error;
    NUGCUTPCCONFIG_s *defaults = NuGCutPCConfigure(file, sizeof(file) - 1, "style", &error);
    NUGCUTPCCONFIG_s *block = NuGCutPCConfigure(shot, sizeof(shot) - 1, "shot", &error);
    CHECK(defaults && block && defaults->subtitle_count == 1 && block->subtitle_count == 1);
    CHECK(!NuGCutPCConfigure("subtitle {\n colour pink\n}\n", 26, "bad", &error) && strstr(error.text, "choices"));
    if (!defaults || !block) {
        return;
    }
    NwSubtitleStyle style;
    NwSubtitleShown voice = { .text = "x", .since = 5, .left = 5 };
    float x, y, step;
    int align;
    /* nothing given: the game's look, on its own bottom line */
    nw_subtitles_style(NULL, &voice, &style);
    CHECK(style.text == 0 && style.speaker == 3 && style.scale == 1 && !style.placed);
    nw_subtitles_place(&style, 3, -0.88f, &x, &y, &step, &align);
    CHECK(x == 0 && step == 0.10f && SDL_fabsf(y - (-0.88f + 0.20f)) < 1e-6f && align == 0);
    /* the default file */
    nw_subtitles_style(defaults->subtitles, &voice, &style);
    CHECK(style.text == NUGCUTPC_TEXT_GOLD && style.speaker == 3);
    CHECK(style.scale == 1.5f && style.across == -1 && style.up == 1);
    nw_subtitles_place(&style, 2, -0.88f, &x, &y, &step, &align);
    CHECK(x == -0.88f && y == 0.80f && SDL_fabsf(step - 0.15f) < 1e-6f && align == 2);
    /* a block's own fields first */
    NwSubtitleShown line = { .text = "x", .block = block->subtitles, .since = 9, .left = INFINITY };
    nw_subtitles_style(defaults->subtitles, &line, &style);
    CHECK(style.text == NUGCUTPC_TEXT_GOLD && style.speaker == NUGCUTPC_TEXT_GREEN);
    CHECK(style.scale == 2 && style.across == 1 && style.up == -1 && style.placed);
    nw_subtitles_place(&style, 2, -0.88f, &x, &y, &step, &align);
    CHECK(x == 0.25f && SDL_fabsf(y - (-0.5f + 0.20f)) < 1e-6f && align == 8);
    NuGCutPCConfigFree(defaults);
    NuGCutPCConfigFree(block);
}

static void playback(void)
{
    nw_profile_apply(&(NwProfile){ .title_subtitles = true });
    CHECK(!nw_subtitles_enabled(false) && !nw_subtitles_enabled(true));
    nw_profile_request(&(NwProfile){ .subtitles = true });
    CHECK(!nw_subtitles_enabled(false));
    nw_gameplay_swap();
    CHECK(nw_subtitles_enabled(false) && !nw_subtitles_enabled(true));
    nw_profile_request(&(NwProfile){ .subtitles = true, .title_subtitles = true });
    nw_gameplay_swap();
    CHECK(nw_subtitles_enabled(false) && nw_subtitles_enabled(true));

    NwSubtitleLayout layout;
    CHECK(nw_subtitles_layout("x o s t q u / Straße", &layout));
    CHECK(!strcmp(layout.line[0], "X O S T Q U / STRASSE"));
    CHECK(layout.speaker_length == 0);
    CHECK(!nw_subtitles_layout("", &layout));
    CHECK(!nw_subtitles_layout("   ", &layout));
    CHECK(!nw_subtitles_layout("#o", &layout));
    CHECK(!nw_subtitles_layout("🙂", &layout));
    CHECK(nw_subtitles_layout("Lo-Lo : C'est donc ça, le héros que je dois balayer ?", &layout));
    CHECK(layout.count == 2 && !strcmp(layout.line[1], "BALAYER ?"));
    CHECK(nw_subtitles_layout("Cortex: Do you hear me?", &layout));
    float normal = layout.scale;
    CHECK(nw_subtitles_layout("Cortex: DO YOU HEAR ME?", &layout));
    CHECK(layout.scale > normal);

    nw_spu2_init();
    uint64_t cycle = nw_spu2_cycle();
    nw_spu2_set_param(NW_SD_VP_PITCH | (4 << 1), 0x1000);
    nw_spu2_run_to(cycle + 768 * 100);
    CHECK(nw_spu2_voice_samples(4) == 100);
    nw_spu2_set_param(NW_SD_VP_PITCH | (4 << 1), 0); /* the existing audio pause */
    nw_spu2_run_to(cycle + 768 * 200);
    CHECK(nw_spu2_voice_samples(4) == 100);
    nw_spu2_set_param(NW_SD_VP_PITCH | (4 << 1), 0x1000);
    nw_spu2_set_switch(NW_SD_S_KON, 1u << 4);
    nw_spu2_run_to(cycle + 768 * 210);
    CHECK(nw_spu2_voice_samples(4) == 10);
    CHECK(!nw_spu2_voice_samples(48));
}

int main(void)
{
    catalog();
    files();
    styles();
    playback();
    return failures ? 1 : 0;
}
