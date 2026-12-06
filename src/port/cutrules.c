/* The port's own cutscene rules from the shots' TXTs (port/cutrules.h). */
#include "port/cutrules.h"

#include <SDL3/SDL.h>

#include "gamelib/gcutscn.h"

#include "port/cutpc/cutpc.h"
#include "port/nutexanm.h"

extern const NwTexAnimIO nw_opening_io; /* port/opening/config.c: disc first, then the built-in assets */

enum { RULES = 48 }; /* game/cut.c's cut definitions at once, the title's beside them, the intro's waiting */

static NwCutRules rules[RULES];

static bool live(const struct NUGCUTSCENE_s *def);

static void clear(NwCutRules *r)
{
    NuGCutPCConfigFree(r->owned);
    SDL_zerop(r);
}

/* def's slot; make: a free one, or one of a definition that is gone (neither played nor an NXG CUT still loaded). */
static NwCutRules *slot(const struct NUGCUTSCENE_s *def, bool make)
{
    NwCutRules *empty = NULL, *stale = NULL;
    for (int i = 0; i < RULES; i++) {
        if (rules[i].def == def) return &rules[i];
        if (!rules[i].def && !empty) empty = &rules[i];
        if (rules[i].def && !stale && make && !live(rules[i].def) && !nw_cutpc_owns(rules[i].def)) stale = &rules[i];
    }
    if (!make) return NULL;
    if (!empty && stale) clear(stale);
    return empty ? empty : stale;
}

void nw_cut_rules_bind(const struct NUGCUTSCENE_s *def, const NUGCUTPCCONFIG_s *config)
{
    if (!def) return;
    bool any = config != NULL;
    NwCutRules *r = slot(def, any);
    if (!r) {
        if (any) SDL_Log("cutscene rules: more than %d cutscenes with a TXT, these are left out", RULES);
        return;
    }
    clear(r);
    if (!any) return;
    r->def = def;
    r->config = config;
    for (uint32_t i = 0; i < config->wide_hold_count && i < NW_CUT_RULE_HOLDS; i++) {
        const NUGCUTPCWIDEHOLD_s *h = &config->wide_holds[i];
        SDL_strlcpy(r->character[i], h->character, sizeof(r->character[i]));
        r->from[i] = h->from;
        r->to[i] = h->to;
        r->at[i] = h->at;
        r->hold_count++;
    }
    for (uint32_t i = 0; i < config->wide_lead_count && i < NW_CUT_RULE_LEADS; i++) {
        const NUGCUTPCWIDELEAD_s *l = &config->wide_leads[i];
        NwCutLead *to = &r->leads[r->lead_count++];
        SDL_strlcpy(to->rigid, l->rigid, sizeof(to->rigid));
        to->from = l->from;
        to->at = l->at;
        for (uint32_t k = 0; k < l->locator_count && k < NW_CUT_RULE_LEAD_LOCATORS; k++)
            if (l->locators[k] >= 0) to->locators[to->locator_count++] = (uint32_t)l->locators[k];
    }
    r->storm = config->storm;
    r->silhouette = config->silhouette;
    for (uint32_t i = 0; i < config->widen_count && i < NW_CUT_RULE_WIDENS; i++) {
        const NUGCUTPCWIDEN_s *w = &config->widens[i];
        NwCutWiden *to = &r->widens[r->widen_count++];
        size_t n = SDL_strlen(w->rigid);
        to->prefix = n && w->rigid[n - 1] == '*';
        SDL_strlcpy(to->rigid, w->rigid, SDL_min(sizeof(to->rigid), n - to->prefix + 1));
        to->factor = w->factor;
    }
    for (uint32_t i = 0; i < config->root_scale_count && i < NW_CUT_RULE_ROOT_SCALES; i++)
        SDL_strlcpy(r->root_scale[r->root_scale_count++], config->root_scales[i], sizeof(r->root_scale[0]));
}

void nw_cut_rules_read(const char *cut_path, const struct NUGCUTSCENE_s *def)
{
    const char *dot = cut_path ? SDL_strrchr(cut_path, '.') : NULL;
    char txt[256];
    NwTexAnimFile file;
    NUGCUTPCCONFIG_s *config = NULL;
    if (dot && SDL_snprintf(txt, sizeof(txt), "%.*s.txt", (int)(dot - cut_path), cut_path) < (int)sizeof(txt) &&
        nw_opening_io.read(nw_opening_io.context, txt, &file)) {
        NUGCUTPCERROR_s error = {0};
        config = NuGCutPCConfigure(file.bytes, file.size, txt, &error);
        nw_opening_io.release(nw_opening_io.context, &file);
        if (!config) SDL_Log("cutscene rules: %s", error.text);
    }
    nw_cut_rules_bind(def, config);
    NwCutRules *r = config ? slot(def, false) : NULL;
    if (r) r->owned = config; /* kept: the shot's TXT for as long as the CUT is played */
    else NuGCutPCConfigFree(config);
}

const NUGCUTPCCONFIG_s *nw_cut_config(const struct NUGCUTSCENE_s *def)
{
    const NwCutRules *r = def ? slot(def, false) : NULL;
    return r ? r->config : NULL;
}

const NwCutRules *nw_cut_rules(const struct NUGCUTSCENE_s *def)
{
    return def ? slot(def, false) : NULL;
}

extern struct NUGCUTSCENE_s *CutScene[]; /* game/cut.c: the definitions the movie plays now */

/* Whether def is one the game plays now: a slot may still name a definition whose memory a later movie reuses, and
   only a live one may be read. */
static bool live(const struct NUGCUTSCENE_s *def)
{
    for (int i = 0; i < 32; i++)
        if (CutScene[i] == def) return true;
    return false;
}

/* The slot whose live definition's table (first, count entries of stride bytes) holds desc. */
static const NwCutRules *holder(const void *desc, bool character)
{
    for (int i = 0; desc && i < RULES; i++) {
        const struct NUGCUTSCENE_s *def = rules[i].def;
        if (!def || (!rules[i].widen_count && !rules[i].root_scale_count) || !live(def)) continue;
        const void *first = NULL;
        unsigned count = 0;
        size_t stride = character ? sizeof(struct NUGCUTCHAR_s) : sizeof(struct NUGCUTRIGID_s);
        if (character && def->chardef) {
            first = def->chardef->chars;
            count = def->chardef->count;
        } else if (!character && def->rigiddef) {
            first = def->rigiddef->rigids;
            count = def->rigiddef->count;
        }
        uintptr_t offset = (uintptr_t)desc - (uintptr_t)first;
        if (first && offset < count * stride && offset % stride == 0) return &rules[i];
    }
    return NULL;
}

const NwCutRules *nw_cut_rules_of_rigid(const struct NUGCUTRIGID_s *rigid) { return holder(rigid, false); }

const NwCutRules *nw_cut_rules_of_character(const struct NUGCUTCHAR_s *character) { return holder(character, true); }

float nw_cut_rules_widen(const NwCutRules *rules, const char *name)
{
    for (uint32_t i = 0; rules && name && i < rules->widen_count; i++) {
        const NwCutWiden *w = &rules->widens[i];
        if (w->prefix ? !SDL_strncmp(name, w->rigid, SDL_strlen(w->rigid)) : !SDL_strcmp(name, w->rigid)) return w->factor;
    }
    return 0;
}

bool nw_cut_rules_root_scale(const NwCutRules *rules, const char *name)
{
    for (uint32_t i = 0; rules && name && i < rules->root_scale_count; i++)
        if (!SDL_strcasecmp(name, rules->root_scale[i])) return true;
    return false;
}
