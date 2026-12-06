#include "port/subtitles.h"
#include "port/text3d.h"

#include <SDL3/SDL.h>

/* The subtitles of each language, read from a .SUB text (docs/sub-format.md). A language's strings live in its
   own copy of the file, so a line stays valid until that language is read again. */
typedef struct Text {
    int id;
    const char *text;
} Text;

typedef struct Language {
    char *file;
    NwSubtitleTrack *tracks;
    NwSubtitleCue *cues;
    Text *texts;
    size_t track_count, cue_count, text_count;
} Language;

static Language languages[NW_SUBTITLE_LANGUAGES];

static void language_free(Language *l)
{
    SDL_free(l->file);
    SDL_free(l->tracks);
    SDL_free(l->cues);
    SDL_free(l->texts);
    SDL_zerop(l);
}

static char *skip(char *s)
{
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    return s;
}

/* The word at s if it is word, followed by a space: what follows it, else NULL. */
static char *keyword(char *s, const char *word)
{
    size_t n = SDL_strlen(word);
    return !SDL_strncmp(s, word, n) && (s[n] == ' ' || s[n] == '\t') ? skip(s + n) : NULL;
}

static bool number(char **s, uint32_t *out)
{
    char *end;
    if (**s < '0' || **s > '9') {
        return false;
    }
    unsigned long long v = SDL_strtoull(*s, &end, 10);
    if (v > UINT32_MAX || (*end && *end != ' ' && *end != '\t')) {
        return false;
    }
    *out = (uint32_t)v;
    *s = skip(end);
    return true;
}

/* "text" up to the line's last quote, ended in place; NULL without one or with something after it. */
static char *quoted(char *s)
{
    char *last = SDL_strrchr(s, '"');
    if (*s != '"' || last == s || *skip(last + 1)) {
        return NULL;
    }
    *last = '\0';
    return s[1] ? s + 1 : NULL;
}

static bool refuse(char *error, size_t size, size_t line, const char *why)
{
    if (error && size) {
        SDL_snprintf(error, size, "line %u: %s", (unsigned)line, why);
    }
    return false;
}

/* The track's cues are complete: its length, when the file gives none, is where the last one ends. */
static const char *close_track(NwSubtitleTrack *track)
{
    if (!track) {
        return NULL;
    }
    if (!track->count) {
        return "the voice before has no lines";
    }
    uint32_t last = track->cues[track->count - 1].end;
    if (!track->duration) {
        track->duration = last;
    }
    return track->duration < last ? "the voice before is shorter than its last line" : NULL;
}

static bool parse(Language *l, int language, char *error, size_t size)
{
    size_t rows = 1;
    for (const char *c = l->file; *c; c++) {
        rows += *c == '\n';
    }
    l->tracks = SDL_calloc(rows, sizeof(*l->tracks));
    l->cues = SDL_calloc(rows, sizeof(*l->cues));
    l->texts = SDL_calloc(rows, sizeof(*l->texts));
    if (!l->tracks || !l->cues || !l->texts) {
        return refuse(error, size, 0, "out of memory");
    }
    NwSubtitleTrack *track = NULL;
    size_t line = 0;
    for (char *s = l->file, *next; s; s = next) {
        line++;
        next = SDL_strchr(s, '\n');
        if (next) {
            *next++ = '\0';
        }
        size_t n = SDL_strlen(s);
        if (n && s[n - 1] == '\r') {
            s[n - 1] = '\0';
        }
        s = skip(s);
        char *rest;
        const char *why;
        if (!*s || *s == ';') {
            continue;
        }
        if ((rest = keyword(s, "voice"))) {
            if ((why = close_track(track))) {
                return refuse(error, size, line, why);
            }
            char *name = rest;
            while (*rest && *rest != ' ' && *rest != '\t') {
                rest++;
            }
            char *after = skip(rest);
            *rest = '\0';
            uint32_t length = 0;
            if (!*name || (*after && (!number(&after, &length) || !length || *after))) {
                return refuse(error, size, line, "expected: voice NAME.VAG [length in milliseconds]");
            }
            for (size_t i = 0; i < l->track_count; i++) {
                if (!SDL_strcasecmp(l->tracks[i].voice, name)) {
                    return refuse(error, size, line, "this voice is already in the file");
                }
            }
            track = &l->tracks[l->track_count++];
            *track = (NwSubtitleTrack){ .voice = name, .language = language, .duration = length,
                                        .cues = &l->cues[l->cue_count] };
        } else if ((rest = keyword(s, "text"))) {
            uint32_t id;
            char *text;
            if (!number(&rest, &id) || id > INT32_MAX || !(text = quoted(rest))) {
                return refuse(error, size, line, "expected: text NUMBER \"words\"");
            }
            for (size_t i = 0; i < l->text_count; i++) {
                if (l->texts[i].id == (int)id) {
                    return refuse(error, size, line, "this text number is already in the file");
                }
            }
            l->texts[l->text_count++] = (Text){ (int)id, text };
        } else {
            uint32_t from, to;
            char *text;
            if (!number(&s, &from) || !number(&s, &to) || !(text = quoted(s))) {
                return refuse(error, size, line, "expected: start end \"words\", voice NAME.VAG or text NUMBER \"words\"");
            }
            if (!track) {
                return refuse(error, size, line, "a line before any voice");
            }
            if (to <= from || (track->count && from < track->cues[track->count - 1].end)) {
                return refuse(error, size, line, "a line ends before it starts, or starts before the one above ends");
            }
            l->cues[l->cue_count++] = (NwSubtitleCue){ from, to, text };
            track->count++;
        }
    }
    const char *why = close_track(track);
    return why ? refuse(error, size, line, why) : true;
}

bool nw_subtitles_read(int language, const char *text, size_t size, char *error, size_t error_size)
{
    if ((unsigned)language >= NW_SUBTITLE_LANGUAGES || !text) {
        return refuse(error, error_size, 0, "no such language");
    }
    if (size >= 3 && !SDL_memcmp(text, "\xEF\xBB\xBF", 3)) { /* Notepad's UTF-8 mark */
        text += 3;
        size -= 3;
    }
    Language read = { .file = SDL_malloc(size + 1) };
    if (!read.file) {
        return refuse(error, error_size, 0, "out of memory");
    }
    SDL_memcpy(read.file, text, size);
    read.file[size] = '\0';
    bool is_text = SDL_strlen(read.file) == size;
    if (!is_text || !parse(&read, language, error, error_size)) {
        if (!is_text) {
            refuse(error, error_size, 0, "not a text file");
        }
        language_free(&read);
        return false;
    }
    language_free(&languages[language]);
    languages[language] = read;
    return true;
}

size_t nw_subtitles_track_count(int language)
{
    return (unsigned)language < NW_SUBTITLE_LANGUAGES ? languages[language].track_count : 0;
}

const NwSubtitleTrack *nw_subtitles_track(int language, size_t index)
{
    return index < nw_subtitles_track_count(language) ? &languages[language].tracks[index] : NULL;
}

const char *nw_subtitles_text(int language, int id)
{
    if ((unsigned)language >= NW_SUBTITLE_LANGUAGES) {
        return NULL;
    }
    const Language *l = &languages[language];
    for (size_t i = 0; i < l->text_count; i++) {
        if (l->texts[i].id == id) {
            return l->texts[i].text;
        }
    }
    return NULL;
}

const char *nw_subtitles_at(const char *voice, int language, uint32_t ms)
{
    const NwSubtitleCue *cue = nw_subtitles_cue(voice, language, ms);
    return cue ? cue->text : NULL;
}

const NwSubtitleCue *nw_subtitles_cue(const char *voice, int language, uint32_t ms)
{
    if (!voice || (unsigned)language >= NW_SUBTITLE_LANGUAGES) {
        return NULL;
    }
    const Language *l = &languages[language];
    for (size_t i = 0; i < l->track_count; i++) {
        const NwSubtitleTrack *track = &l->tracks[i];
        if (SDL_strcasecmp(track->voice, voice)) {
            continue;
        }
        if (ms >= track->duration) {
            return NULL;
        }
        for (size_t j = 0; j < track->count; j++) {
            const NwSubtitleCue *cue = &track->cues[j];
            if (ms >= cue->start && ms < cue->end) {
                return cue;
            }
        }
        break;
    }
    return NULL;
}

static float nw_subtitles_width(const char *text, size_t n)
{
    float width = 0;
    for (size_t i = 0; i < n; i++) {
        width += text[i] == '.' || text[i] == ':' ? 0.5f : 1.0f;
    }
    return width;
}

static bool nw_subtitles_wrap(const char *text, float cells, NwSubtitleLayout *out)
{
    out->count = 1;
    SDL_zeroa(out->line);
    float width = 0, widest = 0;
    size_t used = 0;
    while (*text) {
        if (*text == ' ') {
            text++;
            continue;
        }
        const char *end = SDL_strchr(text, ' ');
        /* French leaves a space before these signs, but they belong to the preceding word. */
        if (end && end[1] && SDL_strchr("!?;:", end[1])) {
            const char *after = end + 2;
            while (*after && SDL_strchr("!?;:", *after)) {
                after++;
            }
            if (!*after || *after == ' ') {
                end = after;
            }
        }
        size_t n = end ? (size_t)(end - text) : SDL_strlen(text);
        float word = nw_subtitles_width(text, n);
        if (used && width + 1 + word > cells) {
            widest = SDL_max(widest, width);
            if (out->count == NW_SUBTITLE_LINES) {
                return false;
            }
            out->count++;
            used = 0;
            width = 0;
        }
        if (used + (used != 0) + n >= NW_SUBTITLE_LINE_SIZE) {
            return false;
        }
        char *line = out->line[out->count - 1];
        if (used) {
            line[used++] = ' ';
            width++;
        }
        SDL_memcpy(line + used, text, n);
        used += n;
        line[used] = '\0';
        width += word;
        text += n;
    }
    widest = SDL_max(widest, width);
    if (widest <= 0) {
        return false;
    }
    out->scale = SDL_min(0.34f, 1.76f / (widest * 0.1f));
    return true;
}

bool nw_subtitles_layout(const char *utf8, NwSubtitleLayout *out)
{
    char text[512];
    SDL_zerop(out);
    if (!nw_text3d_encode(utf8, text, sizeof(text))) {
        return false;
    }
    for (int cells = 52; cells <= 128; cells += 4) {
        if (nw_subtitles_wrap(text, (float)cells, out)) {
            const char *colon = SDL_strchr(out->line[0], ':');
            if (colon) out->speaker_length = (int)(colon - out->line[0]) + 1;
            const char *dialogue = SDL_strchr(utf8, ':');
            dialogue = dialogue ? dialogue + 1 : utf8;
            bool upper = false, lower = false;
            while (*dialogue) {
                Uint32 c = SDL_StepUTF8(&dialogue, NULL);
                upper |= (c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7);
                lower |= (c >= 'a' && c <= 'z') || (c >= 0xdf && c <= 0xff && c != 0xf7);
            }
            if (!upper || lower) {
                out->scale = SDL_min(out->scale, 0.30f);
            }
            return true;
        }
    }
    SDL_zerop(out);
    return false;
}
