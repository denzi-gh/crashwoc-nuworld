#ifndef NUWORLD_PORT_SUBTITLES_H
#define NUWORLD_PORT_SUBTITLES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Same order as Game.language and the original voice tables. */
enum {
    NW_SUBTITLE_EN, NW_SUBTITLE_FR, NW_SUBTITLE_DE, NW_SUBTITLE_IT, NW_SUBTITLE_ES, NW_SUBTITLE_NL,
    NW_SUBTITLE_LANGUAGES,
};

typedef struct NwSubtitleCue {
    uint32_t start, end; /* milliseconds in the voice sample, not display frames */
    const char *text;
} NwSubtitleCue;

typedef struct NwSubtitleTrack {
    const char *voice;
    int language;
    uint32_t duration;
    const NwSubtitleCue *cues;
    size_t count;
} NwSubtitleTrack;

#define NW_SUBTITLE_LINES 3
#define NW_SUBTITLE_LINE_SIZE 256
typedef struct NwSubtitleLayout {
    char line[NW_SUBTITLE_LINES][NW_SUBTITLE_LINE_SIZE];
    int count, speaker_length; /* the first line, including the colon */
    float scale;
} NwSubtitleLayout;

/* A language's subtitles from the text of a .SUB file (docs/sub-format.md), in place of those it had. False, with
   the line and the reason in error, leaves the language as it was. */
bool nw_subtitles_read(int language, const char *text, size_t size, char *error, size_t error_size);
/* The files: the built-in assets/subtitles, then the disc's (or a mod's) SUBTITLES\<LANGUAGE>.SUB in its place.
   Once; the game reads them at its first subtitle. */
void nw_subtitles_load(void);
size_t nw_subtitles_track_count(int language);
const NwSubtitleTrack *nw_subtitles_track(int language, size_t index);
/* UTF-8 identified by the original voice filename; valid until its language is read again. */
const char *nw_subtitles_at(const char *voice, int language, uint32_t ms);
const NwSubtitleCue *nw_subtitles_cue(const char *voice, int language, uint32_t ms);
/* A "text ID" line of the language, which a cutscene's TXT shows by number; NULL without one. */
const char *nw_subtitles_text(int language, int id);

/* A line on screen: its words, the TXT block it comes from (NULL for a voice's line) and the seconds since it
   appeared and until it goes, INFINITY without that bound. */
struct NUGCUTPCSUBTITLE_s;
typedef struct NwSubtitleShown {
    const char *text;
    const struct NUGCUTPCSUBTITLE_s *block;
    float since, left;
} NwSubtitleShown;
/* The line the main cutscene shot's TXT shows now; false for none. */
bool nw_cutpc_subtitle(int language, NwSubtitleShown *out);

/* How a line is drawn (docs/sub-format.md): each field is the block's, else the default style's
   (subtitles/style.txt), else the game's own look. */
typedef struct NwSubtitleStyle {
    int text, speaker; /* Text3D colours: 0 orange, 1 red, 2 gold, 3 blue, 4 green; the game's are 0 and 3 */
    float scale;       /* times the size the line's length gives */
    int across, up;    /* -1 left or bottom, 0 centre, 1 right or top */
    bool placed;       /* x, y given; else the edge the alignment names, and the game's own bottom line */
    float x, y;
} NwSubtitleStyle;
void nw_subtitles_style(const struct NUGCUTPCSUBTITLE_s *defaults, const NwSubtitleShown *line, NwSubtitleStyle *out);
/* Where the first line's Text3D goes and the step down to the next, from the style, the number of lines and the
   bottom line the game would use. */
void nw_subtitles_place(const NwSubtitleStyle *style, int lines, float game_bottom, float *x, float *y, float *step,
                        int *text3d_align);
/* Uppercase Text3D glyphs, word wrapping and scaling. */
bool nw_subtitles_layout(const char *utf8, NwSubtitleLayout *out);
/* The active game-thread profile. */
bool nw_subtitles_enabled(bool title);

/* Baseline of the topmost HUD line drawn in the current panel. */
void nw_subtitles_hud_line(float y);

#endif
