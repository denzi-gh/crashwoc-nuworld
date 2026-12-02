/* The .TXT beside a .CSP (docs/csp-spec.md, paragraph 5), read into NUGCUTPCCONFIG_s: the vocabulary, a small function
   a word, in the order of the spec's table. The words, their values and their order are the same as
   crashWoCEditor/csp_txt.py's VOCABULARY. */
#include <math.h>
#include <string.h>

#include "port/gcutpc/internal.h"
#include "port/gcutpc/nugcutpc_config.h"
#include "port/nucorepc/nucorepc_txt.h"

#define DEFAULT_FPSEC 30.0f

#define CONFIG(target) ((NUGCUTPCCONFIG_s *)(target))
#define SETTINGS(target) ((NUGCUTPCSETTINGS_s *)(target))
#define SUBTITLE(target) ((NUGCUTPCSUBTITLE_s *)(target))

/* Words of one value or none, into a field of the configuration, the settings or the subtitle being read. */
#define FLAG(word, field)                                                                                            \
    static bool word_##word(NUCOREPCTXT_s *txt, void *t)                                                             \
    {                                                                                                                \
        (void)txt;                                                                                                   \
        CONFIG(t)->field = true;                                                                                     \
        return true;                                                                                                 \
    }
#define VALUE(word, reader, target, field)                                                                           \
    static bool word_##word(NUCOREPCTXT_s *txt, void *t)                                                             \
    {                                                                                                                \
        return reader(txt, &target(t)->field);                                                                       \
    }

/* Time */
VALUE(fpsec, NuCorePCTxtFloat, CONFIG, fpsec)
FLAG(looping, looping)
VALUE(resume_before_end, NuCorePCTxtFloat, CONFIG, resume_before_end)
VALUE(fade_in, NuCorePCTxtFloat, CONFIG, fade_in)
FLAG(snap_out, snap_out)
FLAG(wipe_out, wipe_out)

static bool word_skip(NUCOREPCTXT_s *txt, void *t)
{
    static const char *const states[] = { "off", "on" };
    NUGCUTPCCONFIG_s *config = CONFIG(t);
    int32_t on;
    if (!NuCorePCTxtChoice(txt, states, 2, &on)) {
        return false;
    }
    config->skip_given = true;
    config->skip_on = on != 0;
    if (NuCorePCTxtOption(txt, "to") && !NuCorePCTxtFloat(txt, &config->skip_to)) {
        return false;
    }
    return !NuCorePCTxtOption(txt, "hint") || NuCorePCTxtFloat(txt, &config->skip_hint);
}

/* Scenes and models */
static bool word_scene(NUCOREPCTXT_s *txt, void *t)
{
    NUGCUTPCCONFIG_s *config = CONFIG(t);
    NUGCUTPCSCENEFILE_s *scene = NUCOREPC_PUSH(txt, config->scenes, config->scene_count);
    return scene && NuCorePCTxtString(txt, &scene->name) && NuCorePCTxtString(txt, &scene->path);
}

static bool word_play_beside(NUCOREPCTXT_s *txt, void *t)
{
    NUGCUTPCCONFIG_s *config = CONFIG(t);
    NUGCUTPCBESIDE_s *beside = NUCOREPC_PUSH(txt, config->beside, config->beside_count);
    if (!beside || !NuCorePCTxtString(txt, &beside->cut)) {
        return false;
    }
    beside->looping = NuCorePCTxtOption(txt, "looping");
    return true;
}

static bool word_character(NUCOREPCTXT_s *txt, void *t)
{
    NUGCUTPCCONFIG_s *config = CONFIG(t);
    NUGCUTPCMODEL_s *model = NUCOREPC_PUSH(txt, config->characters, config->character_count);
    return model && NuCorePCTxtString(txt, &model->path) && NuCorePCTxtString(txt, &model->name);
}

/* Sound */
static bool read_floats(NUCOREPCTXT_s *txt, float *out, int count)
{
    for (int i = 0; i < count; i++) {
        if (!NuCorePCTxtFloat(txt, &out[i])) {
            return false;
        }
    }
    return true;
}

static bool word_sfx(NUCOREPCTXT_s *txt, void *t)
{
    NUGCUTPCCONFIG_s *config = CONFIG(t);
    NUGCUTPCSFX_s *sfx = NUCOREPC_PUSH(txt, config->sfx, config->sfx_count);
    if (!sfx || !NuCorePCTxtInt(txt, &sfx->id)) {
        return false;
    }
    sfx->frame = sfx->pos[0] = sfx->pos[1] = sfx->pos[2] = NAN;
    if (NuCorePCTxtOption(txt, "frame") && !NuCorePCTxtFloat(txt, &sfx->frame)) {
        return false;
    }
    if (NuCorePCTxtOption(txt, "pos") && !read_floats(txt, sfx->pos, 3)) {
        return false;
    }
    sfx->per_language = NuCorePCTxtOption(txt, "per_language");
    return true;
}

VALUE(music, NuCorePCTxtInt, CONFIG, music)
FLAG(holdaudio, holdaudio)

/* Look */
VALUE(farclip, NuCorePCTxtFloat, CONFIG, farclip)
VALUE(nearclip, NuCorePCTxtFloat, CONFIG, nearclip)
VALUE(top_backr, NuCorePCTxtByte, CONFIG, top_back[0])
VALUE(top_backg, NuCorePCTxtByte, CONFIG, top_back[1])
VALUE(top_backb, NuCorePCTxtByte, CONFIG, top_back[2])
VALUE(bottom_backr, NuCorePCTxtByte, CONFIG, bottom_back[0])
VALUE(bottom_backg, NuCorePCTxtByte, CONFIG, bottom_back[1])
VALUE(bottom_backb, NuCorePCTxtByte, CONFIG, bottom_back[2])

/* The settings block: what changes from its frame on. */
VALUE(set_frame, NuCorePCTxtFloat, SETTINGS, frame)
VALUE(set_farclip, NuCorePCTxtFloat, SETTINGS, farclip)
VALUE(set_nearclip, NuCorePCTxtFloat, SETTINGS, nearclip)
VALUE(set_fognear, NuCorePCTxtFloat, SETTINGS, fognear)
VALUE(set_fogfar, NuCorePCTxtFloat, SETTINGS, fogfar)
VALUE(set_fogr, NuCorePCTxtByte, SETTINGS, fog[0])
VALUE(set_fogg, NuCorePCTxtByte, SETTINGS, fog[1])
VALUE(set_fogb, NuCorePCTxtByte, SETTINGS, fog[2])
VALUE(set_foga, NuCorePCTxtByte, SETTINGS, fog[3])
VALUE(set_top_backr, NuCorePCTxtByte, SETTINGS, top_back[0])
VALUE(set_top_backg, NuCorePCTxtByte, SETTINGS, top_back[1])
VALUE(set_top_backb, NuCorePCTxtByte, SETTINGS, top_back[2])
VALUE(set_bottom_backr, NuCorePCTxtByte, SETTINGS, bottom_back[0])
VALUE(set_bottom_backg, NuCorePCTxtByte, SETTINGS, bottom_back[1])
VALUE(set_bottom_backb, NuCorePCTxtByte, SETTINGS, bottom_back[2])

#define BLOCK_WORD(word, handler) { .name = #word, .read = word_##handler }
#define VOCABULARY(words) { words, sizeof(words) / sizeof(*(words)) }
static const NUCOREPCWORD_s settings_words[] = {
    BLOCK_WORD(frame, set_frame), BLOCK_WORD(farclip, set_farclip), BLOCK_WORD(nearclip, set_nearclip),
    BLOCK_WORD(fognear, set_fognear), BLOCK_WORD(fogfar, set_fogfar), BLOCK_WORD(fogr, set_fogr),
    BLOCK_WORD(fogg, set_fogg), BLOCK_WORD(fogb, set_fogb), BLOCK_WORD(foga, set_foga),
    BLOCK_WORD(top_backr, set_top_backr), BLOCK_WORD(top_backg, set_top_backg), BLOCK_WORD(top_backb, set_top_backb),
    BLOCK_WORD(bottom_backr, set_bottom_backr), BLOCK_WORD(bottom_backg, set_bottom_backg),
    BLOCK_WORD(bottom_backb, set_bottom_backb),
};
static const NUCOREPCVOCABULARY_s settings_vocabulary = VOCABULARY(settings_words);

static void *open_settings(NUCOREPCTXT_s *txt, void *t)
{
    NUGCUTPCCONFIG_s *config = CONFIG(t);
    NUGCUTPCSETTINGS_s *s = NUCOREPC_PUSH(txt, config->settings, config->settings_count);
    if (!s) {
        return NULL;
    }
    s->frame = s->farclip = s->nearclip = s->fognear = s->fogfar = NAN;
    for (int i = 0; i < 4; i++) {
        s->fog[i] = NUGCUTPC_NOT_GIVEN;
    }
    for (int i = 0; i < 3; i++) {
        s->top_back[i] = s->bottom_back[i] = NUGCUTPC_NOT_GIVEN;
    }
    return s;
}

static bool word_ambient(NUCOREPCTXT_s *txt, void *t)
{
    return read_floats(txt, CONFIG(t)->ambient, 3);
}

static bool word_light(NUCOREPCTXT_s *txt, void *t)
{
    NUGCUTPCCONFIG_s *config = CONFIG(t);
    NUGCUTPCLIGHT_s *light = NUCOREPC_PUSH(txt, config->lights, config->light_count);
    if (!light || !NuCorePCTxtInt(txt, &light->index)) {
        return false;
    }
    for (int i = 0; i < 3; i++) {
        light->dir[i] = light->colour[i] = NAN;
    }
    if (NuCorePCTxtOption(txt, "dir") && !read_floats(txt, light->dir, 3)) {
        return false;
    }
    return !NuCorePCTxtOption(txt, "colour") || read_floats(txt, light->colour, 3);
}

FLAG(super_widescreen, super_widescreen)

/* Effects */
VALUE(ptl, NuCorePCTxtString, CONFIG, ptl)

static bool word_ptl_merge(NUCOREPCTXT_s *txt, void *t)
{
    NUGCUTPCCONFIG_s *config = CONFIG(t);
    const char **path = NUCOREPC_PUSH(txt, config->ptl_merge, config->ptl_merge_count);
    return path && NuCorePCTxtString(txt, path);
}

static bool word_ats(NUCOREPCTXT_s *txt, void *t)
{
    NUGCUTPCCONFIG_s *config = CONFIG(t);
    if (!NuCorePCTxtMore(txt)) {
        return NuCorePCTxtFail(txt, "ats needs at least one file");
    }
    while (NuCorePCTxtMore(txt)) {
        const char **file = NUCOREPC_PUSH(txt, config->ats, config->ats_count);
        if (!file || !NuCorePCTxtString(txt, file)) {
            return false;
        }
    }
    return true;
}

static bool word_tex_anim(NUCOREPCTXT_s *txt, void *t)
{
    static const char *const states[] = { "off", "on" };
    NUGCUTPCCONFIG_s *config = CONFIG(t);
    NUGCUTPCTEXANIM_s *anim = NUCOREPC_PUSH(txt, config->tex_anim, config->tex_anim_count);
    int32_t on;
    if (!anim || !NuCorePCTxtInt(txt, &anim->bit) || !NuCorePCTxtChoice(txt, states, 2, &on)) {
        return false;
    }
    anim->on = on != 0;
    return true;
}

VALUE(render_group, NuCorePCTxtInt, CONFIG, render_group)

/* The subtitle block. */
static const char *const aligns[] = {
    "centre", "top", "top_right", "right", "bottom_right", "bottom", "bottom_left", "left", "top_left",
};

VALUE(sub_text_id, NuCorePCTxtInt, SUBTITLE, text_id)
VALUE(sub_text, NuCorePCTxtString, SUBTITLE, text)
VALUE(sub_start_time, NuCorePCTxtFloat, SUBTITLE, start_time)
VALUE(sub_end_time, NuCorePCTxtFloat, SUBTITLE, end_time)
VALUE(sub_scale, NuCorePCTxtFloat, SUBTITLE, scale)
VALUE(sub_fade_time, NuCorePCTxtFloat, SUBTITLE, fade_time)

static const char *const text_colours[] = { "orange", "red", "gold", "blue", "green" };

static bool word_sub_colour(NUCOREPCTXT_s *txt, void *t)
{
    return NuCorePCTxtChoice(txt, text_colours, (int)(sizeof(text_colours) / sizeof(*text_colours)),
                             &SUBTITLE(t)->colour);
}

static bool word_sub_speaker_colour(NUCOREPCTXT_s *txt, void *t)
{
    return NuCorePCTxtChoice(txt, text_colours, (int)(sizeof(text_colours) / sizeof(*text_colours)),
                             &SUBTITLE(t)->speaker);
}

static bool word_sub_pos(NUCOREPCTXT_s *txt, void *t)
{
    return read_floats(txt, SUBTITLE(t)->pos, 2);
}

static bool word_sub_align(NUCOREPCTXT_s *txt, void *t)
{
    return NuCorePCTxtChoice(txt, aligns, (int)(sizeof(aligns) / sizeof(*aligns)), &SUBTITLE(t)->align);
}

static const NUCOREPCWORD_s subtitle_words[] = {
    BLOCK_WORD(text_id, sub_text_id), BLOCK_WORD(text, sub_text), BLOCK_WORD(start_time, sub_start_time),
    BLOCK_WORD(end_time, sub_end_time), BLOCK_WORD(colour, sub_colour), BLOCK_WORD(align, sub_align),
    BLOCK_WORD(pos, sub_pos), BLOCK_WORD(scale, sub_scale), BLOCK_WORD(fade_time, sub_fade_time),
    BLOCK_WORD(speaker_colour, sub_speaker_colour),
};
static const NUCOREPCVOCABULARY_s subtitle_vocabulary = VOCABULARY(subtitle_words);

static void *open_subtitle(NUCOREPCTXT_s *txt, void *t)
{
    NUGCUTPCCONFIG_s *config = CONFIG(t);
    NUGCUTPCSUBTITLE_s *s = NUCOREPC_PUSH(txt, config->subtitles, config->subtitle_count);
    if (!s) {
        return NULL;
    }
    s->text_id = s->align = s->colour = s->speaker = NUGCUTPC_NOT_GIVEN;
    s->start_time = s->end_time = s->scale = s->fade_time = NAN;
    s->pos[0] = s->pos[1] = NAN;
    return s;
}

/* Direction */
static bool word_event(NUCOREPCTXT_s *txt, void *t)
{
    NUGCUTPCCONFIG_s *config = CONFIG(t);
    NUGCUTPCEVENT_s *event = NUCOREPC_PUSH(txt, config->events, config->event_count);
    return event && NuCorePCTxtString(txt, &event->name) && NuCorePCTxtFloat(txt, &event->frame);
}

VALUE(next_cut_scene, NuCorePCTxtString, CONFIG, next_cut_scene)

static bool word_on_end(NUCOREPCTXT_s *txt, void *t)
{
    static const char *const actions[] = { "title_menu", "end_movie", "next" };
    int32_t action;
    if (!NuCorePCTxtChoice(txt, actions, 3, &action)) {
        return false;
    }
    CONFIG(t)->on_end = (NuGCutPCOnEnd)(NUGCUTPC_END_TITLE_MENU + action);
    return true;
}

/* The port's own */
static bool word_wide_hold(NUCOREPCTXT_s *txt, void *t)
{
    NUGCUTPCCONFIG_s *config = CONFIG(t);
    NUGCUTPCWIDEHOLD_s *hold = NUCOREPC_PUSH(txt, config->wide_holds, config->wide_hold_count);
    return hold && NuCorePCTxtString(txt, &hold->character) && NuCorePCTxtFloat(txt, &hold->from) &&
           NuCorePCTxtFloat(txt, &hold->to) && NuCorePCTxtFloat(txt, &hold->at);
}

static bool word_wide_lead(NUCOREPCTXT_s *txt, void *t)
{
    NUGCUTPCCONFIG_s *config = CONFIG(t);
    NUGCUTPCWIDELEAD_s *lead = NUCOREPC_PUSH(txt, config->wide_leads, config->wide_lead_count);
    if (!lead || !NuCorePCTxtString(txt, &lead->rigid) || !NuCorePCTxtFloat(txt, &lead->from) ||
        !NuCorePCTxtFloat(txt, &lead->at)) {
        return false;
    }
    if (!(lead->from < lead->at)) {
        return NuCorePCTxtFail(txt, "wide_lead: from before at");
    }
    if (!NuCorePCTxtOption(txt, "locators")) {
        return true;
    }
    /* not NUCOREPC_PUSH: its capacity is the word's list's, wide_leads here */
    int32_t locators[16];
    uint32_t count = 0;
    do {
        if (count == sizeof(locators) / sizeof(*locators)) {
            return NuCorePCTxtFail(txt, "wide_lead: more than 16 locators");
        }
        if (!NuCorePCTxtInt(txt, &locators[count++])) {
            return false;
        }
    } while (NuCorePCTxtMore(txt));
    lead->locators = NuCorePCArenaAlloc(txt->arena, count, sizeof(*locators));
    if (!lead->locators) {
        return NuCorePCTxtFail(txt, "out of memory");
    }
    memcpy(lead->locators, locators, count * sizeof(*locators));
    lead->locator_count = count;
    return true;
}

static bool word_storm(NUCOREPCTXT_s *txt, void *t)
{
    static const char *const kinds[] = { "gather", "close" };
    int32_t kind;
    if (!NuCorePCTxtChoice(txt, kinds, 2, &kind)) {
        return false;
    }
    CONFIG(t)->storm = (NuGCutPCStorm)(NUGCUTPC_STORM_GATHER + kind);
    return true;
}

FLAG(silhouette, silhouette)

/* The vocabulary, in the spec's order. */
#define WORD(word) { .name = #word, .read = word_##word }
#define REPEATED(word) { .name = #word, .read = word_##word, .repeat = true }
#define BLOCK(word, vocabulary) { .name = #word, .open = open_##word, .block = &vocabulary, .repeat = true }

static const NUCOREPCWORD_s config_words[] = {
    WORD(fpsec), WORD(looping), WORD(resume_before_end), WORD(skip), WORD(fade_in), WORD(snap_out), WORD(wipe_out),
    REPEATED(scene), REPEATED(play_beside), REPEATED(character),
    REPEATED(sfx), WORD(music), WORD(holdaudio),
    WORD(farclip), WORD(nearclip), WORD(top_backr), WORD(top_backg), WORD(top_backb), WORD(bottom_backr),
    WORD(bottom_backg), WORD(bottom_backb), BLOCK(settings, settings_vocabulary), WORD(ambient),
    REPEATED(light), WORD(super_widescreen),
    WORD(ptl), REPEATED(ptl_merge), WORD(ats), REPEATED(tex_anim), WORD(render_group),
    BLOCK(subtitle, subtitle_vocabulary),
    REPEATED(event), WORD(next_cut_scene), WORD(on_end),
    REPEATED(wide_hold), REPEATED(wide_lead), WORD(storm), WORD(silhouette),
};
static const NUCOREPCVOCABULARY_s config_vocabulary = VOCABULARY(config_words);

static void set_not_given(NUGCUTPCCONFIG_s *config)
{
    config->fpsec = DEFAULT_FPSEC;
    config->resume_before_end = config->skip_to = config->skip_hint = config->fade_in = NAN;
    config->music = config->render_group = NUGCUTPC_NOT_GIVEN;
    config->farclip = config->nearclip = NAN;
    for (int i = 0; i < 3; i++) {
        config->top_back[i] = config->bottom_back[i] = NUGCUTPC_NOT_GIVEN;
        config->ambient[i] = NAN;
    }
}

NUGCUTPCCONFIG_s *NuGCutPCConfigure(const char *text, size_t size, const char *where, NUGCUTPCERROR_s *error)
{
    NUGCUTPCERROR_s ignored;
    error = error ? error : &ignored;
    error->text[0] = '\0';
    NUCOREPCARENA_s *arena = NuCorePCArenaCreate();
    NUGCUTPCCONFIG_s *config = arena ? NuCorePCArenaAlloc(arena, 1, sizeof(*config)) : NULL;
    if (!config) {
        NuCorePCArenaDestroy(arena);
        NuCorePCFail(error, "out of memory");
        return NULL;
    }
    config->arena = arena;
    set_not_given(config);
    NUCOREPCTXT_s txt = { .text = text, .size = size, .where = where ? where : "<txt>", .arena = arena,
                          .error = error };
    if (!NuCorePCTxtRead(&txt, &config_vocabulary, config)) {
        NuCorePCArenaDestroy(arena);
        return NULL;
    }
    return config;
}

void NuGCutPCConfigFree(NUGCUTPCCONFIG_s *config)
{
    if (config) {
        NuCorePCArenaDestroy(config->arena); /* the configuration lives in its own arena */
    }
}
