#include "port/subtitles.h"

#include <math.h>
#include <SDL3/SDL.h>

#include "gfx/rndr.h"
#include "audio/irx.h"
#include "audio/spu2.h"
#include "game/font3d.h"
#include "game/gametypes.h"
#include "game/main.retail.h"
#include "game/panel.retail.h"
#include "gameplay/gameplay.h"
#include "nu3d/nucamera.h"
#include "numath/numtx.h"
#include "platform/log.h"
#include "port/font3d.h"
#include "port/gcutpc/nugcutpc_config.h"
#include "port/level.h"
#include "port/lightpc.h"
#include "port/menu.h"
#include "shim/shim.h"
#include "vfs/vfs.h"

extern struct game_s Game;
extern s32 Level, cutmovie, new_level, new_mode;
extern s32 Paused, screendump, save_paused;
extern s32 loadthread_id;
extern struct nucamera_s *pNuCam;
extern struct nugscn_s *font3d_scene;
void MaxVP(void);
void GameVP(void);
void LoadFont3D(void);
void NuCameraSet(struct nucamera_s *camera);
void NuRndrClear(int flags, int colour, float depth);
void NuRndrEndScene(void);
void Text3D(char *txt, f32 x, f32 y, f32 z, f32 sx, f32 sy, f32 sz, s32 align, s32 colour);

static float nw_subtitles_hud_top = -1.0f;

bool nw_subtitles_enabled(bool title)
{
    /* NUWORLD_SUBTITLES=1: on whatever the profile says, for capture runs, which read no settings. */
    static int forced = -1;
    if (forced < 0) {
        const char *env = SDL_getenv("NUWORLD_SUBTITLES");
        forced = env && !SDL_strcmp(env, "1");
    }
    if (forced) {
        return true;
    }
    return nw_profile.subtitles && (!title || nw_profile.title_subtitles);
}

void nw_subtitles_hud_line(float y)
{
    nw_subtitles_hud_top = SDL_max(nw_subtitles_hud_top, y);
}

struct nw_embed_file { const char *name; const unsigned char *data; size_t size; };
extern const struct nw_embed_file nw_subtitle_assets[];
extern const size_t nw_subtitle_assets_count;

/* subtitles/style.txt: its subtitle block is the default style of every line. */
static NUGCUTPCCONFIG_s *nw_subtitles_style_file;

static void nw_subtitles_style_read(const char *where, const char *text, size_t size)
{
    NUGCUTPCERROR_s error;
    NUGCUTPCCONFIG_s *config = NuGCutPCConfigure(text, size, where, &error);
    if (!config || config->subtitle_count != 1) {
        nw_log_error(NW_LOG_PORT, "subtitles: %s: %s", where, config ? "expected one subtitle { } block" : error.text);
        NuGCutPCConfigFree(config);
        return;
    }
    NuGCutPCConfigFree(nw_subtitles_style_file);
    nw_subtitles_style_file = config;
}

void nw_subtitles_load(void)
{
    static const char *const names[NW_SUBTITLE_LANGUAGES] = {
        "english", "french", "german", "italian", "spanish", "dutch",
    };
    static bool loaded;
    if (loaded) {
        return;
    }
    loaded = true;
    const NwVfs *vfs = nw_shim_file_vfs();
    for (int language = 0; language < NW_SUBTITLE_LANGUAGES; language++) {
        char file[64], error[160];
        SDL_snprintf(file, sizeof(file), "%s.sub", names[language]);
        for (size_t i = 0; i < nw_subtitle_assets_count; i++) {
            const struct nw_embed_file *asset = &nw_subtitle_assets[i];
            if (!SDL_strcasecmp(asset->name, file) &&
                !nw_subtitles_read(language, (const char *)asset->data, asset->size, error, sizeof(error))) {
                nw_log_error(NW_LOG_PORT, "subtitles: built-in %s: %s", file, error);
            }
        }
        SDL_snprintf(file, sizeof(file), "SUBTITLES/%s.SUB", names[language]);
        char *host = vfs ? nw_vfs_resolve(vfs, SDL_strupr(file)) : NULL;
        size_t size;
        char *text = host ? SDL_LoadFile(host, &size) : NULL;
        if (text && !nw_subtitles_read(language, text, size, error, sizeof(error))) {
            nw_log_error(NW_LOG_PORT, "subtitles: %s: %s; the built-in ones stay", host, error);
        }
        SDL_free(text);
        SDL_free(host);
    }
    for (size_t i = 0; i < nw_subtitle_assets_count; i++) {
        const struct nw_embed_file *asset = &nw_subtitle_assets[i];
        if (!SDL_strcasecmp(asset->name, "style.txt")) {
            nw_subtitles_style_read("built-in style.txt", (const char *)asset->data, asset->size);
        }
    }
    char *host = vfs ? nw_vfs_resolve(vfs, "SUBTITLES/STYLE.TXT") : NULL;
    size_t size;
    char *text = host ? SDL_LoadFile(host, &size) : NULL;
    if (text) {
        nw_subtitles_style_read(host, text, size);
    }
    SDL_free(text);
    SDL_free(host);
}

void nw_subtitles_style(const NUGCUTPCSUBTITLE_s *defaults, const NwSubtitleShown *line, NwSubtitleStyle *out)
{
    const NUGCUTPCSUBTITLE_s *from[2] = { line->block, defaults };
    *out = (NwSubtitleStyle){ .text = 0, .speaker = 3, .scale = 1, .up = -1 };
    bool text = false, speaker = false, scaled = false, aligned = false;
    for (int i = 0; i < 2; i++) {
        const NUGCUTPCSUBTITLE_s *s = from[i];
        if (!s) {
            continue;
        }
        if (!text && s->colour != NUGCUTPC_NOT_GIVEN) {
            text = true;
            out->text = s->colour;
        }
        if (!speaker && s->speaker != NUGCUTPC_NOT_GIVEN) {
            speaker = true;
            out->speaker = s->speaker;
        }
        if (!scaled && s->scale > 0) {
            scaled = true;
            out->scale = s->scale;
        }
        if (!aligned && s->align != NUGCUTPC_NOT_GIVEN) {
            /* centre, top, top_right, right, bottom_right, bottom, bottom_left, left, top_left */
            static const signed char across[] = { 0, 0, 1, 1, 1, 0, -1, -1, -1 }, up[] = { 0, 1, 1, 0, -1, -1, -1, 0, 1 };
            aligned = true;
            out->across = across[s->align];
            out->up = up[s->align];
        }
        if (!out->placed && !isnan(s->pos[0]) && !isnan(s->pos[1])) {
            out->placed = true;
            out->x = s->pos[0];
            out->y = s->pos[1];
        }
    }
}

void nw_subtitles_place(const NwSubtitleStyle *style, int lines, float game_bottom, float *x, float *y, float *step,
                        int *text3d_align)
{
    *step = 0.10f * style->scale;
    float tall = (lines - 1) * *step;
    *x = style->placed ? style->x : style->across * 0.88f;
    if (style->up < 0) {
        *y = (style->placed ? style->y : game_bottom) + tall;
    } else if (style->up > 0) {
        *y = style->placed ? style->y : 0.80f;
    } else {
        *y = (style->placed ? style->y : 0) + tall * 0.5f;
    }
    *text3d_align = style->across < 0 ? 2 : style->across > 0 ? 8 : 0; /* Text3D: starts at x, ends at x, centred */
}

static bool nw_subtitles_current(NwSubtitleShown *out)
{
    if (!nw_subtitles_enabled(cutmovie == 0) || loadthread_id != 0) {
        return false;
    }
    nw_subtitles_load();
    const NwIrx *audio = nw_nusound_irx();
    for (int i = 0; i < NW_IRX_CHANNELS; i++) {
        const STREAMDATA *voice = &audio->StreamBuffer[i];
        if (!voice->Status || voice->iStatus != 0 || voice->Channel >= NW_IRX_CHANNELS ||
            audio->SPU_KeyStatus[voice->Channel] != 1 || nw_spu2_voice_lead_in(voice->Channel)) {
            continue;
        }
        for (int j = 0; j < audio->fileinfo_cnt; j++) {
            const NwIrxFilename *file = &audio->ADPCM_FileNames[j];
            if (file->ID != voice->ID || SDL_strncasecmp(file->Filename, "SFX\\VCE_", 8)) {
                continue;
            }
            const char *name = SDL_strrchr(file->Filename, '\\');
            uint32_t rate = (uint16_t)file->Pitch;
            if (name && rate) {
                /* The SPU starts counting at key-on, including after a stream seek. */
                uint64_t samples = (uint64_t)voice->SampleOffset + nw_spu2_voice_samples(voice->Channel);
                uint32_t ms = (uint32_t)(samples * 1000 / rate);
                const NwSubtitleCue *cue = nw_subtitles_cue(name + 1, Game.language, ms);
                if (cue) {
                    *out = (NwSubtitleShown){ .text = cue->text, .since = (ms - cue->start) / 1000.0f,
                                              .left = (cue->end - ms) / 1000.0f };
                    return true;
                }
            }
            break;
        }
    }
    return cutmovie >= 0 && nw_cutpc_subtitle(Game.language, out);
}

static void nw_subtitles_draw(void)
{
    if (cutmovie < 0 && (screendump ? save_paused : Paused)) {
        return;
    }
    NwSubtitleShown shown;
    if (nw_subtitles_current(&shown) && pNuCam) {
        const char *text = shown.text;
        NwSubtitleStyle style;
        nw_subtitles_style(nw_subtitles_style_file ? nw_subtitles_style_file->subtitles : NULL, &shown, &style);
        static char last[512];
        static int last_speaker = -1, last_text = -1;
        static NwSubtitleLayout layout;
        static char first_line[NW_SUBTITLE_LINE_SIZE + 4];
        if (SDL_strcmp(text, last) || !last[0] || style.speaker != last_speaker || style.text != last_text) {
            SDL_strlcpy(last, text, sizeof(last));
            last_speaker = style.speaker;
            last_text = style.text;
            if (!nw_subtitles_layout(text, &layout)) {
                nw_log_error(NW_LOG_PORT, "subtitles: cannot render Text3D line: %s", text);
                layout.count = 0;
            } else if (layout.speaker_length) {
                /* Text3D ignores its colour controls when measuring and centring the line. */
                SDL_snprintf(first_line, sizeof(first_line), "#%c%.*s#%c%s", "owcbg"[style.speaker],
                    layout.speaker_length, layout.line[0], "owcbg"[style.text],
                    layout.line[0] + layout.speaker_length);
            }
        }
        if (!layout.count) {
            return;
        }
        /* Space omits the HUD font. Load it on its first subtitle, also after a live toggle. */
        if (cutmovie < 0 && Level == NW_LEVEL_SPACE && !font3d_scene) {
            LoadFont3D();
        }
        struct numtx_s camera = pNuCam->mtx;
        /* Finish the scene and clear only its depth before drawing the text. */
        NuRndrClear(2, 0, 1.0f);
        MaxVP();
        NuMtxSetIdentity(&pNuCam->mtx);
        NuCameraSet(pNuCam);
        /* Vehicle health and objectives occupy the bottom of gameplay's HUD. */
        float bottom = cutmovie < 0 && Level != NW_LEVEL_HUB && Level != NW_LEVEL_GAMEOVER &&
                       Level != NW_LEVEL_SPACE ? -0.50f : -0.88f;
        if (cutmovie < 0) {
            float hud_top = SDL_max(nw_subtitles_hud_top, nw_menu_autosave_hud_top());
            bottom = SDL_max(bottom, hud_top + 0.10f);
        }
        float x, y, step, size = layout.scale * style.scale;
        int align;
        nw_subtitles_place(&style, layout.count, bottom, &x, &y, &step, &align);
        bool punctuation = nw_font3d_subtitle_punctuation(true);
        for (int i = 0; i < layout.count; i++) {
            char *line = i == 0 && layout.speaker_length ? first_line : layout.line[i];
            Text3D(line, x, y, 1.0f, size, size, size, align, style.text);
            y -= step;
        }
        nw_font3d_subtitle_punctuation(punctuation);
        pNuCam->mtx = camera;
        NuCameraSet(pNuCam);
        GameVP();
    }
}

/* Movies and gameplay have separate drawing loops. */
void DrawFade(void)
{
    if (nw_lightpc_hdr()) NuRndrEndScene();
    bool display = nw_rndr_display(true);
    if (cutmovie >= 0) {
        nw_subtitles_draw();
    }
    DrawFade__retail();
    nw_rndr_display(display);
}

void DrawPanel(void)
{
    if (nw_lightpc_hdr()) NuRndrEndScene();
    bool display = nw_rndr_display(true);
    nw_subtitles_hud_top = -1.0f;
    nw_menu_autosave_hud_reset();
    DrawPanel__retail();
    if (cutmovie < 0 && new_level == -1 && new_mode == -1) {
        nw_subtitles_draw();
    }
    nw_rndr_display(display);
}
